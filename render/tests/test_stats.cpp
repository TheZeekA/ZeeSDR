// SPDX-License-Identifier: GPL-3.0-or-later
// zsr_get_stats (Task 14): GPU timestamps, ingest/drop counts, history size, struct_size rules, GpuTimer on WARP.
#include <gtest/gtest.h>

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

#include "gpu/gpu_timer.h"
#include "gpu/renderer.h"
#include "support/fake_ring.h"
#include "support/offscreen.h"
#include "support/scene.h"
#include "support/test_env.h"
#include "zeesdr_render.h"

using namespace zsr_test;

namespace {
constexpr int64_t kMs = 1'000'000;
}

TEST(Stats, GpuTimesAppearAfterFrames) {
    Offscreen o(640, 400);
    ASSERT_NE(o.r, nullptr);
    FakeRing ring(4096, 32);
    ASSERT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK);
    feedSceneA(ring, 8, 4096, 100e6);
    int64_t now = kSceneFirstTsNs + 8 * kSceneRowNs;
    EXPECT_EQ(getStats(o.r).gpu_ms_p50, -1.0f);  // nothing collected yet
    for (int i = 0; i < 20; ++i) ASSERT_EQ(zsr_render_frame(o.r, now += 16 * kMs), ZSR_OK) << zsr_last_error();
    const zsr_stats s = getStats(o.r);
    EXPECT_GT(s.gpu_ms_p50, 0.0f);
    EXPECT_GE(s.gpu_ms_p95, s.gpu_ms_p50);
    EXPECT_GE(s.gpu_ms_p99, s.gpu_ms_p95);
    EXPECT_GT(s.gpu_ms_last, 0.0f);
    EXPECT_EQ(s.frames_rendered, 20u);
    EXPECT_GE(s.frame_interval_ms_p50, 0.0f);
    EXPECT_GE(s.render_thread_cpu_pct, -1.0f);
    EXPECT_EQ(s.present_count_delta, -1);  // offscreen: no swap chain statistics
    EXPECT_GT(s.refresh_hz, 0.0f);
}

TEST(Stats, CountsIngestedAndDropped) {
    Offscreen o(640, 400);
    ASSERT_NE(o.r, nullptr);
    FakeRing ring(4096, 32);
    ASSERT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK);
    feedSceneA(ring, 1, 4096, 100e6, 0);
    const int64_t now = kSceneFirstTsNs + kSceneRowNs;
    ASSERT_EQ(zsr_render_frame(o.r, now), ZSR_OK);
    EXPECT_EQ(getStats(o.r).fft_frames_ingested, 1u);
    feedSceneA(ring, 40, 4096, 100e6, 1);
    ASSERT_EQ(zsr_render_frame(o.r, now + 100 * kMs), ZSR_OK);
    const zsr_stats s = getStats(o.r);
    EXPECT_EQ(s.fft_frames_ingested, 33u);
    EXPECT_EQ(s.fft_frames_dropped, 8u);
}

TEST(Stats, HistoryDims) {
    Offscreen o(640, 400);
    ASSERT_NE(o.r, nullptr);
    FakeRing ring(4096, 32);
    ASSERT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK);
    feedSceneA(ring, 2, 4096, 100e6);
    ASSERT_EQ(zsr_render_frame(o.r, kSceneFirstTsNs + 200 * kMs), ZSR_OK);
    const zsr_stats s = getStats(o.r);
    EXPECT_EQ(s.history_width, 4096u);
    EXPECT_EQ(s.history_rows, 2048u);
}

TEST(Stats, StructSizeChecked) {
    Offscreen o(320, 200);
    ASSERT_NE(o.r, nullptr);
    zsr_stats tiny{};
    tiny.struct_size = sizeof(zsr_stats) - 4;
    EXPECT_EQ(zsr_get_stats(o.r, &tiny), ZSR_ERR_INVALID_ARG);
    struct Big {
        zsr_stats s;
        uint8_t extra[16];
    } big;
    std::memset(&big, 0, sizeof big);
    std::memset(big.extra, 0xAB, sizeof big.extra);
    big.s.struct_size = sizeof(zsr_stats) + 16;
    EXPECT_EQ(zsr_get_stats(o.r, &big.s), ZSR_OK);
    for (uint8_t b : big.extra) EXPECT_EQ(b, 0xAB);
    EXPECT_EQ(big.s.struct_size, sizeof(zsr_stats) + 16);
}

