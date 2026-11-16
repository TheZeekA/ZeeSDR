// SPDX-License-Identifier: GPL-3.0-or-later
// Device, targets, render thread, device-loss recovery and the golden harness (zsr_gpu_tests, WARP by default).
#include <gtest/gtest-spi.h>
#include <gtest/gtest.h>

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include <wrl/client.h>

#include "gpu/device.h"
#include "gpu/png_wic.h"
#include "gpu/renderer.h"
#include "gpu/target.h"
#include "support/fake_ring.h"
#include "support/golden.h"
#include "support/offscreen.h"
#include "support/scene.h"
#include "support/test_env.h"
#include "zeesdr_render.h"

using Microsoft::WRL::ComPtr;
using namespace std::chrono_literals;
using namespace zsr_test;

namespace {

// Every pixel is Night (#0B1020) within +-1 per channel. Returns the number of other pixels.
int countNonNight(const Image& img) {
    int bad = 0;
    for (size_t i = 0; i + 3 < img.bgra.size(); i += 4) {
        if (std::abs(img.bgra[i] - 0x20) > 1 || std::abs(img.bgra[i + 1] - 0x10) > 1 ||
            std::abs(img.bgra[i + 2] - 0x0B) > 1)
            ++bad;
    }
    return bad;
}

// Creates an HWND renderer; skips the test when DWM composition is off and creation fails (R16).
#define CREATE_HWND_OR_SKIP(r, desc)                                                                \
    do {                                                                                            \
        zsr_status st_ = zsr_create(&(desc), &(r));                                                 \
        if (st_ != ZSR_OK && !dwmCompositionEnabled()) GTEST_SKIP() << "DWM composition disabled"; \
        ASSERT_EQ(st_, ZSR_OK) << zsr_last_error();                                                 \
    } while (0)

// A stand-in for WinUI's SwapChainPanel: implements ISwapChainPanelNative and records SetSwapChain.
class FakePanel final : public zsr::gpu::ISwapChainPanelNative {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(zsr::gpu::ISwapChainPanelNative)) {
            *out = static_cast<zsr::gpu::ISwapChainPanelNative*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override { return --refs_; }  // stack object: never deletes itself
    HRESULT STDMETHODCALLTYPE SetSwapChain(IDXGISwapChain* sc) override {
        current = sc;
        ++calls;
        return S_OK;
    }
    ComPtr<IDXGISwapChain> current;
    int calls = 0;
    ULONG refs() const { return refs_; }

private:
    std::atomic<ULONG> refs_{1};
};

// A plain IUnknown that is not a panel.
class PlainUnknown final : public IUnknown {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        if (riid == __uuidof(IUnknown)) {
            *out = this;
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override { return --refs_; }

private:
    std::atomic<ULONG> refs_{1};
};

struct CallbackLog {
    std::atomic<int> deviceLost{0};
    std::atomic<int> other{0};
    // Re-entry results (Abi.DestroyFromCallbackIsStateError).
    zsr_renderer* self = nullptr;
    std::atomic<int> resizeStatus{-1};
    std::atomic<bool> destroyReturned{false};
    std::atomic<int> setViewStatus{-1};
};

void countingCallback(const zsr_request* req, void* user) {
    auto* log = static_cast<CallbackLog*>(user);
    if (req->struct_size == sizeof(zsr_request) && req->kind == ZSR_REQ_DEVICE_LOST)
        ++log->deviceLost;
    else
        ++log->other;
}

void reentrantCallback(const zsr_request* req, void* user) {
    auto* log = static_cast<CallbackLog*>(user);
    if (req->kind != ZSR_REQ_DEVICE_LOST) return;
    zsr_destroy(log->self);  // logged, no-op
    log->destroyReturned = true;
    log->resizeStatus = zsr_resize(log->self, 100, 100, 1.0f);
    log->setViewStatus = zsr_set_view(log->self, 0, 1e6, 0);  // allowed, must not deadlock
    ++log->deviceLost;
}

// Blocks inside the first ZSR_REQ_VIEW callback until released (Abi.NoCallbackAfterAbandonedStop).
struct BlockingLog {
    HANDLE entered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic<int> calls{0};
};

void blockingCallback(const zsr_request* req, void* user) {
    auto* log = static_cast<BlockingLog*>(user);
    if (req->kind != ZSR_REQ_VIEW) return;
    if (++log->calls == 1) {
        SetEvent(log->entered);
        WaitForSingleObject(log->release, 5000);  // bounded
    }
}

// One zsr_render_frame + zsr_read_pixels on a renderer that isn't wrapped in Offscreen.
Image renderAndRead(zsr_renderer* r, int64_t now) {
    Image img;
    if (zsr_render_frame(r, now) != ZSR_OK) return img;
    size_t needed = 0;
    int32_t w = 0, h = 0;
    zsr_read_pixels(r, nullptr, 0, &needed, &w, &h);
    img.bgra.resize(needed);
    if (zsr_read_pixels(r, img.bgra.data(), img.bgra.size(), &needed, &w, &h) != ZSR_OK) return Image{};
    img.w = w;
    img.h = h;
    return img;
}

zsr_renderer* offscreenWithCallback(CallbackLog& log, int w = 64, int h = 64) {
    zsr_create_desc d = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, w, h);
    d.callback = countingCallback;
    d.user = &log;
    zsr_renderer* r = nullptr;
    if (zsr_create(&d, &r) != ZSR_OK) return nullptr;
    zsr::internalRenderer(r)->setOptions({false, 0});
    zsr::internalRenderer(r)->setSplit(0.0f);
    return r;
}

std::filesystem::path tempDir() {
    wchar_t buf[MAX_PATH + 1] = {};
    GetTempPathW(MAX_PATH, buf);
    return std::filesystem::path(buf);
}

}  // namespace

