// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 1b final review fix wave: renderer threading (device loss during an HWND snapshot, the offscreen lock, thread
// affinity of zsr_recover/zsr_destroy), statistics reset on recover, untrusted extreme timestamps and the band-plan
// cost per frame.
#include <gtest/gtest.h>

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <thread>
#include <vector>

#include "gpu/renderer.h"
#include "support/fake_ring.h"
#include "support/offscreen.h"
#include "support/scene.h"
#include "support/test_env.h"
#include "zeesdr_render.h"

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace zsr_test;

namespace {

#define CREATE_HWND_OR_SKIP(r, desc)                                                                \
    do {                                                                                            \
        zsr_status st_ = zsr_create(&(desc), &(r));                                                 \
        if (st_ != ZSR_OK && !dwmCompositionEnabled()) GTEST_SKIP() << "DWM composition disabled"; \
        ASSERT_EQ(st_, ZSR_OK) << zsr_last_error();                                                 \
    } while (0)

struct LostCounter {
    std::atomic<int> lost{0}, other{0};
};
void countLost(const zsr_request* q, void* u) {
    auto* c = static_cast<LostCounter*>(u);
    (q->kind == ZSR_REQ_DEVICE_LOST ? c->lost : c->other) += 1;
}

std::string snapPath(const wchar_t* name) {
    const fs::path p = fs::temp_directory_path() / (std::wstring(L"zsr_final_") + std::to_wstring(GetCurrentProcessId()) +
                                                     L"_" + name);
    std::error_code ec;
    fs::remove(p, ec);
    const std::wstring w = p.wstring();
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

zsr_status pointerMove(zsr_renderer* r, float x, float y) {
    zsr_pointer_event e{};
    e.struct_size = sizeof e;
    e.kind = ZSR_PTR_MOVE;
    e.device = ZSR_DEV_MOUSE;
    e.x = x;
    e.y = y;
    return zsr_pointer(r, &e);
}

}  // namespace

// Item 1: a device loss found while the render thread serves a snapshot (nothing else wakes it while hidden) still
// reaches the callback, exactly once, and zsr_recover renders again.
TEST(FinalReview, DeviceLossDuringHwndSnapshotIsReported) {
    HiddenWindow win(320, 200);
    ASSERT_NE(win.hwnd(), nullptr);
    LostCounter c;
    zsr_create_desc d = makeDesc(ZSR_TARGET_HWND, win.hwnd(), 320, 200);
    d.callback = countLost;
    d.user = &c;
    zsr_renderer* r = nullptr;
    CREATE_HWND_OR_SKIP(r, d);
    ASSERT_TRUE(waitFor([&] { return getStats(r).frames_rendered >= 1; }, 5s));
    // Hidden: the render thread's frame iterations stop before drawing, so the injected EndDraw failure is consumed by
    // the snapshot's own draw.
    ASSERT_EQ(zsr_set_visible(r, 0), ZSR_OK);
    std::this_thread::sleep_for(100ms);
    zsr::internalRenderer(r)->debugFailNext(zsr::gpu::Renderer::FailPoint::TextEndDraw, DXGI_ERROR_DEVICE_REMOVED);
    std::this_thread::sleep_for(100ms);
    const std::string path = snapPath(L"lost.png");
    EXPECT_EQ(zsr_snapshot_png(r, path.c_str()), ZSR_ERR_DEVICE_LOST) << zsr_last_error();
    EXPECT_TRUE(waitFor([&] { return c.lost.load() >= 1; }, 3s)) << "ZSR_REQ_DEVICE_LOST never reached the callback";
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(c.lost.load(), 1);
    ASSERT_EQ(zsr_recover(r), ZSR_OK) << zsr_last_error();
    ASSERT_EQ(zsr_set_visible(r, 1), ZSR_OK);
    const uint64_t n = getStats(r).frames_rendered;
    EXPECT_TRUE(waitFor([&] { return getStats(r).frames_rendered > n; }, 5s)) << "no frame after zsr_recover";
    EXPECT_EQ(c.lost.load(), 1);
    zsr_destroy(r);
}

// Item 2: while zsr_render_frame runs on another thread (here: blocked in the callback), zsr_recover, zsr_read_pixels,
// zsr_snapshot_png and a second zsr_render_frame return ZSR_ERR_STATE instead of racing it.
TEST(FinalReview, OffscreenCallsDuringRenderFrameAreStateErrors) {
    struct Ctx {
        HANDLE entered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    } ctx;
    zsr_create_desc d = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, 64, 64);
    d.callback = [](const zsr_request* q, void* u) {
        auto* c = static_cast<Ctx*>(u);
        if (q->kind != ZSR_REQ_DEVICE_LOST) return;
        SetEvent(c->entered);
        WaitForSingleObject(c->release, 5000);  // bounded
    };
    d.user = &ctx;
    zsr_renderer* r = nullptr;
    ASSERT_EQ(zsr_create(&d, &r), ZSR_OK) << zsr_last_error();
    zsr::internalRenderer(r)->setOptions({false});
    ASSERT_EQ(zsr_render_frame(r, 1'000'000'000), ZSR_OK) << zsr_last_error();
    zsr::internalRenderer(r)->debugSimulateDeviceLoss();
    std::atomic<int> frameStatus{-1};
    std::thread t([&] { frameStatus = zsr_render_frame(r, 1'016'000'000); });
    ASSERT_EQ(WaitForSingleObject(ctx.entered, 5000), WAIT_OBJECT_0) << "the DEVICE_LOST callback never ran";
    EXPECT_EQ(zsr_recover(r), ZSR_ERR_STATE) << "zsr_recover raced zsr_render_frame";
    EXPECT_NE(std::string(zsr_last_error()), "");
    size_t needed = 0;
    EXPECT_EQ(zsr_read_pixels(r, nullptr, 0, &needed, nullptr, nullptr), ZSR_ERR_STATE);
    EXPECT_EQ(zsr_render_frame(r, 1'032'000'000), ZSR_ERR_STATE);
    const std::string path = snapPath(L"busy.png");
    EXPECT_EQ(zsr_snapshot_png(r, path.c_str()), ZSR_ERR_STATE);
    SetEvent(ctx.release);
    t.join();
    EXPECT_EQ(frameStatus.load(), ZSR_ERR_DEVICE_LOST);
    ASSERT_EQ(zsr_recover(r), ZSR_OK) << zsr_last_error();
    EXPECT_EQ(zsr_render_frame(r, 1'048'000'000), ZSR_OK) << zsr_last_error();
    zsr_destroy(r);
    CloseHandle(ctx.entered);
    CloseHandle(ctx.release);
}

// Item 3: zsr_recover from a thread other than the creating one is refused.
TEST(FinalReview, RecoverFromAnotherThreadIsStateError) {
    LostCounter c;
    zsr_create_desc d = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, 64, 64);
    d.callback = countLost;
    d.user = &c;
    zsr_renderer* r = nullptr;
    ASSERT_EQ(zsr_create(&d, &r), ZSR_OK) << zsr_last_error();
    zsr::internalRenderer(r)->setOptions({false});
    ASSERT_EQ(zsr_render_frame(r, 1), ZSR_OK);
    zsr::internalRenderer(r)->debugSimulateDeviceLoss();
    ASSERT_EQ(zsr_render_frame(r, 2), ZSR_ERR_DEVICE_LOST);
    int status = -1;
    std::string err;
    std::thread([&] {
        status = zsr_recover(r);
        err = zsr_last_error();
    }).join();
    EXPECT_EQ(status, ZSR_ERR_STATE);
    EXPECT_NE(err.find("thread"), std::string::npos) << err;
    ASSERT_EQ(zsr_recover(r), ZSR_OK) << zsr_last_error();
    EXPECT_EQ(zsr_render_frame(r, 3), ZSR_OK) << zsr_last_error();
    zsr_destroy(r);
}

// Item 3: zsr_destroy from another thread only logs; the renderer stays usable on its creating thread.
TEST(FinalReview, DestroyFromAnotherThreadIsRefused) {
    zsr_create_desc d = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, 64, 64);
    zsr_renderer* r = nullptr;
    ASSERT_EQ(zsr_create(&d, &r), ZSR_OK) << zsr_last_error();
    zsr::internalRenderer(r)->setOptions({false});
    ASSERT_EQ(zsr_render_frame(r, 1), ZSR_OK);
    std::string err;
    std::thread([&] {
        zsr_destroy(r);
        err = zsr_last_error();
    }).join();
    EXPECT_NE(err.find("thread"), std::string::npos) << err;
    EXPECT_EQ(zsr_render_frame(r, 2), ZSR_OK) << "the renderer must survive a refused destroy";
    zsr_destroy(r);
    EXPECT_EQ(std::string(zsr_last_error()), "");
}

// Item 10: zsr_recover restarts the frame-interval window too.
TEST(FinalReview, RecoverResetsFrameIntervals) {
    zsr_create_desc d = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, 64, 64);
    zsr_renderer* r = nullptr;
    ASSERT_EQ(zsr_create(&d, &r), ZSR_OK) << zsr_last_error();
    zsr::internalRenderer(r)->setOptions({false});
    for (int i = 0; i < 6; ++i) {
        ASSERT_EQ(zsr_render_frame(r, 1'000'000'000LL + i * 16'000'000LL), ZSR_OK);
        std::this_thread::sleep_for(2ms);
    }
    ASSERT_GT(getStats(r).frame_interval_ms_p50, 0.0f);
    zsr::internalRenderer(r)->debugSimulateDeviceLoss();
    ASSERT_EQ(zsr_render_frame(r, 2'000'000'000LL), ZSR_ERR_DEVICE_LOST);
    ASSERT_EQ(zsr_recover(r), ZSR_OK) << zsr_last_error();
    const zsr_stats s = getStats(r);
    EXPECT_EQ(s.frame_interval_ms_p50, -1.0f) << "intervals from the lost device survived zsr_recover";
    EXPECT_EQ(s.frame_interval_ms_p99, -1.0f);
    zsr_destroy(r);
}

// Item 9: timestamps at the int64 limits (untrusted ring data) give no overflow: the readout age saturates instead of
// wrapping, and nothing non-finite comes out.
TEST(FinalReview, ExtremeTimestampsSaturate) {
    Offscreen o(640, 400);
    ASSERT_NE(o.r, nullptr);
    zsr::gpu::RenderOptions opt = o.impl()->options();
    opt.drawText = true;
    o.impl()->setOptions(opt);
    setDisplay(o.r, [](zsr_display_settings& s) { s.features = ZSR_FEAT_TIME_TICKS | ZSR_FEAT_CROSSHAIR; });
    FakeRing ring(4096, 64);
    ASSERT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK);
    std::vector<float> row(4096, -90.0f);
    constexpr int64_t kMin = std::numeric_limits<int64_t>::min(), kMax = std::numeric_limits<int64_t>::max();
    for (int k = 0; k < 40; ++k) ring.write(row, 100e6, kSceneSpanHz, kMin + 1 + k * 50'000'000LL);
    const zsr::Rect wf = o.layout().waterfall;
    ASSERT_EQ(pointerMove(o.r, 320.0f, wf.y + 3.0f), ZSR_OK);  // the newest rows of the waterfall
    o.drain(kMax);
    ASSERT_EQ(zsr_render_frame(o.r, kMax), ZSR_OK);
    zsr_cursor_readout ro{};
    ro.struct_size = sizeof ro;
    ASSERT_EQ(zsr_get_cursor_readout(o.r, &ro), ZSR_OK);
    EXPECT_EQ(ro.region, 2);
    EXPECT_TRUE(std::isfinite(ro.seconds_ago));
    EXPECT_GT(ro.seconds_ago, 1e9f) << "the age of a row 2^64 ns old wrapped around";
    // The other way round: rows stamped at the top of the range, rendered at the bottom: age 0, not huge.
    for (int k = 0; k < 40; ++k) ring.write(row, 100e6, kSceneSpanHz, kMax - 1 - (39 - k) * 50'000'000LL);
    o.drain(kMin + 1);
    ASSERT_EQ(zsr_render_frame(o.r, kMin + 1), ZSR_OK);
    ASSERT_EQ(zsr_get_cursor_readout(o.r, &ro), ZSR_OK);
    EXPECT_TRUE(std::isfinite(ro.seconds_ago));
    EXPECT_EQ(ro.seconds_ago, 0.0f);
}

// Item 11: 2048 overlapping full-width bands cost one pass over the columns and at most 64 band labels per frame, so
// the text layout cache doesn't thrash and a frame stays quick.
TEST(FinalReview, ManyOverlappingBandsStayCheap) {
    Offscreen o(640, 400);
    ASSERT_NE(o.r, nullptr);
    zsr::gpu::RenderOptions opt = o.impl()->options();
    opt.drawText = true;
    o.impl()->setOptions(opt);
    setDisplay(o.r, [](zsr_display_settings& s) { s.features = ZSR_FEAT_BAND_STRIP; });
    ASSERT_EQ(zsr_set_center_frequency(o.r, 100e6, 0), ZSR_OK);
    ASSERT_EQ(zsr_set_sample_rate(o.r, 2.048e6), ZSR_OK);
    std::string json = R"({"name":"many","bands":[)";
    for (int i = 0; i < 2048; ++i) {
        if (i) json += ',';
        json += R"({"name":"Band )" + std::to_string(i) + R"(","type":"amateur","start":98000000,"end":102000000})";
    }
    json += "]}";
    ASSERT_EQ(zsr_set_band_plan_json(o.r, json.c_str()), ZSR_OK) << zsr_last_error();
    ASSERT_EQ(zsr_render_frame(o.r, 1'000'000'000), ZSR_OK);
    const auto t0 = std::chrono::steady_clock::now();
    constexpr int kFrames = 5;
    for (int i = 1; i <= kFrames; ++i) {
        ASSERT_EQ(zsr_set_view(o.r, 1000.0 * i, 2.0e6, 0), ZSR_OK);  // a change every frame
        ASSERT_EQ(zsr_render_frame(o.r, 1'000'000'000 + i * 16'000'000LL), ZSR_OK);
    }
    const double msPerFrame =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / kFrames;
    EXPECT_LT(msPerFrame, 1000.0);
    EXPECT_LE(o.impl()->text().cachedLayouts(), 64u + 64u) << "band labels thrash the layout cache";
}

// Item 13: bins that have never been finite are left out of a column's mean, min and count (whole blocks and the partial
// ends alike); a column with no seeded bin shows kHistoryMinDb.
TEST(FinalReview, UnseededBinsLeftOutOfColumnMean) {
    Offscreen o(128, 400);
    ASSERT_NE(o.r, nullptr);
    constexpr uint32_t kBins = 524288;
    // 4000 bins per pixel from bin 1000 (as Spectrum.WideFftColumnsMatchCpuReference).
    ASSERT_EQ(zsr_set_view(o.r, -20093.75, 2.0e6, 0), ZSR_OK);
    FakeRing ring(kBins, 2);
    ASSERT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK);
    std::vector<float> d(kBins, -100.0f);
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    // Column 5 = bins [21000, 25000): the first half never finite (partial block + whole blocks).
    for (uint32_t b = 21000; b < 23000; ++b) d[b] = nan;
    for (uint32_t b = 23000; b < 25000; ++b) d[b] = -80.0f;
    // Column 9 = bins [37000, 41000): never finite at all.
    for (uint32_t b = 37000; b < 41000; ++b) d[b] = nan;
    ring.write(d, 100e6, kSceneSpanHz, 1'000'000'000LL);
    o.drain(1'100'000'000LL);
    ASSERT_EQ(zsr_render_frame(o.r, 1'100'000'000LL), ZSR_OK);
    const auto cols = o.impl()->spectrum().debugReadColumns();
    ASSERT_EQ(cols.size(), 128u);
    EXPECT_FLOAT_EQ(cols[5][0], -80.0f);
    EXPECT_FLOAT_EQ(cols[5][1], -80.0f) << "an unseeded bin pulled the column minimum down";
    EXPECT_NEAR(cols[5][2], -80.0f, 1e-3f) << "an unseeded bin was averaged in as -300 dB";
    EXPECT_FLOAT_EQ(cols[9][0], -300.0f);
    EXPECT_FLOAT_EQ(cols[9][2], -300.0f);
    EXPECT_NEAR(cols[4][2], -100.0f, 1e-3f);
}

// Re-review N1: zsr_destroy on the creating thread while another thread's zsr_render_frame is finishing (its callback
// just returned, its offscreen lock not yet released) waits for that frame instead of freeing the lock under it. The
// window is narrow, so the race is repeated; a regression shows up as a crash or a hang (bounded by the CTest timeout).
TEST(FinalReview, DestroyWaitsForInFlightOffscreenFrame) {
    for (int i = 0; i < 50; ++i) {
        struct Ctx {
            HANDLE entered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        } ctx;
        zsr_create_desc d = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, 32, 32);
        d.callback = [](const zsr_request*, void* u) {
            SetEvent(static_cast<Ctx*>(u)->entered);
            std::this_thread::sleep_for(2ms);
        };
        d.user = &ctx;
        zsr_renderer* r = nullptr;
        ASSERT_EQ(zsr_create(&d, &r), ZSR_OK) << zsr_last_error();
        zsr::internalRenderer(r)->setOptions({false});
        zsr_request q{};
        q.struct_size = sizeof q;
        q.kind = ZSR_REQ_CURSOR;
        zsr::internalRenderer(r)->debugPostRequest(q, 1);
        std::thread t([r] { zsr_render_frame(r, 1'000'000'000); });
        ASSERT_EQ(WaitForSingleObject(ctx.entered, 5000), WAIT_OBJECT_0) << "iteration " << i;
        zsr_destroy(r);  // the creating thread, while the frame thread leaves zsr_render_frame
        EXPECT_EQ(std::string(zsr_last_error()), "") << "iteration " << i;
        t.join();
        CloseHandle(ctx.entered);
    }
}
