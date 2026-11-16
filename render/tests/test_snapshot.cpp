// SPDX-License-Identifier: GPL-3.0-or-later
// PNG snapshot with burned-in axes (Task 13). Offscreen 640 x 400 at scale 1.0 with drawText on, scene A of 120 rows
// (FakeRing(4096, 120) + drain, R1) and one zsr_render_frame before the snapshot. Text is checked by presence and
// position, never by exact glyphs (P18). Every test writes under its own temp directory, removed at the end.
#include <gtest/gtest.h>

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "core/layout.h"
#include "gpu/png_wic.h"
#include "gpu/renderer.h"
#include "gpu/snapshot.h"
#include "support/fake_ring.h"
#include "support/golden.h"
#include "support/offscreen.h"
#include "support/scene.h"
#include "support/test_env.h"
#include "zeesdr_render.h"

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace zsr_test;

namespace {

constexpr int64_t kMs = 1'000'000;
constexpr int kW = 640, kH = 400;

int64_t sceneTs(int row) { return kSceneFirstTsNs + static_cast<int64_t>(row) * kSceneRowNs; }

#define CREATE_HWND_OR_SKIP(r, desc)                                                                \
    do {                                                                                            \
        zsr_status st_ = zsr_create(&(desc), &(r));                                                 \
        if (st_ != ZSR_OK && !dwmCompositionEnabled()) GTEST_SKIP() << "DWM composition disabled"; \
        ASSERT_EQ(st_, ZSR_OK) << zsr_last_error();                                                 \
    } while (0)

// A unique temp directory, removed (with everything in it) on destruction.
struct TempDir {
    fs::path dir;
    TempDir() {
        static std::atomic<int> n{0};
        dir = fs::temp_directory_path() /
              (L"zsr_snap_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(++n));
        fs::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};

std::string utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}
std::string utf8(const fs::path& p) { return utf8(p.wstring()); }

bool hasTmpFiles(const fs::path& dir) {
    std::error_code ec;
    if (!fs::exists(dir, ec)) return false;
    for (const auto& e : fs::directory_iterator(dir, ec))
        if (e.path().extension() == L".tmp") return true;
    return false;
}

Image decode(const fs::path& p) {
    Image img;
    EXPECT_HRESULT_SUCCEEDED(zsr::gpu::decodePngBgra(p.wstring(), img.bgra, img.w, img.h)) << utf8(p);
    return img;
}

double lum(const Image& img, int x, int y) {
    const uint8_t* p = &img.bgra[(static_cast<size_t>(y) * img.w + x) * 4];
    return (0.2126 * p[2] + 0.7152 * p[1] + 0.0722 * p[0]) / 255.0;
}
int brightIn(const Image& img, int x0, int y0, int x1, int y1) {
    int n = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) n += lum(img, x, y) > 0.6 ? 1 : 0;
    return n;
}

void setText(Offscreen& o, bool on) {
    zsr::gpu::RenderOptions opt = o.impl()->options();
    opt.drawText = on;
    o.impl()->setOptions(opt);
}

zsr_status pointer(zsr_renderer* r, int32_t kind, float x, float y, int64_t timeUs = 0) {
    zsr_pointer_event e{};
    e.struct_size = sizeof e;
    e.kind = kind;
    e.device = ZSR_DEV_MOUSE;
    e.x = x;
    e.y = y;
    e.time_us = timeUs;
    return zsr_pointer(r, &e);
}

// Offscreen, drawText on, time ticks on, scene A of 120 rows at 100 MHz, drained and rendered once at now().
struct Scene {
    Offscreen o;
    FakeRing ring;
    explicit Scene(int w = kW, int h = kH, float scale = 1.0f) : o(w, h, scale), ring(4096, 300) {
        if (!o.r) return;
        setText(o, true);
        setDisplay(o.r, [](zsr_display_settings& d) { d.features = ZSR_FEAT_TIME_TICKS; });
        EXPECT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK) << zsr_last_error();
        feedSceneA(ring, 300, 4096, 100e6);
        o.drain(now());
    }
    int64_t now() const { return sceneTs(299) + 100 * kMs; }
};

}  // namespace