// ---- Device ---------------------------------------------------------------------------------------------------

TEST(Device, WarpCreates) {
    zsr::gpu::DeviceBundle b;
    ASSERT_HRESULT_SUCCEEDED(zsr::gpu::createDevice(ZSR_ADAPTER_WARP, false, b));
    ASSERT_NE(b.dev, nullptr);
    ASSERT_NE(b.ctx, nullptr);
    EXPECT_GE(b.dev->GetFeatureLevel(), D3D_FEATURE_LEVEL_11_0);
    EXPECT_TRUE(b.warp);
    EXPECT_NE(b.d2dFactory, nullptr);
    EXPECT_NE(b.d2d, nullptr);
    EXPECT_NE(b.dwrite, nullptr);
    UINT support = 0;
    ASSERT_HRESULT_SUCCEEDED(b.dev->CheckFormatSupport(DXGI_FORMAT_B8G8R8A8_UNORM, &support));
    EXPECT_TRUE(support & D3D11_FORMAT_SUPPORT_RENDER_TARGET);
}

TEST(Device, SimulatedLossRecovers) {
    CallbackLog log;
    zsr_create_desc d = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, 64, 64);
    d.callback = countingCallback;
    d.user = &log;
    zsr_renderer* r = nullptr;
    ASSERT_EQ(zsr_create(&d, &r), ZSR_OK) << zsr_last_error();
    auto* impl = zsr::internalRenderer(r);
    impl->setOptions({false, 0});
    impl->setSplit(0.0f);
    ASSERT_EQ(zsr_render_frame(r, 0), ZSR_OK);

    impl->debugSimulateDeviceLoss();
    EXPECT_EQ(zsr_render_frame(r, 1), ZSR_ERR_DEVICE_LOST);
    EXPECT_EQ(log.deviceLost.load(), 1);
    EXPECT_EQ(zsr_render_frame(r, 2), ZSR_ERR_DEVICE_LOST);
    EXPECT_EQ(zsr_render_frame(r, 3), ZSR_ERR_DEVICE_LOST);
    EXPECT_EQ(log.deviceLost.load(), 1) << "DEVICE_LOST must be sent exactly once";
    EXPECT_EQ(log.other.load(), 0);

    ASSERT_EQ(zsr_recover(r), ZSR_OK) << zsr_last_error();
    ASSERT_EQ(zsr_render_frame(r, 4), ZSR_OK) << zsr_last_error();
    Image img;
    size_t needed = 0;
    int32_t w = 0, h = 0;
    zsr_read_pixels(r, nullptr, 0, &needed, &w, &h);
    img.bgra.resize(needed);
    ASSERT_EQ(zsr_read_pixels(r, img.bgra.data(), img.bgra.size(), &needed, &w, &h), ZSR_OK);
    img.w = w;
    img.h = h;
    EXPECT_EQ(w, 64);
    EXPECT_EQ(h, 64);
    EXPECT_EQ(countNonNight(img), 0);

    // A second loss after recovery is reported again (once).
    impl->debugSimulateDeviceLoss();
    EXPECT_EQ(zsr_render_frame(r, 5), ZSR_ERR_DEVICE_LOST);
    EXPECT_EQ(log.deviceLost.load(), 2);
    zsr_destroy(r);
}

