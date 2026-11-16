// SPDX-License-Identifier: GPL-3.0-or-later
// The 4K frame-time benchmark (Task 14, P19): offscreen 3840 x 2160 at scale 1.5, 65536-bin frames at 60 FFT frames/s,
// every feature on. Prints one ZSR_BENCH line; asserts p95 <= 2.0 ms only with ZSR_BENCH_ENFORCE=1 on a hardware
// adapter. ZSR_BENCH_FRAMES (default 240) frames are measured after 30 warm-up frames.
#include <gtest/gtest.h>

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>
#include <vector>

#include "gpu/renderer.h"
#include "support/fake_ring.h"
#include "support/test_env.h"
#include "zeesdr_render.h"

using namespace zsr_test;

// ---- Heap allocation counter (this thread, only while counting): the bench reports the allocations of one
// zsr_render_frame in steady state. Replaces the global operator new of this executable only.
namespace {
thread_local bool tCounting = false;
thread_local uint64_t tAllocs = 0, tBytes = 0;
}  // namespace

void* operator new(std::size_t n) {
    if (tCounting) {
        ++tAllocs;
        tBytes += n;
    }
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace {

int envInt(const char* name, int def, int minV = 1) {
    char buf[32] = {};
    size_t len = 0;
    if (getenv_s(&len, buf, sizeof buf, name) != 0 || len == 0) return def;
    const long v = std::strtol(buf, nullptr, 10);
    return v >= minV && v < 100000 ? static_cast<int>(v) : def;
}

constexpr uint32_t kBins = 65536;
constexpr double kCenterHz = 100e6, kSpanHz = 2.048e6;
constexpr int64_t kFrameNs = 1'000'000'000 / 60;

uint64_t mix(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

}  // namespace

TEST(Bench, FrameTime4K) {
    const int frames = envInt("ZSR_BENCH_FRAMES", 240);
    constexpr int kWarmup = 30;
    zsr_create_desc d = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, 3840, 2160, 1.5f);
    zsr_renderer* r = nullptr;
    ASSERT_EQ(zsr_create(&d, &r), ZSR_OK) << zsr_last_error();
    struct Guard {
        zsr_renderer* r;
        ~Guard() { zsr_destroy(r); }
    } guard{r};

    zsr_display_settings s{};
    s.struct_size = sizeof s;
    zsr_display_defaults(&s);
    s.features |= ZSR_FEAT_GLOW | ZSR_FEAT_FILL | ZSR_FEAT_PEAK_HOLD | ZSR_FEAT_BLOOM | ZSR_FEAT_PERSISTENCE |
                  ZSR_FEAT_BAND_STRIP | ZSR_FEAT_BOOKMARKS | ZSR_FEAT_CROSSHAIR | ZSR_FEAT_TIME_TICKS |
                  ZSR_FEAT_VIGNETTE;
    // Cost breakdowns: ZSR_BENCH_FEATURES=<decimal mask> replaces the feature set (the default is every feature).
    if (const int m = envInt("ZSR_BENCH_FEATURES", -1, 0); m >= 0) s.features = static_cast<uint32_t>(m);
    ASSERT_EQ(zsr_set_display(r, &s), ZSR_OK) << zsr_last_error();
    ASSERT_EQ(zsr_set_vfos_json(r, R"([{"name":"Radio","offsetHz":300000,"bandwidthHz":200000,"minBw":1000,"maxBw":400000,"selected":true}])"),
              ZSR_OK)
        << zsr_last_error();
    std::string bands = R"({"name":"bench","bands":[)";
    const char* kinds[] = {"amateur", "broadcast", "aviation", "marine"};
    for (int i = 0; i < 8; ++i) {
        const double lo = kCenterHz - 1.0e6 + i * 0.25e6;
        char buf[200];
        std::snprintf(buf, sizeof buf, R"(%s{"name":"Band %d","type":"%s","start":%.0f,"end":%.0f,"hint":"hint"})",
                      i ? "," : "", i, kinds[i % 4], lo, lo + 0.22e6);
        bands += buf;
    }
    bands += "]}";
    ASSERT_EQ(zsr_set_band_plan_json(r, bands.c_str()), ZSR_OK) << zsr_last_error();
    ASSERT_EQ(zsr_set_bookmarks_json(r, R"([{"name":"Alpha","frequency":99.6e6},{"name":"Bravo station","frequency":100.1e6},{"name":"Charlie","frequency":100.5e6}])"),
              ZSR_OK)
        << zsr_last_error();

    FakeRing ring(kBins, 32);
    ASSERT_EQ(zsr_attach_ring(r, ring.header()), ZSR_OK);
    std::vector<std::vector<float>> pool(16, std::vector<float>(kBins));
    for (size_t k = 0; k < pool.size(); ++k)
        for (uint32_t b = 0; b < kBins; ++b) {
            const double u = static_cast<double>(mix(k * 7919u + b) >> 11) * (1.0 / 9007199254740992.0);
            float v = static_cast<float>(-100.0 + 12.0 * (u - 0.5));
            if (b > 40000 && b < 40100) v = -45.0f;
            if (b > 20000 && b < 21000) v = -60.0f;
            pool[k][b] = v;
        }

    zsr_pointer_event pe{};
    pe.struct_size = sizeof pe;
    pe.kind = ZSR_PTR_MOVE;
    pe.x = 1900;
    pe.y = 500;
    ASSERT_EQ(zsr_pointer(r, &pe), ZSR_OK) << zsr_last_error();

    int64_t now = 1'000'000'000'000;
    auto one = [&](int i) {
        ring.write(pool[static_cast<size_t>(i) % pool.size()], kCenterHz, kSpanHz, now);
        now += kFrameNs;
        const bool counting = i >= kWarmup;
        tCounting = counting;
        const zsr_status st = zsr_render_frame(r, now);
        tCounting = false;
        EXPECT_EQ(st, ZSR_OK) << zsr_last_error();
    };
    for (int i = 0; i < kWarmup; ++i) one(i);
    for (int i = 0; i < frames; ++i) one(kWarmup + i);
    // Collect the queries still in flight (the percentile window is the last 240 collected frames).
    for (int i = 0; i < 6; ++i) EXPECT_EQ(zsr_render_frame(r, now), ZSR_OK);
    const zsr_stats st = getStats(r);
    ASSERT_GT(st.gpu_ms_p50, 0.0f) << "no GPU timings were collected";

    auto* impl = zsr::internalRenderer(r);
    const auto means = impl->debugPassMeansMs();
    auto pass = [&](const char* n) {
        for (const auto& p : means)
            if (p.first == n) return static_cast<double>(p.second);
        return -1.0;
    };
    std::printf("ZSR_BENCH adapter=%s warp=%d frames=%d gpu_ms p50=%.3f p95=%.3f p99=%.3f ingest=%.3f waterfall=%.3f "
                "spectrum=%.3f post=%.3f text=%.3f\n",
                impl->debugAdapterName().c_str(), st.adapter_is_warp, frames, static_cast<double>(st.gpu_ms_p50),
                static_cast<double>(st.gpu_ms_p95), static_cast<double>(st.gpu_ms_p99), pass("ingest"),
                pass("waterfall"), pass("spectrum"), pass("post"), pass("text"));
    std::printf("ZSR_BENCH_ALLOC allocs_per_frame=%.1f bytes_per_frame=%.0f\n", static_cast<double>(tAllocs) / frames,
                static_cast<double>(tBytes) / frames);
    std::fflush(stdout);
    // Timing-independent, so enforced on WARP too: the per-frame allocation reduction must not silently regress. Release
    // only: the Debug STL allocates iterator proxies (about 160 per frame), which says nothing about this code.
#ifdef NDEBUG
    EXPECT_LE(static_cast<double>(tAllocs) / frames, 16.0) << "heap allocations per steady frame";
#endif
    EXPECT_EQ(st.history_width, std::min<uint32_t>(kBins, 16384u));  // the history keeps at most 16384 columns
    EXPECT_GE(st.fft_frames_ingested, static_cast<uint64_t>(frames));
    if (envInt("ZSR_BENCH_ENFORCE", 0, 0) == 1 && !st.adapter_is_warp) EXPECT_LE(st.gpu_ms_p95, 2.0f);
}