TEST(Snapshot, WritesPngWithMargins) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    TempDir tmp;
    // The crosshair-free reference frame.
    const Image ref = s.o.frame(s.now());
    ASSERT_EQ(ref.w, kW);
    // A pointer over the frame with the crosshair on: the live frame now carries a crosshair and readout card ...
    setDisplay(s.o.r, [](zsr_display_settings& d) { d.features = ZSR_FEAT_TIME_TICKS | ZSR_FEAT_CROSSHAIR; });
    ASSERT_EQ(pointer(s.o.r, ZSR_PTR_MOVE, 300.0f, 300.0f), ZSR_OK);
    Image live;
    for (int i = 0; i < 3; ++i) live = s.o.frame(s.now());
    const auto liveVsRef = compareImages(live, ref, 6);
    ASSERT_GT(liveVsRef.fractionOver, 0.0) << "precondition: the crosshair is drawn in the live frame";
    // ... but the snapshot never contains it.
    const fs::path png = tmp.dir / L"snap.png";
    ASSERT_EQ(zsr_snapshot_png(s.o.r, utf8(png).c_str()), ZSR_OK) << zsr_last_error();
    EXPECT_FALSE(hasTmpFiles(tmp.dir));
    char dump[MAX_PATH] = {};  // ZSR_SNAPSHOT_DUMP: manual inspection, copy the PNG there
    size_t dumpLen = 0;
    getenv_s(&dumpLen, dump, sizeof dump, "ZSR_SNAPSHOT_DUMP");
    if (dumpLen > 1) {
        std::error_code ec;
        fs::copy_file(png, fs::path(dump), fs::copy_options::overwrite_existing, ec);
    }

    const Image img = decode(png);
    ASSERT_EQ(img.w, 696);  // 640 + 56 DIP (R5)
    ASSERT_EQ(img.h, 448);  // 400 + 20 + 28 DIP
    // Fully opaque: scene alpha is the bloom key and must never leak into the file.
    for (size_t i = 3; i < img.bgra.size(); i += 4)
        ASSERT_EQ(img.bgra[i], 255) << "pixel " << i / 4 << " is not opaque";
    // Text in the left margin (time labels) and the top margin (header).
    EXPECT_GT(brightIn(img, 0, 20, 56, 20 + kH), 100) << "fewer than 2 time labels in the left margin";
    EXPECT_GT(brightIn(img, 56, 0, img.w, 20), 50) << "no header text in the top margin";
    // The frequency axis labels in the bottom margin.
    EXPECT_GT(brightIn(img, 56, 20 + kH, img.w, img.h), 50) << "no frequency labels in the bottom margin";
    // The corner is empty Night.
    EXPECT_TRUE(isNight(img, 2, 2));
    // The crop is the crosshair-free frame at the same now_ns (P18 tolerance), except the in-frame time labels at the
    // waterfall's left edge, which the snapshot leaves out (Snapshot.NoTimeLabelsInsideFrame).
    const Image inner = crop(img, zsr::Rect{56, 20, kW, kH});
    ASSERT_EQ(inner.w, kW);
    ASSERT_EQ(inner.h, kH);
    const zsr::Rect wf = s.o.layout().waterfall;
    for (const zsr::Rect& part : {zsr::Rect{80, 0, kW - 80.0f, kH}, zsr::Rect{0, 0, 80, wf.y}}) {
        const auto cmp = compareImages(crop(inner, part), crop(ref, part), 6);
        EXPECT_LE(cmp.fractionOver, 0.005) << "crop differs from the reference frame at x " << part.x;
        EXPECT_LE(cmp.maxDelta, 48);
    }
    // The snapshot did not disturb the live renderer: the next frame is the live frame again.
    const Image after = s.o.frame(s.now());
    const auto aft = compareImages(after, live, 6);
    EXPECT_LE(aft.fractionOver, 0.005);
}

TEST(Snapshot, SizeScalesWithDpi) {
    Scene s(600, 300, 1.5f);
    ASSERT_NE(s.o.r, nullptr);
    TempDir tmp;
    ASSERT_EQ(s.o.frame(s.now()).w, 600);
    const fs::path png = tmp.dir / L"hidpi.png";
    ASSERT_EQ(zsr_snapshot_png(s.o.r, utf8(png).c_str()), ZSR_OK) << zsr_last_error();
    const Image img = decode(png);
    EXPECT_EQ(img.w, 600 + 84);       // 56 DIP * 1.5
    EXPECT_EQ(img.h, 300 + 30 + 42);  // (20 + 28) DIP * 1.5
}