TEST(Device, SimulatedLossOnRenderThreadRecovers) {
    HiddenWindow win(320, 200);
    ASSERT_NE(win.hwnd(), nullptr);
    CallbackLog log;
    zsr_create_desc d = makeDesc(ZSR_TARGET_HWND, win.hwnd(), 320, 200);
    d.callback = countingCallback;
    d.user = &log;
    zsr_renderer* r = nullptr;
    CREATE_HWND_OR_SKIP(r, d);
    ASSERT_TRUE(waitFor([&] { return getStats(r).frames_rendered >= 1; }, 5s));
    zsr::internalRenderer(r)->debugSimulateDeviceLoss();
    ASSERT_TRUE(waitFor([&] { return log.deviceLost.load() == 1; }, 5s));
    // Rendering stopped: state changes don't render while lost, and no second DEVICE_LOST arrives.
    const uint64_t frozen = getStats(r).frames_rendered;
    for (int i = 0; i < 10; ++i) {
        zsr_set_view(r, 0, 1e6 + i, 0);
        std::this_thread::sleep_for(20ms);
    }
    EXPECT_EQ(getStats(r).frames_rendered, frozen);
    EXPECT_EQ(log.deviceLost.load(), 1);
    ASSERT_EQ(zsr_recover(r), ZSR_OK) << zsr_last_error();
    EXPECT_TRUE(waitFor([&] { return getStats(r).frames_rendered > frozen; }, 5s));
    zsr_destroy(r);
}

TEST(Device, IdleLoopWakesWithin50ms) {
    HiddenWindow win(320, 200);
    ASSERT_NE(win.hwnd(), nullptr);
    zsr_create_desc d = makeDesc(ZSR_TARGET_HWND, win.hwnd(), 320, 200);
    zsr_renderer* r = nullptr;
    CREATE_HWND_OR_SKIP(r, d);
    ASSERT_TRUE(waitFor([&] { return getStats(r).frames_rendered >= 1; }, 5s)) << "no first frame";
    // Idle: nothing is dirty, so nothing is presented. Idle for longer than kWaitableTimeoutMs (1 s), so the loop
    // is on the wake-event path whatever the frame-latency waitable did after the last present.
    const uint64_t before = getStats(r).frames_rendered;
    std::this_thread::sleep_for(1200ms);
    const uint64_t idle = getStats(r).frames_rendered;
    EXPECT_EQ(idle, before) << "the renderer presented while idle";
    const auto t0 = std::chrono::steady_clock::now();
    ASSERT_EQ(zsr_set_view(r, 0, 1e6, 0), ZSR_OK);
    EXPECT_TRUE(waitFor([&] { return getStats(r).frames_rendered > idle; }, 100ms))
        << "no frame within 100 ms of zsr_set_view";
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0);
    RecordProperty("wake_ms", static_cast<int>(ms.count()));
    zsr_destroy(r);
}

// ---- Targets --------------------------------------------------------------------------------------------------

TEST(Target, OffscreenClearsToNight) {
    Offscreen off(64, 64);
    ASSERT_NE(off.r, nullptr);
    off.impl()->setSplit(0.0f);
    Image img = off.frame(0);
    ASSERT_EQ(img.w, 64);
    ASSERT_EQ(img.h, 64);
    ASSERT_EQ(img.bgra.size(), size_t{64 * 64 * 4});
    EXPECT_EQ(countNonNight(img), 0);
    EXPECT_EQ(getStats(off.r).frames_rendered, 1u);
}