// After zsr_recover the timer queries belong to the new device: timings keep arriving.
TEST(Stats, TimersSurviveRecover) {
    Offscreen o(640, 400);
    ASSERT_NE(o.r, nullptr);
    FakeRing ring(4096, 32);
    ASSERT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK);
    feedSceneA(ring, 4, 4096, 100e6);
    int64_t now = kSceneFirstTsNs + kSceneRowNs * 4;
    for (int i = 0; i < 6; ++i) ASSERT_EQ(zsr_render_frame(o.r, now += 16 * kMs), ZSR_OK);
    o.impl()->debugSimulateDeviceLoss();
    EXPECT_EQ(zsr_render_frame(o.r, now += 16 * kMs), ZSR_ERR_DEVICE_LOST);
    EXPECT_GT(o.impl()->debugCollectedFrames(), 0u);
    // Timings of the old device must not survive: the window restarts with the new queries.
    ASSERT_EQ(zsr_recover(o.r), ZSR_OK) << zsr_last_error();
    EXPECT_EQ(o.impl()->debugCollectedFrames(), 0u);
    EXPECT_EQ(getStats(o.r).gpu_ms_last, -1.0f);
    EXPECT_EQ(getStats(o.r).gpu_ms_p50, -1.0f);
    for (int i = 0; i < 6; ++i) ASSERT_EQ(zsr_render_frame(o.r, now += 16 * kMs), ZSR_OK) << zsr_last_error();
    EXPECT_GT(o.impl()->debugCollectedFrames(), 0u);  // grows from post-recover frames only
    EXPECT_LE(o.impl()->debugCollectedFrames(), 6u);
    EXPECT_GT(getStats(o.r).gpu_ms_last, 0.0f);
    bool seen = false;
    for (const auto& p : o.impl()->debugPassMeansMs()) seen |= p.first == "waterfall";
    EXPECT_TRUE(seen);
}

// ---- GpuTimer --------------------------------------------------------------------------------------------------

namespace {
struct TimerDev {
    zsr::gpu::DeviceBundle b;
    TimerDev() { EXPECT_TRUE(SUCCEEDED(zsr::gpu::createDevice(ZSR_ADAPTER_WARP, false, b))); }
};
bool collectWithin(zsr::gpu::GpuTimer& t, ID3D11DeviceContext* c, float& total,
                   std::vector<std::pair<const char*, float>>& passes) {
    const ULONGLONG end = GetTickCount64() + 3000;
    while (GetTickCount64() < end) {
        if (t.collect(c, total, passes)) return true;
        Sleep(1);
    }
    return false;
}
}  // namespace

TEST(GpuTimer, CollectIsNonBlockingAndPerPass) {
    TimerDev d;
    ASSERT_TRUE(d.b.dev);
    zsr::gpu::GpuTimer t;
    ASSERT_TRUE(SUCCEEDED(t.init(d.b.dev.Get())));
    float total = 0;
    std::vector<std::pair<const char*, float>> passes;
    EXPECT_FALSE(t.collect(d.b.ctx.Get(), total, passes));  // nothing issued
    t.beginFrame(d.b.ctx.Get());
    t.mark(d.b.ctx.Get(), "a");
    t.mark(d.b.ctx.Get(), "b");
    t.endFrame(d.b.ctx.Get());
    d.b.ctx->Flush();
    ASSERT_TRUE(collectWithin(t, d.b.ctx.Get(), total, passes));
    ASSERT_EQ(passes.size(), 2u);
    EXPECT_STREQ(passes[0].first, "a");
    EXPECT_STREQ(passes[1].first, "b");
    EXPECT_GE(total, 0.0f);
    float sum = 0;
    for (const auto& p : passes) {
        EXPECT_GE(p.second, 0.0f);
        sum += p.second;
    }
    EXPECT_LE(sum, total + 1e-3f);
    EXPECT_FALSE(t.collect(d.b.ctx.Get(), total, passes));
}

TEST(GpuTimer, RingOverrunSkipsFramesAndAbortReleases) {
    TimerDev d;
    ASSERT_TRUE(d.b.dev);
    zsr::gpu::GpuTimer t;
    ASSERT_TRUE(SUCCEEDED(t.init(d.b.dev.Get())));
    ID3D11DeviceContext* c = d.b.ctx.Get();
    // 10 frames without collecting: the 4-set ring skips the rest instead of overwriting or blocking.
    for (int i = 0; i < 10; ++i) {
        t.beginFrame(c);
        t.mark(c, "x");
        t.endFrame(c);
    }
    c->Flush();
    float total = 0;
    std::vector<std::pair<const char*, float>> passes;
    for (int i = 0; i < 4; ++i) ASSERT_TRUE(collectWithin(t, c, total, passes)) << i;
    EXPECT_FALSE(t.collect(c, total, passes));  // the 4 recorded frames only: the other 6 were skipped
    // An aborted frame yields nothing and frees its slot.
    t.beginFrame(c);
    t.abortFrame(c);
    EXPECT_FALSE(t.collect(c, total, passes));
    for (int i = 0; i < 8; ++i) {
        t.beginFrame(c);
        t.endFrame(c);
        c->Flush();
        EXPECT_TRUE(collectWithin(t, c, total, passes)) << i;
    }
}