TEST(Snapshot, UnicodePath) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    TempDir tmp;
    const fs::path sub = tmp.dir / L"snäp 测试";
    fs::create_directories(sub);
    ASSERT_EQ(s.o.frame(s.now()).w, kW);
    const fs::path png = sub / L"w.png";
    ASSERT_EQ(zsr_snapshot_png(s.o.r, utf8(png).c_str()), ZSR_OK) << zsr_last_error();
    const Image img = decode(png);
    EXPECT_EQ(img.w, 696);
    EXPECT_EQ(img.h, 448);
    EXPECT_FALSE(hasTmpFiles(sub));
}

TEST(Snapshot, MissingDirectoryIsIoError) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    TempDir tmp;
    ASSERT_EQ(s.o.frame(s.now()).w, kW);
    const fs::path png = tmp.dir / L"no such dir" / L"w.png";
    EXPECT_EQ(zsr_snapshot_png(s.o.r, utf8(png).c_str()), ZSR_ERR_IO);
    const std::string msg = zsr_last_error();
    EXPECT_NE(msg.find("0x"), std::string::npos) << "the message carries the HRESULT: " << msg;
    EXPECT_FALSE(fs::exists(png));
    EXPECT_FALSE(hasTmpFiles(tmp.dir));
    EXPECT_FALSE(fs::exists(fs::path(png.wstring() + L".tmp")));
    // A failed move (the target is a directory) leaves no .tmp either.
    const fs::path dirTarget = tmp.dir / L"target.png";
    fs::create_directories(dirTarget);
    EXPECT_EQ(zsr_snapshot_png(s.o.r, utf8(dirTarget).c_str()), ZSR_ERR_IO);
    EXPECT_FALSE(hasTmpFiles(tmp.dir));
}

TEST(Snapshot, OverwritesExisting) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    TempDir tmp;
    ASSERT_EQ(s.o.frame(s.now()).w, kW);
    const fs::path png = tmp.dir / L"w.png";
    {
        std::ofstream f(png, std::ios::binary);
        f << "0123456789";
    }
    ASSERT_EQ(fs::file_size(png), 10u);
    ASSERT_EQ(zsr_snapshot_png(s.o.r, utf8(png).c_str()), ZSR_OK) << zsr_last_error();
    const Image img = decode(png);
    EXPECT_EQ(img.w, 696);
    EXPECT_EQ(img.h, 448);
    EXPECT_FALSE(hasTmpFiles(tmp.dir));
}

TEST(Snapshot, RejectsBadPaths) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    TempDir tmp;
    ASSERT_EQ(s.o.frame(s.now()).w, kW);
    EXPECT_EQ(zsr_snapshot_png(s.o.r, ""), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_snapshot_png(s.o.r, nullptr), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_snapshot_png(nullptr, "x.png"), ZSR_ERR_INVALID_ARG);
    // Invalid UTF-8: a lone continuation byte, an overlong form, a truncated sequence, a surrogate.
    for (const char* bad : {"\x80.png", "\xC0\xAF.png", "\xE4\xB8.png", "\xED\xA0\x80.png", "\xFF\xFE.png"}) {
        const std::string p = utf8(tmp.dir) + "\\" + bad;
        EXPECT_EQ(zsr_snapshot_png(s.o.r, p.c_str()), ZSR_ERR_INVALID_ARG) << p;
    }
    // The device namespace is not a place a host may point a snapshot at.
    EXPECT_EQ(zsr_snapshot_png(s.o.r, "\\\\.\\pipe\\zsr_snapshot"), ZSR_ERR_INVALID_ARG);
    EXPECT_FALSE(hasTmpFiles(tmp.dir));
    EXPECT_TRUE(fs::is_empty(tmp.dir));
}

TEST(Snapshot, OffscreenBeforeFirstFrameIsStateError) {
    Offscreen o(kW, kH);
    ASSERT_NE(o.r, nullptr);
    TempDir tmp;
    const fs::path png = tmp.dir / L"w.png";
    EXPECT_EQ(zsr_snapshot_png(o.r, utf8(png).c_str()), ZSR_ERR_STATE);
    EXPECT_FALSE(fs::exists(png));
    EXPECT_FALSE(hasTmpFiles(tmp.dir));
}