TEST(Target, HwndPresents) {
    HiddenWindow win(320, 200);
    ASSERT_NE(win.hwnd(), nullptr);
    zsr_create_desc d = makeDesc(ZSR_TARGET_HWND, win.hwnd(), 320, 200);
    zsr_renderer* r = nullptr;
    CREATE_HWND_OR_SKIP(r, d);
    EXPECT_TRUE(waitFor([&] { return getStats(r).frames_rendered >= 1; }, 5s));
    EXPECT_EQ(getStats(r).adapter_is_warp, testAdapter() == ZSR_ADAPTER_WARP ? 1 : getStats(r).adapter_is_warp);
    // A resize presents at the new size.
    const uint64_t n = getStats(r).frames_rendered;
    EXPECT_EQ(zsr_resize(r, 400, 300, 1.25f), ZSR_OK) << zsr_last_error();
    EXPECT_TRUE(waitFor([&] { return getStats(r).frames_rendered > n; }, 5s));
    zsr_destroy(r);
}

TEST(Target, PanelFakeReceivesSwapChain) {
    FakePanel panel;
    zsr_create_desc d = makeDesc(ZSR_TARGET_SWAPCHAIN_PANEL, static_cast<IUnknown*>(&panel), 320, 200, 1.5f);
    zsr_renderer* r = nullptr;
    ASSERT_EQ(zsr_create(&d, &r), ZSR_OK) << zsr_last_error();
    EXPECT_NE(panel.current, nullptr);
    EXPECT_EQ(panel.calls, 1);
    ComPtr<IDXGISwapChain2> sc2;
    ASSERT_HRESULT_SUCCEEDED(panel.current.As(&sc2));
    DXGI_MATRIX_3X2_F m{};
    ASSERT_HRESULT_SUCCEEDED(sc2->GetMatrixTransform(&m));
    EXPECT_NEAR(m._11, 1.0f / 1.5f, 1e-6);
    EXPECT_NEAR(m._22, 1.0f / 1.5f, 1e-6);
    sc2.Reset();
    EXPECT_TRUE(waitFor([&] { return getStats(r).frames_rendered >= 1; }, 5s));
    zsr_destroy(r);
    EXPECT_EQ(panel.current, nullptr);
    EXPECT_EQ(panel.calls, 2);
    EXPECT_EQ(panel.refs(), 1u) << "the renderer leaked a panel reference";
}

TEST(Target, PanelRejectsWrongInterface) {
    PlainUnknown unk;
    zsr_create_desc d = makeDesc(ZSR_TARGET_SWAPCHAIN_PANEL, static_cast<IUnknown*>(&unk), 320, 200);
    zsr_renderer* r = nullptr;
    EXPECT_EQ(zsr_create(&d, &r), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(r, nullptr);
    EXPECT_NE(std::string(zsr_last_error()).find("ISwapChainPanelNative"), std::string::npos) << zsr_last_error();
    d.target = nullptr;
    EXPECT_EQ(zsr_create(&d, &r), ZSR_ERR_INVALID_ARG);
}

TEST(Target, ZeroSizePausesRendering) {
    // Offscreen: zsr_render_frame at 0x0 renders nothing.
    {
        Offscreen off(64, 64);
        ASSERT_NE(off.r, nullptr);
        ASSERT_EQ(zsr_render_frame(off.r, 0), ZSR_OK);
        ASSERT_EQ(zsr_resize(off.r, 0, 0, 1.0f), ZSR_OK) << zsr_last_error();
        for (int i = 0; i < 5; ++i) EXPECT_EQ(zsr_render_frame(off.r, i), ZSR_OK);
        EXPECT_EQ(getStats(off.r).frames_rendered, 1u);
        ASSERT_EQ(zsr_resize(off.r, 32, 16, 1.0f), ZSR_OK);
        Image img = off.frame(10);
        EXPECT_EQ(img.w, 32);
        EXPECT_EQ(img.h, 16);
        EXPECT_EQ(getStats(off.r).frames_rendered, 2u);
    }
    // HWND: the render thread stops presenting at 0x0, even with state changes, and resumes afterwards.
    HiddenWindow win(320, 200);
    ASSERT_NE(win.hwnd(), nullptr);
    zsr_create_desc d = makeDesc(ZSR_TARGET_HWND, win.hwnd(), 320, 200);
    zsr_renderer* r = nullptr;
    CREATE_HWND_OR_SKIP(r, d);
    ASSERT_TRUE(waitFor([&] { return getStats(r).frames_rendered >= 1; }, 5s));
    ASSERT_EQ(zsr_resize(r, 0, 0, 1.0f), ZSR_OK) << zsr_last_error();
    std::this_thread::sleep_for(50ms);  // a frame already in flight may still land
    const uint64_t paused = getStats(r).frames_rendered;
    const auto end = std::chrono::steady_clock::now() + 300ms;
    int i = 0;
    while (std::chrono::steady_clock::now() < end) {
        zsr_set_view(r, 0, 1e6 + (i++), 0);
        std::this_thread::sleep_for(10ms);
    }
    EXPECT_EQ(getStats(r).frames_rendered, paused) << "rendered while 0x0";
    ASSERT_EQ(zsr_resize(r, 320, 200, 1.0f), ZSR_OK);
    EXPECT_TRUE(waitFor([&] { return getStats(r).frames_rendered > paused; }, 5s));

    // Hidden pauses the same way.
    ASSERT_EQ(zsr_set_visible(r, 0), ZSR_OK);
    std::this_thread::sleep_for(50ms);
    const uint64_t hidden = getStats(r).frames_rendered;
    for (int k = 0; k < 10; ++k) {
        zsr_set_view(r, 0, 2e6 + k, 0);
        std::this_thread::sleep_for(10ms);
    }
    EXPECT_EQ(getStats(r).frames_rendered, hidden);
    ASSERT_EQ(zsr_set_visible(r, 1), ZSR_OK);
    EXPECT_TRUE(waitFor([&] { return getStats(r).frames_rendered > hidden; }, 5s));
    zsr_destroy(r);
}

TEST(Target, OversizeClamped) {
    Offscreen off(64, 64);
    ASSERT_NE(off.r, nullptr);
    ASSERT_EQ(zsr_resize(off.r, 20000, 100, 1.0f), ZSR_OK) << zsr_last_error();
    Image img = off.frame(0);
    EXPECT_EQ(img.w, 16384);
    EXPECT_EQ(img.h, 100);
    ASSERT_EQ(zsr_resize(off.r, 100, 20000, 1.0f), ZSR_OK);
    img = off.frame(1);
    EXPECT_EQ(img.w, 100);
    EXPECT_EQ(img.h, 16384);
}

// ---- Callback re-entry -----------------------------------------------------------------------------------------

TEST(Abi, DestroyFromCallbackIsStateError) {
    // Offscreen: the callback runs on the zsr_render_frame caller.
    {
        CallbackLog log;
        zsr_create_desc d = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, 64, 64);
        d.callback = reentrantCallback;
        d.user = &log;
        ASSERT_EQ(zsr_create(&d, &log.self), ZSR_OK) << zsr_last_error();
        zsr::internalRenderer(log.self)->debugSimulateDeviceLoss();
        EXPECT_EQ(zsr_render_frame(log.self, 0), ZSR_ERR_DEVICE_LOST);
        EXPECT_EQ(log.deviceLost.load(), 1);
        EXPECT_TRUE(log.destroyReturned.load());
        EXPECT_EQ(log.resizeStatus.load(), ZSR_ERR_STATE);
        EXPECT_EQ(log.setViewStatus.load(), ZSR_OK);
        // Still alive: the destroy inside the callback was a no-op.
        EXPECT_EQ(zsr_recover(log.self), ZSR_OK) << zsr_last_error();
        EXPECT_EQ(zsr_render_frame(log.self, 1), ZSR_OK);
        zsr_destroy(log.self);
    }
    // HWND: the callback runs on the render thread.
    HiddenWindow win(320, 200);
    ASSERT_NE(win.hwnd(), nullptr);
    CallbackLog log;
    zsr_create_desc d = makeDesc(ZSR_TARGET_HWND, win.hwnd(), 320, 200);
    d.callback = reentrantCallback;
    d.user = &log;
    CREATE_HWND_OR_SKIP(log.self, d);
    zsr::internalRenderer(log.self)->debugSimulateDeviceLoss();
    ASSERT_TRUE(waitFor([&] { return log.deviceLost.load() == 1; }, 5s));
    EXPECT_TRUE(log.destroyReturned.load());
    EXPECT_EQ(log.resizeStatus.load(), ZSR_ERR_STATE);
    EXPECT_EQ(log.setViewStatus.load(), ZSR_OK);
    zsr_destroy(log.self);
}