// Moved from Task 12 (R3): a snapshot from inside a request callback is a state error and writes nothing.
TEST(Snapshot, FromCallbackIsStateError) {
    struct Ctx {
        zsr_renderer* r = nullptr;
        std::string path;
        std::atomic<int> tunes{0};
        std::atomic<int> statuses{0};
        zsr_status status = ZSR_OK;
    } ctx;
    TempDir tmp;
    ctx.path = utf8(tmp.dir / L"cb.png");
    zsr_create_desc d = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, kW, kH);
    d.callback = [](const zsr_request* q, void* u) {
        auto* c = static_cast<Ctx*>(u);
        if (q->kind != ZSR_REQ_TUNE) return;
        ++c->tunes;
        c->status = zsr_snapshot_png(c->r, c->path.c_str());
        ++c->statuses;
    };
    d.user = &ctx;
    ASSERT_EQ(zsr_create(&d, &ctx.r), ZSR_OK) << zsr_last_error();
    ASSERT_EQ(zsr_set_center_frequency(ctx.r, 100e6, 0), ZSR_OK);
    ASSERT_EQ(zsr_set_sample_rate(ctx.r, 2.048e6), ZSR_OK);
    ASSERT_EQ(zsr_set_vfos_json(ctx.r, R"([{"name":"Radio","offsetHz":0,"bandwidthHz":200000,"selected":true}])"),
              ZSR_OK);
    ASSERT_EQ(zsr_render_frame(ctx.r, 1'000'000'000), ZSR_OK);
    // A double click on the waterfall (below the 30 % spectrum): tunes the selected VFO.
    for (int64_t t0 : {1'000'000LL, 1'200'000LL}) {
        ASSERT_EQ(pointer(ctx.r, ZSR_PTR_DOWN, 600.0f, 300.0f, t0), ZSR_OK);
        ASSERT_EQ(pointer(ctx.r, ZSR_PTR_UP, 600.0f, 300.0f, t0 + 50'000), ZSR_OK);
    }
    ASSERT_EQ(zsr_render_frame(ctx.r, 1'016'000'000), ZSR_OK) << zsr_last_error();
    ASSERT_EQ(ctx.tunes.load(), 1) << "the double click should produce one TUNE request";
    ASSERT_EQ(ctx.statuses.load(), 1);
    EXPECT_EQ(ctx.status, ZSR_ERR_STATE);
    EXPECT_FALSE(fs::exists(tmp.dir / L"cb.png"));
    EXPECT_FALSE(hasTmpFiles(tmp.dir));
    // Outside the callback the same call works.
    EXPECT_EQ(zsr_snapshot_png(ctx.r, ctx.path.c_str()), ZSR_OK) << zsr_last_error();
    EXPECT_TRUE(fs::exists(tmp.dir / L"cb.png"));
    zsr_destroy(ctx.r);
}

TEST(Snapshot, FromHwndTargetWorks) {
    HiddenWindow win(320, 200);
    ASSERT_NE(win.hwnd(), nullptr);
    zsr_create_desc d = makeDesc(ZSR_TARGET_HWND, win.hwnd(), 320, 200);
    zsr_renderer* r = nullptr;
    CREATE_HWND_OR_SKIP(r, d);
    ASSERT_TRUE(waitFor([&] { return getStats(r).frames_rendered >= 1; }, 5s));
    TempDir tmp;
    const fs::path png = tmp.dir / L"hwnd.png";
    const auto t0 = std::chrono::steady_clock::now();
    ASSERT_EQ(zsr_snapshot_png(r, utf8(png).c_str()), ZSR_OK) << zsr_last_error();
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 5s);
    const Image img = decode(png);
    EXPECT_EQ(img.w, 320 + 56);
    EXPECT_EQ(img.h, 200 + 48);
    for (size_t i = 3; i < img.bgra.size(); i += 4) ASSERT_EQ(img.bgra[i], 255);
    EXPECT_GT(brightIn(img, 56, 0, img.w, 20), 50) << "no header text";
    EXPECT_FALSE(hasTmpFiles(tmp.dir));
    // The render thread still works afterwards.
    const uint64_t n = getStats(r).frames_rendered;
    EXPECT_EQ(zsr_set_view(r, 0, 1e6, 0), ZSR_OK);
    EXPECT_TRUE(waitFor([&] { return getStats(r).frames_rendered > n; }, 5s));
    zsr_destroy(r);
}

// A snapshot waiting for a render thread that never gets to it (the thread is stuck in a host callback) is released
// with an error when the renderer is destroyed: not left to time out, and the waiter touches nothing freed.
TEST(Snapshot, PendingSnapshotIsReleasedByDestroy) {
    struct Blocking {
        HANDLE entered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        std::atomic<int> calls{0};
    };
    HiddenWindow win(320, 200);
    ASSERT_NE(win.hwnd(), nullptr);
    auto* blk = new Blocking;  // leaked on purpose: the abandoned render thread may still use it
    zsr_create_desc d = makeDesc(ZSR_TARGET_HWND, win.hwnd(), 320, 200);
    d.callback = [](const zsr_request* q, void* u) {
        auto* b = static_cast<Blocking*>(u);
        if (q->kind != ZSR_REQ_VIEW) return;
        if (++b->calls == 1) {
            SetEvent(b->entered);
            WaitForSingleObject(b->release, 8000);  // bounded
        }
    };
    d.user = blk;
    zsr_renderer* r = nullptr;
    CREATE_HWND_OR_SKIP(r, d);
    ASSERT_TRUE(waitFor([&] { return getStats(r).frames_rendered >= 1; }, 5s));
    auto* impl = zsr::internalRenderer(r);
    impl->debugSetStopTimeoutMs(200);
    zsr_request q{};
    q.struct_size = sizeof q;
    q.kind = ZSR_REQ_VIEW;
    q.b = 1e6;
    impl->debugPostRequest(q, 1);
    ASSERT_EQ(WaitForSingleObject(blk->entered, 5000), WAIT_OBJECT_0) << "the callback never ran";
    TempDir tmp;
    const std::string path = utf8(tmp.dir / L"pending.png");
    std::atomic<int> status{-1};
    std::atomic<bool> returned{false};
    std::chrono::steady_clock::time_point doneAt;
    std::thread waiter([&] {
        status = zsr_snapshot_png(r, path.c_str());
        doneAt = std::chrono::steady_clock::now();
        returned = true;
    });
    std::this_thread::sleep_for(300ms);  // let the request queue behind the stuck render thread
    EXPECT_FALSE(returned.load()) << "the snapshot cannot have completed while the render thread is stuck";
    const auto t0 = std::chrono::steady_clock::now();
    zsr_destroy(r);  // the stop times out; the pending snapshot is released
    EXPECT_TRUE(waitFor([&] { return returned.load(); }, 3s)) << "the waiter was not released";
    waiter.join();
    EXPECT_LT(doneAt - t0, 3s);
    EXPECT_EQ(status.load(), ZSR_ERR_STATE);
    SetEvent(blk->release);
    std::this_thread::sleep_for(300ms);
    EXPECT_FALSE(fs::exists(tmp.dir / L"pending.png")) << "nothing is written for a released snapshot";
    EXPECT_FALSE(hasTmpFiles(tmp.dir));
}

// Fix round 1.
TEST(Snapshot, CancelledWriteLeavesNothing) {
    TempDir tmp;
    const std::vector<uint8_t> px(4 * 4 * 4, 255);
    std::string err;
    const fs::path png = tmp.dir / L"c.png";
    EXPECT_EQ(zsr::gpu::writePngAtomic(png.wstring(), px, 4, 4, err, [] { return false; }), ZSR_ERR_STATE);
    EXPECT_TRUE(fs::is_empty(tmp.dir)) << "neither the file nor a .tmp may remain";
    EXPECT_EQ(zsr::gpu::writePngAtomic(png.wstring(), px, 4, 4, err, [] { return true; }), ZSR_OK) << err;
    EXPECT_TRUE(fs::exists(png));
}

TEST(Snapshot, NeverTouchesUsersTmpFile) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    TempDir tmp;
    ASSERT_EQ(s.o.frame(s.now()).w, kW);
    const fs::path png = tmp.dir / L"w.png";
    const fs::path user = tmp.dir / L"w.png.tmp";
    {
        std::ofstream f(user, std::ios::binary);
        f << "mine";
    }
    ASSERT_EQ(zsr_snapshot_png(s.o.r, utf8(png).c_str()), ZSR_OK) << zsr_last_error();
    ASSERT_TRUE(fs::exists(user));
    EXPECT_EQ(fs::file_size(user), 4u);
    // A failure leaves it alone too.
    EXPECT_EQ(zsr_snapshot_png(s.o.r, utf8(tmp.dir / L"nodir" / L"w.png").c_str()), ZSR_ERR_IO);
    EXPECT_EQ(fs::file_size(user), 4u);
}

// zsr_read_pixels keeps returning the last live frame (with its crosshair), not the snapshot.
TEST(Snapshot, ReadPixelsStillReturnsLiveFrame) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    TempDir tmp;
    setDisplay(s.o.r, [](zsr_display_settings& d) { d.features = ZSR_FEAT_TIME_TICKS | ZSR_FEAT_CROSSHAIR; });
    ASSERT_EQ(pointer(s.o.r, ZSR_PTR_MOVE, 300.0f, 300.0f), ZSR_OK);
    Image live;
    for (int i = 0; i < 3; ++i) live = s.o.frame(s.now());
    ASSERT_EQ(zsr_snapshot_png(s.o.r, utf8(tmp.dir / L"a.png").c_str()), ZSR_OK) << zsr_last_error();
    size_t needed = 0;
    int32_t w = 0, h = 0;
    Image after;
    zsr_read_pixels(s.o.r, nullptr, 0, &needed, &w, &h);
    after.bgra.resize(needed);
    ASSERT_EQ(zsr_read_pixels(s.o.r, after.bgra.data(), needed, &needed, &w, &h), ZSR_OK);
    after.w = w;
    after.h = h;
    EXPECT_EQ(w, kW);
    EXPECT_EQ(after.bgra, live.bgra);
    // And the next frame is the live frame again (crosshair present).
    const Image next = s.o.frame(s.now());
    EXPECT_LE(compareImages(next, live, 6).fractionOver, 0.005);
}

// Fix round 1: the snapshot carries the time labels in its left margin only. Inside the frame the tick lines stay
// but the in-frame time labels are suppressed (they would repeat the margin labels over the waterfall).
TEST(Snapshot, NoTimeLabelsInsideFrame) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    TempDir tmp;
    const Image live = s.o.frame(s.now());
    setText(s.o, false);
    const Image bare = s.o.frame(s.now());  // the same frame without any text: the labels' background
    setText(s.o, true);
    s.o.frame(s.now());  // the options latch at the next frame: the snapshot redraws with text on
    const zsr::Rect wf = s.o.layout().waterfall;
    // Precondition: the live frame has time-label pixels near the waterfall's left edge.
    int liveLabel = 0;
    for (int y = static_cast<int>(wf.y); y < kH; ++y)
        for (int x = 0; x < 80; ++x) liveLabel += lum(live, x, y) > 0.6 && lum(bare, x, y) <= 0.6 ? 1 : 0;
    ASSERT_GT(liveLabel, 20) << "precondition: the live frame draws time labels in the waterfall";
    const fs::path png = tmp.dir / L"snap.png";
    ASSERT_EQ(zsr_snapshot_png(s.o.r, utf8(png).c_str()), ZSR_OK) << zsr_last_error();
    const Image inner = crop(decode(png), zsr::Rect{56, 20, kW, kH});
    int snapLabel = 0;
    for (int y = static_cast<int>(wf.y); y < kH; ++y)
        for (int x = 0; x < 80; ++x) snapLabel += lum(inner, x, y) > 0.6 && lum(bare, x, y) <= 0.6 ? 1 : 0;
    EXPECT_EQ(snapLabel, 0) << "the snapshot still draws time labels inside the waterfall";
    // The tick lines are kept: inside the frame the snapshot matches the text-free frame.
    EXPECT_LE(compareImages(crop(inner, zsr::Rect{0, wf.y, kW, wf.h}), crop(bare, zsr::Rect{0, wf.y, kW, wf.h}), 6)
                  .fractionOver,
              0.005);
}