// ---- Golden harness ----------------------------------------------------------------------------------------------

TEST(Golden, CompareMath) {
    Image a;
    a.w = 100;
    a.h = 100;
    a.bgra.assign(100 * 100 * 4, 0x40);
    Image b = a;
    CompareResult same = compareImages(a, b, 6);
    EXPECT_EQ(same.fractionOver, 0.0);
    EXPECT_EQ(same.maxDelta, 0);

    b.bgra[(37 * 100 + 11) * 4 + 1] = 0x40 + 50;
    CompareResult one = compareImages(a, b, 6);
    EXPECT_DOUBLE_EQ(one.fractionOver, 1e-4);
    EXPECT_EQ(one.maxDelta, 50);

    // Within tolerance counts in maxDelta but not in fractionOver.
    Image c = a;
    c.bgra[0] = 0x40 - 6;
    CompareResult tol = compareImages(a, c, 6);
    EXPECT_EQ(tol.fractionOver, 0.0);
    EXPECT_EQ(tol.maxDelta, 6);

    Image narrow = a;
    narrow.w = 50;
    narrow.bgra.resize(50 * 100 * 4);
    CompareResult sz = compareImages(a, narrow, 6);
    EXPECT_EQ(sz.fractionOver, 1.0);
    EXPECT_EQ(sz.maxDelta, 255);

    // crop takes whole pixels of the rect.
    Image grad;
    grad.w = 10;
    grad.h = 10;
    grad.bgra.resize(400);
    for (int i = 0; i < 100; ++i) grad.bgra[i * 4] = static_cast<uint8_t>(i);
    Image cr = crop(grad, zsr::Rect{2, 3, 4, 5});
    ASSERT_EQ(cr.w, 4);
    ASSERT_EQ(cr.h, 5);
    EXPECT_EQ(cr.bgra[0], 32);                    // (2, 3)
    EXPECT_EQ(cr.bgra[(4 * 4 + 3) * 4], 7 * 10 + 5);  // (5, 7)
}

TEST(Golden, PngRoundTrip) {
    const std::filesystem::path dir = tempDir() / L"zsr_ü_测试";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    ASSERT_FALSE(ec) << ec.message();
    const std::filesystem::path file = dir / L"round_trip_ü.png";
    const int w = 37, h = 23;
    std::vector<uint8_t> src(static_cast<size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t* p = &src[(static_cast<size_t>(y) * w + x) * 4];
            p[0] = static_cast<uint8_t>(x * 7);
            p[1] = static_cast<uint8_t>(y * 11);
            p[2] = static_cast<uint8_t>((x + y) * 3);
            p[3] = 255;
        }
    ASSERT_HRESULT_SUCCEEDED(zsr::gpu::encodePngBgra(file.wstring(), src.data(), w, h, w * 4));
    std::vector<uint8_t> back;
    int bw = 0, bh = 0;
    ASSERT_HRESULT_SUCCEEDED(zsr::gpu::decodePngBgra(file.wstring(), back, bw, bh));
    EXPECT_EQ(bw, w);
    EXPECT_EQ(bh, h);
    EXPECT_EQ(back, src);
    std::filesystem::remove_all(dir, ec);
}

// ---- Scene support ----------------------------------------------------------------------------------------------

TEST(Scene, DrainIngestsAllRows) {
    FakeRing ring(4096, 300);
    feedSceneA(ring, 300);
    Offscreen off(64, 64);
    ASSERT_NE(off.r, nullptr);
    ASSERT_EQ(zsr_attach_ring(off.r, ring.header()), ZSR_OK) << zsr_last_error();
    off.drain(kSceneFirstTsNs + 300 * kSceneRowNs);
    const zsr_stats s = getStats(off.r);
    EXPECT_EQ(s.fft_frames_ingested, 300u);
    EXPECT_EQ(s.fft_frames_dropped, 0u);

    // Scene A content: the +300 kHz carrier occupies 2 bins at -45 dB, noise is within -103..-97 dB.
    const zse_fft_slot_header* slot = zse_fft_slot(ring.header(), 10);
    const float* data = zse_fft_slot_data(slot);
    const uint32_t k = sceneBin(300e3, 4096);
    EXPECT_EQ(data[k], -45.0f);
    EXPECT_EQ(data[k + 1], -45.0f);
    EXPECT_EQ(data[sceneBin(-200e3, 4096) + 10], -55.0f);  // drifting carrier, row 10
    EXPECT_GE(data[100], -103.0f);
    EXPECT_LE(data[100], -97.0f);
    EXPECT_EQ(slot->timestamp_ns, kSceneFirstTsNs + 10 * kSceneRowNs);
    EXPECT_EQ(slot->sample_rate, kSceneSpanHz);
}

TEST(Golden, MissingReferenceFails) {
    // expectMatchesGolden must fail (not pass silently) when the reference doesn't exist.
    char buf[8] = {};
    size_t len = 0;
    if (getenv_s(&len, buf, sizeof buf, "ZSR_UPDATE_GOLDENS") == 0 && len > 0 && std::string(buf) == "1")
        GTEST_SKIP() << "update mode writes references";
    Image img;
    img.w = 2;
    img.h = 2;
    img.bgra.assign(16, 0);
    EXPECT_NONFATAL_FAILURE(expectMatchesGolden(img, "zsr_no_such_golden_for_test"),
                            "missing reference: run scripts/update-render-goldens.ps1");
}

// ---- Fix round 1: abandoned stop, real device-loss branches, recover retry -------------------------------------

TEST(Abi, NoCallbackAfterAbandonedStop) {
    HiddenWindow win(320, 200);
    ASSERT_NE(win.hwnd(), nullptr);
    // Deliberately leaked: if a callback wrongly ran after zsr_destroy it must not touch freed memory.
    auto* log = new BlockingLog;
    zsr_create_desc d = makeDesc(ZSR_TARGET_HWND, win.hwnd(), 320, 200);
    d.callback = blockingCallback;
    d.user = log;
    zsr_renderer* r = nullptr;
    CREATE_HWND_OR_SKIP(r, d);
    auto* impl = zsr::internalRenderer(r);
    impl->debugSetStopTimeoutMs(200);
    zsr_request q{};
    q.struct_size = sizeof q;
    q.kind = ZSR_REQ_VIEW;
    q.b = 1e6;
    impl->debugPostRequest(q, 2);  // two requests in one delivery batch
    ASSERT_EQ(WaitForSingleObject(log->entered, 5000), WAIT_OBJECT_0) << "first callback never ran";
    const auto t0 = std::chrono::steady_clock::now();
    zsr_destroy(r);  // the stop times out (the callback is blocked): the renderer is abandoned
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 3s);
    EXPECT_NE(std::string(zsr_last_error()), "");
    EXPECT_EQ(log->calls.load(), 1);
    SetEvent(log->release);
    std::this_thread::sleep_for(500ms);
    EXPECT_EQ(log->calls.load(), 1) << "a callback ran after zsr_destroy returned";
}

TEST(Device, InjectedReadbackLossRecovers) {
    CallbackLog log;
    zsr_renderer* r = offscreenWithCallback(log);
    ASSERT_NE(r, nullptr) << zsr_last_error();
    ASSERT_EQ(zsr_render_frame(r, 0), ZSR_OK);
    zsr::internalRenderer(r)->debugFailNext(zsr::gpu::Renderer::FailPoint::Readback, DXGI_ERROR_DEVICE_REMOVED);
    EXPECT_EQ(zsr_render_frame(r, 1), ZSR_ERR_DEVICE_LOST);
    EXPECT_EQ(zsr_render_frame(r, 2), ZSR_ERR_DEVICE_LOST);
    EXPECT_EQ(log.deviceLost.load(), 1);
    ASSERT_EQ(zsr_recover(r), ZSR_OK) << zsr_last_error();
    Image img = renderAndRead(r, 3);
    EXPECT_EQ(img.w, 64);
    EXPECT_EQ(countNonNight(img), 0);
    EXPECT_EQ(log.deviceLost.load(), 1);
    zsr_destroy(r);
}

TEST(Device, InjectedResizeLossRecovers) {
    CallbackLog log;
    zsr_renderer* r = offscreenWithCallback(log);
    ASSERT_NE(r, nullptr) << zsr_last_error();
    ASSERT_EQ(zsr_render_frame(r, 0), ZSR_OK);
    ASSERT_EQ(zsr_resize(r, 32, 16, 1.0f), ZSR_OK);
    zsr::internalRenderer(r)->debugFailNext(zsr::gpu::Renderer::FailPoint::Resize, DXGI_ERROR_DEVICE_RESET);
    EXPECT_EQ(zsr_render_frame(r, 1), ZSR_ERR_DEVICE_LOST);
    EXPECT_EQ(zsr_render_frame(r, 2), ZSR_ERR_DEVICE_LOST);
    EXPECT_EQ(log.deviceLost.load(), 1);
    ASSERT_EQ(zsr_recover(r), ZSR_OK) << zsr_last_error();
    Image img = renderAndRead(r, 3);
    EXPECT_EQ(img.w, 32);
    EXPECT_EQ(img.h, 16);
    EXPECT_EQ(countNonNight(img), 0);
    EXPECT_EQ(log.deviceLost.load(), 1);
    zsr_destroy(r);
}

TEST(Device, InjectedPresentLossRecovers) {
    HiddenWindow win(320, 200);
    ASSERT_NE(win.hwnd(), nullptr);
    CallbackLog log;
    zsr_create_desc d = makeDesc(ZSR_TARGET_HWND, win.hwnd(), 320, 200);
    d.callback = countingCallback;
    d.user = &log;
    zsr_renderer* r = nullptr;
    CREATE_HWND_OR_SKIP(r, d);
    ASSERT_TRUE(waitFor([&] { return getStats(r).frames_rendered >= 1; }, 5s));
    zsr::internalRenderer(r)->debugFailNext(zsr::gpu::Renderer::FailPoint::Present, DXGI_ERROR_DEVICE_REMOVED);
    ASSERT_EQ(zsr_set_view(r, 0, 1e6, 0), ZSR_OK);  // dirty -> the next iteration presents
    ASSERT_TRUE(waitFor([&] { return log.deviceLost.load() == 1; }, 5s));
    const uint64_t frozen = getStats(r).frames_rendered;
    for (int i = 0; i < 5; ++i) {
        zsr_set_view(r, 0, 1e6 + i, 0);
        std::this_thread::sleep_for(20ms);
    }
    EXPECT_EQ(log.deviceLost.load(), 1);
    EXPECT_EQ(getStats(r).frames_rendered, frozen);
    ASSERT_EQ(zsr_recover(r), ZSR_OK) << zsr_last_error();
    EXPECT_TRUE(waitFor([&] { return getStats(r).frames_rendered > frozen; }, 5s));
    EXPECT_EQ(log.deviceLost.load(), 1);
    zsr_destroy(r);
}

TEST(Device, RecoverRetriesAfterThreadStartFailure) {
    HiddenWindow win(320, 200);
    ASSERT_NE(win.hwnd(), nullptr);
    CallbackLog log;
    zsr_create_desc d = makeDesc(ZSR_TARGET_HWND, win.hwnd(), 320, 200);
    d.callback = countingCallback;
    d.user = &log;
    zsr_renderer* r = nullptr;
    CREATE_HWND_OR_SKIP(r, d);
    auto* impl = zsr::internalRenderer(r);
    ASSERT_TRUE(waitFor([&] { return getStats(r).frames_rendered >= 1; }, 5s));
    impl->debugSimulateDeviceLoss();
    ASSERT_TRUE(waitFor([&] { return log.deviceLost.load() == 1; }, 5s));
    impl->debugFailNextThreadStart();
    EXPECT_EQ(zsr_recover(r), ZSR_ERR_INTERNAL);
    EXPECT_NE(std::string(zsr_last_error()), "");
    const uint64_t frozen = getStats(r).frames_rendered;
    // Still lost, so a second zsr_recover really recovers.
    ASSERT_EQ(zsr_recover(r), ZSR_OK) << zsr_last_error();
    EXPECT_TRUE(waitFor([&] { return getStats(r).frames_rendered > frozen; }, 5s));
    EXPECT_EQ(log.deviceLost.load(), 1);
    zsr_destroy(r);
}
