// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpu/renderer.h"

#include <avrt.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <new>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>

#include <dwmapi.h>
#include <dxgi.h>
#include <intrin.h>

#include "core/clock.h"
#include "core/format.h"
#include "core/json_guard.h"
#include "core/palette.h"
#include "gpu/constants.h"
#include "gpu/snapshot.h"

namespace zsr::gpu {

namespace {

// The renderer whose callback is running on this thread (re-entry checks, P12).
thread_local const Renderer* tlsCallbackOwner = nullptr;

std::string hrText(const char* what, HRESULT hr) {
    char buf[160];
    std::snprintf(buf, sizeof buf, "%s failed (HRESULT 0x%08lX)", what, static_cast<unsigned long>(hr));
    return buf;
}

constexpr const char* kOffscreenBusy =
    ": another zsr_render_frame, zsr_read_pixels, zsr_snapshot_png or zsr_recover is running on this renderer";

}  // namespace

// ---- Creation and teardown --------------------------------------------------------------------------------------

zsr_status Renderer::create(const zsr_create_desc& desc, std::unique_ptr<Renderer>& out, std::string& err) {
    std::unique_ptr<Renderer> r(new Renderer());
    r->kind_ = desc.target_kind;
    r->creatorThread_ = GetCurrentThreadId();
    r->adapter_ = desc.adapter;
    r->debugLayer_ = (desc.flags & ZSR_CREATE_DEBUG_LAYER) != 0;
    r->cb_ = desc.callback;
    r->user_ = desc.user;
    r->pending_.w = desc.width_px;
    r->pending_.h = desc.height_px;
    r->pending_.scale = desc.dpi_scale;
    r->readout_.struct_size = sizeof r->readout_;
    // Double-click (P14): the system time and rectangle (SM_CXDOUBLECLK, scaled by the dpi scale per frame).
    r->doubleClickSec_ = static_cast<double>(GetDoubleClickTime()) / 1000.0;
    if (const int px = GetSystemMetrics(SM_CXDOUBLECLK); px > 0) r->doubleClickPx_ = px;
    r->readout_.db = std::numeric_limits<float>::quiet_NaN();
    // Time labels: QPC ns (the ring timestamps) mapped to the system time once, at creation.
    {
        FILETIME ft{};
        GetSystemTimePreciseAsFileTime(&ft);
        r->timeBaseQpcNs_ = qpcNowNs();
        r->timeBaseFt_ = (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    }
    for (const Palette& p : builtinPalettes()) {
        r->paletteNames_.push_back(p.name);
        r->paletteLuts_.push_back(buildLut(p));
    }

    if (r->kind_ == ZSR_TARGET_HWND) {
        r->hwnd_ = static_cast<HWND>(desc.target);
        if (!r->hwnd_ || !IsWindow(r->hwnd_)) {
            err = "zsr_create: HWND target: target is NULL or not a window";
            return ZSR_ERR_INVALID_ARG;
        }
    } else if (r->kind_ == ZSR_TARGET_SWAPCHAIN_PANEL) {
        auto* unk = static_cast<IUnknown*>(desc.target);
        Microsoft::WRL::ComPtr<ISwapChainPanelNative> native;
        if (!unk || FAILED(unk->QueryInterface(__uuidof(ISwapChainPanelNative),
                                               reinterpret_cast<void**>(native.GetAddressOf())))) {
            err = "zsr_create: panel target does not implement ISwapChainPanelNative "
                  "(WinUI 3 IID 63aad0b8-7c24-40ff-85a8-640d944cc325)";
            return ZSR_ERR_INVALID_ARG;
        }
        r->panel_ = native;
    }

    r->wakeEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    r->stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    r->snapEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!r->wakeEvent_ || !r->stopEvent_ || !r->snapEvent_) {
        err = "zsr_create: CreateEvent failed";
        return ZSR_ERR_INTERNAL;
    }
    if (FAILED(r->createGpu(err))) return ZSR_ERR_DEVICE;
    if (!r->offscreen()) r->startThread();
    out = std::move(r);
    return ZSR_OK;
}

Renderer::~Renderer() {
    shutdown();
    // zsr_destroy runs on the creating thread only (the panel's UI thread, final review item 3): releaseGpu destroys the
    // panel target there, whose destructor calls SetSwapChain(nullptr), and then the panel reference is released there.
    releaseGpu();
    panel_.Reset();
    if (wakeEvent_) CloseHandle(wakeEvent_);
    if (stopEvent_) CloseHandle(stopEvent_);
    if (snapEvent_) CloseHandle(snapEvent_);
}

HRESULT Renderer::createGpu(std::string& err) {
    State s;
    uint64_t seq = 0;
    std::array<uint32_t, 256> lutData{};
    {
        std::lock_guard<std::mutex> g(stateMutex_);
        s = pending_;
        seq = resizeSeq_;
        lutData = paletteLuts_[static_cast<size_t>(s.display.palette)];
    }
    HRESULT hr = createDevice(adapter_, debugLayer_, gpu_);
    if (FAILED(hr)) {
        err = hr == DXGI_ERROR_SDK_COMPONENT_MISSING && debugLayer_
                  ? "D3D11 debug layer unavailable (d3d11_3SDKLayers.dll is not installed)"
                  : hrText("D3D11 device creation", hr);
        releaseGpu();
        return hr;
    }
    warp_ = gpu_.warp;
    // A 0 x 0 window (minimised) still gets a 1 x 1 target; rendering stays paused until a real size arrives.
    const int w = clampTargetDim(s.w), h = clampTargetDim(s.h);
    switch (kind_) {
        case ZSR_TARGET_HWND:
            target_ = makeHwndTarget(gpu_, hwnd_, w, h, hr);
            if (target_) hr = target_->resize(w, h, s.scale);
            break;
        case ZSR_TARGET_SWAPCHAIN_PANEL:
            target_ = makePanelTarget(gpu_, panel_.Get(), w, h, s.scale, hr);
            break;
        default:
            target_ = makeOffscreenTarget(gpu_, w, h, hr);
            if (target_) hr = target_->resize(w, h, s.scale);
            break;
    }
    if (SUCCEEDED(hr) && !target_) hr = E_FAIL;
    if (FAILED(hr)) {
        err = hrText(kind_ == ZSR_TARGET_HWND ? "CreateSwapChainForHwnd"
                     : kind_ == ZSR_TARGET_SWAPCHAIN_PANEL ? "CreateSwapChainForComposition/SetSwapChain"
                                                           : "offscreen target creation",
                     hr);
        releaseGpu();
        return hr;
    }
    hr = createViews();
    if (FAILED(hr)) {
        err = hrText("CreateRenderTargetView", hr);
        releaseGpu();
        return hr;
    }
    hr = waterfallPass_.init(gpu_.dev.Get());
    if (SUCCEEDED(hr)) hr = spectrum_.init(gpu_.dev.Get());
    if (SUCCEEDED(hr)) hr = post_.init(gpu_.dev.Get());  // targets are sized by the first draw (ensure)
    if (SUCCEEDED(hr)) hr = createLutTexture(gpu_.dev.Get(), lutData, lut_);
    if (FAILED(hr)) {
        err = hrText("waterfall/spectrum/post pass creation", hr);
        releaseGpu();
        return hr;
    }
    // Text (Task 11) is not essential: without it the frame still renders, so a failure is logged, not fatal.
    if (const HRESULT th = text_.init(gpu_); FAILED(th) || FAILED(text_.bindTarget(target_->backbuffer())))
        OutputDebugStringA("zeesdr_render: text layer unavailable; drawing without text\n");
    // GPU timing is not essential either: without queries the timings stay at -1.
    if (FAILED(timer_.init(gpu_.dev.Get()))) OutputDebugStringA("zeesdr_render: GPU timestamp queries unavailable\n");
    {
        // The timings belong to the previous device (zsr_recover): restart the window, so gpu_ms_* never mixes devices.
        std::lock_guard<std::mutex> g(statsMutex_);
        gpuCount_ = gpuNext_ = 0;
        gpuLast_ = -1.0f;
        passCount_ = 0;
        lastPresentQpcNs_ = 0;  // no frame interval across the recovery
        // The frame intervals and the DXGI present statistics belong to the old swap chain too (final review item 10).
        intervalCount_ = intervalNext_ = 0;
        intervals_.fill(0.0f);
        presentSampleCount_ = presentSampleNext_ = 0;
        presentStatsFailed_ = false;
        lastPresentSampleNs_ = 0;
    }
    adapterName_.clear();
    {
        ComPtr<IDXGIDevice> dxgiDev;
        ComPtr<IDXGIAdapter> adapter;
        DXGI_ADAPTER_DESC ad{};
        if (SUCCEEDED(gpu_.dev.As(&dxgiDev)) && SUCCEEDED(dxgiDev->GetAdapter(&adapter)) && SUCCEEDED(adapter->GetDesc(&ad))) {
            char u8[256] = {};
            if (WideCharToMultiByte(CP_UTF8, 0, ad.Description, -1, u8, sizeof u8 - 1, nullptr, nullptr) > 0)
                adapterName_ = u8;
        }
    }
    appliedResizeSeq_ = seq;
    appliedLutRev_ = s.lutRev;
    return S_OK;
}

HRESULT Renderer::createViews() {
    rtv_.Reset();
    ID3D11Texture2D* bb = target_ ? target_->backbuffer() : nullptr;
    if (!bb) return E_UNEXPECTED;
    return gpu_.dev->CreateRenderTargetView(bb, nullptr, &rtv_);
}

void Renderer::releaseGpu() {
    timer_.release();  // its queries belong to the device
    text_.release();  // its D2D bitmap references the backbuffer
    wfHave_ = spHave_ = false;  // the readback staging resources go with the device
    rtv_.Reset();
    history_.release();
    historyWidth_ = 0;
    historyRows_ = 0;
    waterfallPass_ = WaterfallPass{};
    spectrum_ = SpectrumPass{};  // the settings live in cur_/pending_; createGpu re-inits the pass on the new device
    post_ = PostPass{};          // host data lives in cur_/pending_ (CPU); createGpu re-inits on the new device
    spectrumHaveTs_ = false;
    lut_.Reset();
    if (gpu_.ctx) {
        gpu_.ctx->ClearState();
        gpu_.ctx->Flush();
    }
    target_.reset();  // a panel target detaches from the panel here (creating thread)
    gpu_ = DeviceBundle{};
}

void Renderer::startThread() {
    if (failThreadStart_.exchange(false))
        throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again), "test seam");
    ResetEvent(stopEvent_);
    {
        std::lock_guard<std::mutex> g(stateMutex_);
        snapAccepting_ = true;
    }
    thread_ = std::thread([this] { threadMain(); });
}

bool Renderer::shutdown() {
    // Snapshot callers still waiting for the render thread are released now, with an error: the thread may be stuck
    // in a host callback and never get to them, and the renderer is going away.
    failQueuedSnapshots(ZSR_ERR_STATE, "zsr_snapshot_png: the renderer is being destroyed", true);
    if (thread_.joinable()) {
        SetEvent(stopEvent_);
        // Bounded: a callback that blocks forever turns into a leak instead of a hang.
        if (WaitForSingleObject(thread_.native_handle(), stopTimeoutMs_.load()) != WAIT_OBJECT_0) {
            // Abandoned: from now on no callback starts (deliverRequests checks this before every call), so after
            // zsr_destroy returns the host never hears from this renderer again, even when the stuck callback returns.
            abandoned_ = true;
            OutputDebugStringA("zeesdr_render: render thread did not stop in time; abandoning (leaking) the renderer\n");
            thread_.detach();
            return false;
        }
        thread_.join();
    }
    {
        std::lock_guard<std::mutex> g(cbMutex_);  // waits for an offscreen callback in flight on another thread
        cb_ = nullptr;
    }
    if (offscreen()) {
        // The zsr_render_frame (or zsr_read_pixels / zsr_snapshot_png) caller may still be releasing offscreenMutex_ after
        // its callback returned: wait for it, so the renderer is never freed under that unlock. zsr_destroy is refused
        // inside the callback (inCallback), so this thread never holds the lock here.
        std::lock_guard<std::recursive_mutex> g(offscreenMutex_);
    }
    return true;
}

bool Renderer::inCallback() const { return tlsCallbackOwner == this; }

// ---- Render thread ------------------------------------------------------------------------------------------

void Renderer::threadMain() {
    DWORD taskIndex = 0;
    HANDLE av = AvSetMmThreadCharacteristicsW(L"Games", &taskIndex);
    HANDLE waitable = target_ ? target_->waitable() : nullptr;
    // The frame-latency waitable starts signalled once; take that before the first frame (P11).
    if (waitable) {
        HANDLE hs[2] = {stopEvent_, waitable};
        WaitForMultipleObjects(2, hs, FALSE, kWaitableTimeoutMs);
    }
    bool presented = false;
    for (;;) {
        // Every wait also watches snapEvent_ (last), so a snapshot request is served in any state without starting a
        // frame: after a present (waitable), idle (wake event) and while lost.
        HANDLE hs[3] = {stopEvent_, nullptr, nullptr};
        DWORD n, timeoutMs;
        if (deviceLost_) {
            // Stopped until zsr_recover (which stops this thread) or zsr_destroy: no spinning on a dead device.
            hs[1] = snapEvent_;
            n = 2;
            timeoutMs = kWaitableTimeoutMs;
        } else if (presented && waitable) {
            hs[1] = waitable;
            hs[2] = snapEvent_;
            n = 3;
            timeoutMs = kWaitableTimeoutMs;
        } else {
            hs[1] = wakeEvent_;
            hs[2] = snapEvent_;
            n = 3;
            timeoutMs = kIdleWakeTimeoutMs;
        }
        const DWORD r = WaitForMultipleObjects(n, hs, FALSE, timeoutMs);
        if (r == WAIT_OBJECT_0) break;
        if (snapQueued_.load()) {
            serviceSnapshots();
            deliverRequests();  // a device loss found by the snapshot (markLost) queued ZSR_REQ_DEVICE_LOST
        }
        if (r == WAIT_OBJECT_0 + n - 1) continue;  // a snapshot request only: no frame this time
        if (deviceLost_) {
            deliverRequests();  // anything still queued by the loss (normally already delivered)
            presented = false;
            continue;
        }
        presented = step(false, qpcNowNs()) == Step::Presented;
        deliverRequests();
    }
    // The thread is going away (zsr_destroy or zsr_recover): nobody is left to serve a request that is still queued.
    failQueuedSnapshots(ZSR_ERR_STATE, "zsr_snapshot_png: the render thread stopped", true);
    if (av) AvRevertMmThreadCharacteristics(av);
}

void Renderer::markDirty() {
    pendingDirty_ = true;
    SetEvent(wakeEvent_);
}

// Ends the iteration statistics work on every exit path: an open timer frame (nothing was drawn) is aborted, then the
// finished frames are collected (never blocking).
struct Renderer::StepStats {
    Renderer& r;
    explicit StepStats(Renderer& rr) : r(rr) {}
    ~StepStats() {
        if (r.gpu_.ctx && r.timer_.frameOpen()) r.timer_.abortFrame(r.gpu_.ctx.Get());
        r.finishStats();
    }
};

Renderer::Step Renderer::step(bool force, int64_t nowNs) {
    StepStats statsGuard(*this);
    bool dirty = false, simLoss = false, ringChanged = false;
    const zse_fft_ring* ring = nullptr;
    uint64_t rseq = 0;
    bool newLut = false;
    std::array<uint32_t, 256> lutData{};
    {
        std::lock_guard<std::mutex> g(stateMutex_);
        cur_ = pending_;
        if (cur_.lutRev != appliedLutRev_) {
            newLut = true;
            lutData = paletteLuts_[static_cast<size_t>(cur_.display.palette)];
        }
        dirty = std::exchange(pendingDirty_, false);
        simLoss = std::exchange(simulateLoss_, false);
        ringChanged = std::exchange(ringChanged_, false);
        ring = pendingRing_;
        rseq = resizeSeq_;
        for (const zsr_request& q : postedRequests_) outbox_.push_back(q);
        postedRequests_.clear();
        inputEvents_.swap(inputQueue_);
    }
    if (runInteraction(nowNs)) dirty = true;
    if (simLoss) {
        markLost();
        return Step::Lost;
    }
    if (ringChanged) {
        std::string e;
        if (!reader_.attach(ring, e)) reader_.attach(nullptr, e);  // validated by attachRing; belt and braces
        generationSeen_ = false;
        resetAutoLevels();
        dirty = true;
    }
    if (cur_.display.auto_levels != 0 && !appliedAutoLevels_) resetAutoLevels();  // stale levels from before
    appliedAutoLevels_ = cur_.display.auto_levels != 0;
    if (newLut) {
        // The next frame recolours the whole history: the raw dB rows are coloured at draw time.
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> lut;
        if (SUCCEEDED(createLutTexture(gpu_.dev.Get(), lutData, lut))) {
            lut_ = std::move(lut);
            appliedLutRev_ = cur_.lutRev;
            dirty = true;
        } else {
            dirty = true;  // retried next iteration
            OutputDebugStringA("zeesdr_render: palette LUT upload failed\n");
        }
    }
    const bool bandStrip = (cur_.display.features & ZSR_FEAT_BAND_STRIP) != 0;
    // P6: one history row per physical pixel row of the waterfall, at least 2048.
    layout_ = computeLayout(clampTargetDim(cur_.w), clampTargetDim(cur_.h), cur_.scale, interaction_.split(), bandStrip);
    historyRowsWanted_ = historyRowsFor(layout_.waterfall.h);
    const bool persistence = (cur_.display.features & ZSR_FEAT_PERSISTENCE) != 0;
    if (persistence && !persistenceOn_) spectrum_.resetPersistence();
    persistenceOn_ = persistence;
    if (history_.bins() != 0 && history_.rows() != historyRowsWanted_) {
        if (SUCCEEDED(history_.ensure(gpu_.dev.Get(), history_.bins(), historyRowsWanted_))) dirty = true;
    }
    // The engine reallocated the ring (FFT_RING_CHANGED): the rows written so far belong to the old FFT size
    // (Review Focus 1). Cleared once per change; the host re-attaches to the new ring.
    if (!generationSeen_ && reader_.generationChanged()) {
        generationSeen_ = true;
        history_.clear();
        resetAutoLevels();
        resetSpectrum();
        dirty = true;
    }
    if (cur_.display.reduction != appliedReduction_) {
        appliedReduction_ = cur_.display.reduction;
        history_.rebuildPyramid(gpu_.ctx.Get(), appliedReduction_);
        dirty = true;
    }
    // The timer frame opens with the first ingested FFT frame (its GPU work is timed as "ingest"), otherwise right before
    // draw(): an idle or hidden iteration never opens one and so never flushes.
    const size_t n = reader_.poll(
        [this](const FrameView& f) {
            if (gpu_.ctx && !timer_.frameOpen()) timer_.beginFrame(gpu_.ctx.Get());
            ingestFrame(f);
        },
        kMaxFramesPerPoll);
    if (gpu_.ctx && timer_.frameOpen()) timer_.mark(gpu_.ctx.Get(), "ingest");
    historyWidth_ = history_.width();
    historyRows_ = history_.rows();
    if (n) {
        ingested_ += n;
        dirty = true;
    }
    dropped_ = reader_.dropped();

    // Hidden or 0 x 0: rendering pauses (P11). Keep the dirty flag for when it resumes.
    if (!cur_.visible || cur_.w <= 0 || cur_.h <= 0) {
        if (dirty) {
            std::lock_guard<std::mutex> g(stateMutex_);
            pendingDirty_ = true;
        }
        return Step::Idle;
    }
    if (rseq != appliedResizeSeq_) {
        const int w = clampTargetDim(cur_.w), h = clampTargetDim(cur_.h);
        if (w != target_->width() || h != target_->height() || cur_.scale != target_->scale()) {
            // The resize ClearState/Flush is not a timed pass: drop the open timer frame (this one goes unmeasured).
            if (timer_.frameOpen()) timer_.abortFrame(gpu_.ctx.Get());
            // ResizeBuffers needs every reference to the buffers released (spike R4).
            text_.unbindTarget();  // the D2D bitmap holds the backbuffer too
            rtv_.Reset();
            gpu_.ctx->ClearState();
            gpu_.ctx->Flush();
            HRESULT hr = target_->resize(w, h, cur_.scale);
            if (const HRESULT f = failResize_.exchange(S_OK); f != S_OK) hr = f;
            if (SUCCEEDED(hr)) hr = createViews();
            if (SUCCEEDED(hr) && text_.context() && FAILED(text_.bindTarget(target_->backbuffer())))
                OutputDebugStringA("zeesdr_render: text target rebind failed; drawing without text\n");
            if (FAILED(hr)) {
                if (isDeviceLoss(hr)) {
                    markLost();
                    return Step::Lost;
                }
                // Retried every iteration: log only the first failure of a run.
                if (!resizeErrorLogged_) {
                    resizeErrorLogged_ = true;
                    OutputDebugStringA((hrText("zeesdr_render: resize", hr) + "\n").c_str());
                }
                return Step::Idle;  // retried next iteration (appliedResizeSeq_ unchanged)
            }
        }
        resizeErrorLogged_ = false;
        appliedResizeSeq_ = rseq;
        dirty = true;
    }
    if (!rtv_) return Step::Idle;
    if (!dirty && !force) return Step::Idle;

    if (!timer_.frameOpen()) {  // nothing was ingested: the frame starts here, with an empty ingest pass
        timer_.beginFrame(gpu_.ctx.Get());
        timer_.mark(gpu_.ctx.Get(), "ingest");
    }
    draw(nowNs);
    if (textLost_) {  // EndDraw: D2DERR_RECREATE_TARGET or a removed device (P13)
        markLost();
        return Step::Lost;
    }
    // Sub-row scrolling (P8) animates until p reaches 1. A newest row stamped in the future (another clock) doesn't.
    const int64_t newest = history_.rowTimestampNs(0);
    const bool scrolling = newest != kNoRowTimestamp && nowNs >= newest && scrollPhase(history_, nowNs) < 1.0f;
    const int k = intervalFor(cur_.display.max_fps, refreshHz());  // R14, the same rule as presentInterval()
    lastPresentInterval_ = k;
    HRESULT hr;
    if (offscreen()) {
        auto* off = static_cast<OffscreenTarget*>(target_.get());
        hr = off->readback(gpu_.ctx.Get(), lastFrame_);
        if (const HRESULT f = failReadback_.exchange(S_OK); f != S_OK) hr = f;
        if (SUCCEEDED(hr)) {
            lastW_ = off->width();
            lastH_ = off->height();
            haveFrame_ = true;
        }
    } else {
        hr = target_->present(static_cast<UINT>(k));  // R14
        if (const HRESULT f = failPresent_.exchange(S_OK); f != S_OK) hr = f;
    }
    if (isDeviceLoss(hr)) {
        markLost();
        return Step::Lost;
    }
    if (FAILED(hr)) {
        OutputDebugStringA((hrText("zeesdr_render: present", hr) + "\n").c_str());
        std::lock_guard<std::mutex> g(stateMutex_);
        pendingDirty_ = true;
        return Step::Idle;
    }
    ++framesRendered_;
    recordPresent(qpcNowNs());
    {
        std::lock_guard<std::mutex> g(stateMutex_);
        presentedResizeSeq_ = appliedResizeSeq_;
        // Readout: the texel readback lands next frame. Interaction: animations, inertia and VFO springs.
        if (scrolling || readoutNeedsFrame_ || interaction_.animating()) pendingDirty_ = true;
    }
    presentedCv_.notify_all();
    // An occluded present doesn't signal a frame; don't wait on the waitable after it.
    return hr == DXGI_STATUS_OCCLUDED ? Step::Occluded : Step::Presented;
}

void Renderer::draw(int64_t nowNs) {
    ID3D11DeviceContext* ctx = gpu_.ctx.Get();
    // Task 10: the passes draw into the float scene target and the composite writes the backbuffer. Should the post
    // targets fail to allocate (e.g. out of memory at 16384 px), the passes draw straight into the backbuffer and
    // the overlays are skipped; PostPass remembers the failed size and retries only after the size (or the device)
    // changes (M1). RenderOptions::forcePostFallback forces this path for tests.
    const bool post = !cur_.opts.forcePostFallback &&
                      SUCCEEDED(post_.ensure(gpu_.dev.Get(), target_->width(), target_->height()));
    ID3D11RenderTargetView* rtv = post ? post_.sceneRtv() : rtv_.Get();
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    D3D11_VIEWPORT vp{};
    vp.Width = static_cast<float>(target_->width());
    vp.Height = static_cast<float>(target_->height());
    vp.MaxDepth = 1.0f;
    ctx->RSSetViewports(1, &vp);
    // The scene clears to Night with alpha 0: its alpha carries the waterfall's palette level for the bloom bright
    // pass (I1); the backbuffer (fallback) clears opaque.
    static constexpr float kNightLevel0[4] = {kNightRgba[0], kNightRgba[1], kNightRgba[2], 0.0f};
    ctx->ClearRenderTargetView(rtv, post ? kNightLevel0 : kNightRgba);
    // Fallback: the waterfall writes its palette level to alpha (the bloom key); keep the opaque clear's alpha in the
    // backbuffer so zsr_read_pixels and PNG snapshots stay opaque.
    if (!post) ctx->OMSetBlendState(post_.rgbOnlyBlend(), nullptr, 0xFFFFFFFFu);
    // step() computed layout_ from the latched size, which the target has by now (a failed resize returns before
    // draw): ingest and draw size the spectrum pass from this one layout (M3).
    const Layout& lay = layout_;
    const double center = displayCenterHz();
    if (history_.width() != 0 && center != history_.center()) history_.setCenter(center);
    float minDb = 0, maxDb = 0;
    activeLevels(minDb, maxDb);
    const View view = displayView();
    waterfallPass_.draw(ctx, history_, view, center, lay.waterfall, minDb, maxDb, cur_.display.contrast, lut_.Get(),
                        nowNs);
    timer_.mark(ctx, "waterfall");
    drawSpectrum(lay.spectrum, view, center, minDb, maxDb);
    timer_.mark(ctx, "spectrum");
    // The overlay geometry (CPU); the fallback doesn't draw the overlays but its text uses the same time ticks.
    buildCompositeInputs(view, center, nowNs);
    if (post) {
        bool frost = false;
        for (const VfoBand& v : compositeIn_.vfoBands) frost |= v.x1 > v.x0 && v.x1 > 0 && v.x0 < lay.freqAxis.w;
        post_.blurChain(ctx, (cur_.display.features & ZSR_FEAT_BLOOM) != 0, frost);
        post_.composite(ctx, rtv_.Get(), compositeIn_);
    } else {
        ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
    }
    if (!snapshotMode_) {
        lastNowNs_ = nowNs;
        updateReadout(view, center, nowNs);
    }
    // Task 11: text and cards go on the BACKBUFFER, after the composite (or the fallback's passes): never into the
    // scene, whose alpha keys the bloom.
    timer_.mark(ctx, "post");
    textLost_ = false;
    if (cur_.opts.drawText && text_.ready()) {
        drawTextLayer(view, center, minDb, maxDb);
    } else {
        std::lock_guard<std::mutex> g(stateMutex_);
        placed_ = PlacedRects{};
    }
    timer_.mark(ctx, "text");
    timer_.endFrame(ctx);
}

void Renderer::buildCompositeInputs(const View& view, double centerHz, int64_t nowNs) {
    CompositeInputs& in = compositeIn_;
    const Layout& lay = layout_;
    in.layout = lay;
    in.features = cur_.display.features;
    in.dpiScale = cur_.scale;
    in.drawHandles = cur_.opts.drawHandles;
    in.vfoBands.clear();
    in.bandSegments.clear();
    in.bookmarkX.clear();
    in.bookmarkRgba.clear();
    in.tickRowsY.clear();
    tickLabelTs_.clear();
    const float w = lay.freqAxis.w;  // the target width (the axis exists at every split)
    if (!(view.spanHz > 0) || !(w >= 1.0f)) return;
    // Target x of an offset from the display centre, kept within a few widths of the target so off-screen geometry
    // stays finite and representable in a float.
    auto xOf = [&](double offsetHz) {
        const double x = lay.freqAxis.x + hzToPx(offsetHz, view, w);
        return static_cast<float>(std::clamp(x, -4.0 * w, 5.0 * w));
    };
    if (cur_.vfos) {
        const std::vector<VfoInfo>& vs = *cur_.vfos;
        for (size_t i = 0; i < vs.size() && i < kMaxVfoBands; ++i) {
            const VfoInfo& v = vs[i];
            const Passband pb = passbandOf(v.geom);
            VfoBand b{};
            b.refX = xOf(v.geom.offsetHz);
            // R11: bandwidthHz == 0 draws only the reference line (x0 == x1).
            b.x0 = v.geom.bandwidthHz > 0 ? xOf(pb.lowHz) : b.refX;
            b.x1 = v.geom.bandwidthHz > 0 ? xOf(pb.highHz) : b.refX;
            b.accent = vfoAccent(i);
            b.selected = v.selected;
            b.locked = v.geom.bandwidthLocked;
            in.vfoBands.push_back(b);
        }
    }
    const double lowHz = centerHz + view.offsetHz - view.spanHz / 2, highHz = lowHz + view.spanHz;
    if ((in.features & ZSR_FEAT_BAND_STRIP) != 0 && cur_.bands && lay.bandStrip.h >= 1.0f) {
        for (const BandSegment& s : *cur_.bands) {
            if (s.endHz <= lowHz || s.startHz >= highHz) continue;
            in.bandSegments.push_back({xOf(s.startHz - centerHz), xOf(s.endHz - centerHz), bandTypeColor(s.type)});
        }
    }
    if ((in.features & ZSR_FEAT_BOOKMARKS) != 0 && cur_.bookmarks && lay.spectrum.h >= 1.0f) {
        const double margin = 2.0 * view.spanHz / w;  // keep lines whose pixels straddle the edges
        for (const Bookmark& b : *cur_.bookmarks) {
            if (b.hz < lowHz - margin || b.hz > highHz + margin) continue;
            in.bookmarkX.push_back(xOf(b.hz - centerHz));
            in.bookmarkRgba.push_back(b.rgba);
        }
    }
    // Time ticks: a row whose timestamp is the first at or past a multiple of the tick interval (P8 placement:
    // screen row y shows history age y + 1 - p).
    if ((in.features & ZSR_FEAT_TIME_TICKS) != 0 && history_.head() >= 0 && lay.waterfall.h >= 1.0f) {
        const double intervalSec = timeTickIntervalSec(history_.rowIntervalSec(), cur_.scale);
        const int64_t intervalNs = std::max<int64_t>(1, static_cast<int64_t>(std::llround(intervalSec * 1e9)));
        auto period = [intervalNs](int64_t ts) {
            const int64_t q = ts / intervalNs;
            return (ts % intervalNs != 0 && ts < 0) ? q - 1 : q;  // floor division
        };
        const float p = scrollPhase(history_, nowNs);
        const uint32_t ages = std::min<uint32_t>(history_.rows(), static_cast<uint32_t>(lay.waterfall.h) + 2);
        for (uint32_t k = 0; k + 1 < ages; ++k) {
            const int64_t newer = history_.rowTimestampNs(k), older = history_.rowTimestampNs(k + 1);
            if (newer == kNoRowTimestamp || older == kNoRowTimestamp) break;
            if (period(newer) == period(older)) continue;
            const double y = std::floor(static_cast<double>(k) - 1.0 + p);
            if (y >= 0 && y < lay.waterfall.h) {
                in.tickRowsY.push_back(static_cast<float>(lay.waterfall.y + y));
                // The interval boundary the row crossed; floor(ts / i) * i underflows only near INT64_MIN (item 9).
                const int64_t q = period(newer);
                tickLabelTs_.push_back(q < INT64_MIN / intervalNs ? INT64_MIN : q * intervalNs);
            }
        }
    }
}

void Renderer::drawSpectrum(const Rect& sp, const View& view, double centerHz, float minDb, float maxDb) {
    if (!(sp.w >= 1.0f) || !(sp.h >= 1.0f)) return;  // hidden at split 0 (R22)
    ID3D11DeviceContext* ctx = gpu_.ctx.Get();
    if (FAILED(spectrum_.ensure(gpu_.dev.Get(), 0, sp))) return;
    const double band = bandSpanHz();
    if (spectrum_.hasData() && band > 0 && view.spanHz > 0)
        spectrum_.columns(ctx, view, band, spectrum_.bins(), sp);
    // Grid lines (R26): frequency ticks at >= 90 DIP, dB ticks of the P22 range at >= 30 DIP, as target pixels.
    // Member vectors keep their capacity across frames (M6).
    gridX_.clear();
    gridY_.clear();
    if (band > 0 && view.spanHz > 0) {
        const double low = centerHz + view.offsetHz - view.spanHz / 2;
        frequencyTicks(low, low + view.spanHz, sp.w, 90.0 * cur_.scale, gridTicks_);
        for (const Tick& t : gridTicks_)
            gridX_.push_back(static_cast<float>(sp.x + (t.value - low) / view.spanHz * sp.w));
    }
    const DbRange r = spectrumRange(minDb, maxDb);
    dbTicks(r.lo, r.hi, sp.h, 30.0 * cur_.scale, gridTicks_);
    for (const Tick& t : gridTicks_)
        gridY_.push_back(static_cast<float>(sp.y + (r.hi - t.value) / (r.hi - r.lo) * sp.h));
    spectrum_.draw(ctx, sp, minDb, maxDb, cur_.display.features, cur_.display.reduction, cur_.display.theme,
                   lut_.Get(), cur_.scale, gridX_, gridY_);
}

void Renderer::ingestFrame(const FrameView& f) {
    // A frame whose bin count differs from the history's (the engine shrinks the FFT inside the same ring, or a
    // re-attached ring has another size) starts a new history (Review Focus 1).
    if (history_.bins() != 0 && f.bins != history_.bins()) {
        history_.clear();
        resetAutoLevels();
        resetSpectrum();
    }
    if (FAILED(history_.ensure(gpu_.dev.Get(), f.bins, historyRowsWanted_))) return;
    frameCenterHz_ = f.centerHz;
    frameSpanHz_ = f.spanHz;
    // Each row is placed from its own frame values (P7), relative to the display centre (P7a).
    const double center = displayCenterHz();
    if (center != history_.center()) history_.setCenter(center);
    history_.ingest(gpu_.ctx.Get(), f, appliedReduction_);
    if (cur_.display.auto_levels != 0) updateAutoLevels(f);
    // history_.latestFrame() holds this frame until the next ingest (R8).
    spectrumIngest(f);
}

void Renderer::spectrumIngest(const FrameView& f) {
    ID3D11DeviceContext* ctx = gpu_.ctx.Get();
    if (!history_.latestFrame() || history_.latestBins() != f.bins) return;
    if (FAILED(spectrum_.ensure(gpu_.dev.Get(), f.bins, layout_.spectrum))) return;
    double dt = 0.0;
    if (spectrumHaveTs_)
        dt = std::clamp(static_cast<double>(satSubNs(f.timestampNs, spectrumLastTsNs_)) * 1e-9, 0.0, 5.0);
    spectrumHaveTs_ = true;
    spectrumLastTsNs_ = f.timestampNs;
    spectrum_.accumulate(ctx, history_.latestFrame(), f.bins, cur_.display.spectrum_averaging,
                         cur_.display.peak_hold_decay_db_s, dt);
    if ((cur_.display.features & ZSR_FEAT_PERSISTENCE) != 0 && layout_.spectrum.h >= 1.0f) {
        float minDb = 0, maxDb = 0;
        activeLevels(minDb, maxDb);
        spectrum_.setTraceStyle(minDb, maxDb, cur_.display.reduction, cur_.scale);
        spectrum_.columns(ctx, displayView(), bandSpanHz(), f.bins, layout_.spectrum);
        spectrum_.updatePersistence(ctx);
    }
}

void Renderer::resetSpectrum() {
    spectrum_.resetAccumulation();
    spectrum_.resetPersistence();
    spectrumHaveTs_ = false;
}

void Renderer::activeLevels(float& minDb, float& maxDb) const {
    minDb = cur_.display.min_db;
    maxDb = cur_.display.max_db;
    if (cur_.display.auto_levels != 0 && autoLevels_.valid()) {
        const Levels l = autoLevels_.levels();
        minDb = l.minDb;
        maxDb = l.maxDb;
    }
}

double Renderer::displayCenterHz() const { return cur_.centerSet ? cur_.centerHz : frameCenterHz_; }

double Renderer::bandSpanHz() const { return cur_.sampleRateSet ? cur_.sampleRate : frameSpanHz_; }

View Renderer::displayView() const {
    const double band = bandSpanHz();
    if (!(band > 0)) return View{0, 0};
    // Task 12: the view Interaction animates (host views, wheel, drags, inertia), clamped to the current band.
    View v = interaction_.view();
    if (!(v.spanHz > 0)) v = View{0, band};
    return clampView(v, band, minSpanHz(band, history_.bins()));
}

void Renderer::markLost() {
    {
        // Under the lock, so a zsr_resize waiting on presentedCv_ can't miss the change between its predicate
        // check and its wait.
        std::lock_guard<std::mutex> g(stateMutex_);
        deviceLost_ = true;
        presentedCv_.notify_all();
    }
    failQueuedSnapshots(ZSR_ERR_DEVICE_LOST, "zsr_snapshot_png: the device was lost; call zsr_recover", false);
    if (!lossNotified_) {  // P13: exactly once per loss
        lossNotified_ = true;
        zsr_request q{};
        q.struct_size = sizeof q;
        q.kind = ZSR_REQ_DEVICE_LOST;
        outbox_.push_back(q);
    }
}

void Renderer::deliverRequests() {
    if (outbox_.empty()) return;
    std::vector<zsr_request> reqs;
    reqs.swap(outbox_);
    // No renderer state lock is held: the callback may call back into zsr_* (P12).
    std::lock_guard<std::mutex> g(cbMutex_);
    const Renderer* prev = tlsCallbackOwner;
    tlsCallbackOwner = this;
    for (const zsr_request& q : reqs) {
        // Re-checked before every call: a stop that timed out during an earlier callback of this batch abandons
        // the rest. (Only a callback already dispatched when the timeout hits can still complete.)
        if (!cb_ || abandoned_.load()) break;
        cb_(&q, user_);
    }
    tlsCallbackOwner = prev;
}

// ---- ABI methods ----------------------------------------------------------------------------------------------

zsr_status Renderer::resize(int32_t w, int32_t h, float scale, std::string& err) {
    if (inCallback()) {
        err = "zsr_resize: not allowed from the renderer callback";
        return ZSR_ERR_STATE;
    }
    if (w < 0 || h < 0) {
        err = "zsr_resize: negative size";
        return ZSR_ERR_INVALID_ARG;
    }
    if (!std::isfinite(scale) || scale <= 0.0f) {
        err = "zsr_resize: dpi_scale must be finite and > 0";
        return ZSR_ERR_INVALID_ARG;
    }
    std::unique_lock<std::mutex> lk(stateMutex_);
    pending_.w = w;
    pending_.h = h;
    pending_.scale = scale;
    const uint64_t seq = ++resizeSeq_;
    markDirty();
    if (offscreen() || w == 0 || h == 0 || !pending_.visible || deviceLost_) return ZSR_OK;
    // Up to 100 ms for the first present at the new size (spike R4); a timeout is not an error.
    presentedCv_.wait_for(lk, std::chrono::milliseconds(kResizeWaitMs),
                          [&] { return presentedResizeSeq_ >= seq || deviceLost_.load(); });
    return ZSR_OK;
}

zsr_status Renderer::setVisible(bool visible) {
    std::lock_guard<std::mutex> g(stateMutex_);
    pending_.visible = visible;
    markDirty();
    return ZSR_OK;
}

zsr_status Renderer::recover(std::string& err) {
    if (inCallback()) {
        err = "zsr_recover: not allowed from the renderer callback";
        return ZSR_ERR_STATE;
    }
    if (!onCreatorThread()) {
        err = "zsr_recover: must be called on the thread that created the renderer";
        return ZSR_ERR_STATE;
    }
    std::unique_lock<std::recursive_mutex> busy(offscreenMutex_, std::try_to_lock);
    if (!busy.owns_lock()) {
        err = std::string("zsr_recover") + kOffscreenBusy;
        return ZSR_ERR_STATE;
    }
    if (!deviceLost_) return ZSR_OK;
    if (thread_.joinable()) {
        SetEvent(stopEvent_);
        if (WaitForSingleObject(thread_.native_handle(), stopTimeoutMs_.load()) != WAIT_OBJECT_0) {
            err = "zsr_recover: the render thread did not stop";
            return ZSR_ERR_INTERNAL;
        }
        thread_.join();
    }
    releaseGpu();
    outbox_.clear();
    if (FAILED(createGpu(err))) return ZSR_ERR_DEVICE;  // still lost; the host may retry
    {
        std::lock_guard<std::mutex> g(stateMutex_);
        pendingDirty_ = true;
    }
    lossNotified_ = false;
    deviceLost_ = false;
    if (!offscreen()) {
        try {
            startThread();
        } catch (const std::exception& e) {
            // Stay lost (and don't notify again): the host can call zsr_recover once more.
            deviceLost_ = true;
            lossNotified_ = true;
            err = std::string("zsr_recover: could not start the render thread: ") + e.what();
            return ZSR_ERR_INTERNAL;
        }
    }
    return ZSR_OK;
}

zsr_status Renderer::renderFrame(int64_t nowNs, std::string& err) {
    if (inCallback()) {
        err = "zsr_render_frame: not allowed from the renderer callback";
        return ZSR_ERR_STATE;
    }
    if (!offscreen()) {
        err = "zsr_render_frame: offscreen renderers only";
        return ZSR_ERR_STATE;
    }
    std::unique_lock<std::recursive_mutex> busy(offscreenMutex_, std::try_to_lock);
    if (!busy.owns_lock()) {
        err = std::string("zsr_render_frame") + kOffscreenBusy;
        return ZSR_ERR_STATE;
    }
    if (!deviceLost_ && step(true, nowNs) != Step::Lost) {
        deliverRequests();
        return ZSR_OK;
    }
    deliverRequests();
    err = "zsr_render_frame: the device was lost; call zsr_recover";
    return ZSR_ERR_DEVICE_LOST;
}

zsr_status Renderer::readPixels(uint8_t* bgra, size_t cap, size_t* needed, int32_t* w, int32_t* h,
                                std::string& err) {
    if (!offscreen()) {
        err = "zsr_read_pixels: offscreen renderers only";
        return ZSR_ERR_STATE;
    }
    std::unique_lock<std::recursive_mutex> busy(offscreenMutex_, std::try_to_lock);
    if (!busy.owns_lock()) {
        err = std::string("zsr_read_pixels") + kOffscreenBusy;
        return ZSR_ERR_STATE;
    }
    if (!haveFrame_) {
        err = "zsr_read_pixels: no frame rendered yet";
        return ZSR_ERR_STATE;
    }
    const size_t need = lastFrame_.size();
    if (needed) *needed = need;
    if (w) *w = lastW_;
    if (h) *h = lastH_;
    if (!bgra || cap < need) {
        err = "zsr_read_pixels: buffer too small (see *needed)";
        return ZSR_ERR_BUFFER_TOO_SMALL;
    }
    std::memcpy(bgra, lastFrame_.data(), need);
    return ZSR_OK;
}

zsr_status Renderer::attachRing(const zse_fft_ring* ring, std::string& err) {
    if (ring) {
        RingReader probe;  // validates the header now, so the caller gets the error
        if (!probe.attach(ring, err)) return ZSR_ERR_INVALID_ARG;
    }
    std::lock_guard<std::mutex> g(stateMutex_);
    pendingRing_ = ring;
    ringChanged_ = true;
    markDirty();
    return ZSR_OK;
}

zsr_status Renderer::setCenterFrequency(double hz, bool locked, std::string& err) {
    if (!std::isfinite(hz)) {
        err = "zsr_set_center_frequency: hz must be finite";
        return ZSR_ERR_INVALID_ARG;
    }
    std::lock_guard<std::mutex> g(stateMutex_);
    pending_.centerHz = hz;
    pending_.centerSet = true;
    pending_.centerLocked = locked;
    markDirty();
    return ZSR_OK;
}

zsr_status Renderer::setSampleRate(double hz, std::string& err) {
    if (!std::isfinite(hz) || hz <= 0) {
        err = "zsr_set_sample_rate: effective_hz must be finite and > 0";
        return ZSR_ERR_INVALID_ARG;
    }
    std::lock_guard<std::mutex> g(stateMutex_);
    pending_.sampleRate = hz;
    pending_.sampleRateSet = true;
    markDirty();
    return ZSR_OK;
}

zsr_status Renderer::setView(double offsetHz, double spanHz, bool animate, std::string& err) {
    if (!std::isfinite(offsetHz) || !std::isfinite(spanHz) || spanHz <= 0) {
        err = "zsr_set_view: offset and span must be finite and span > 0";
        return ZSR_ERR_INVALID_ARG;
    }
    std::lock_guard<std::mutex> g(stateMutex_);
    pending_.view = View{offsetHz, spanHz};
    pending_.viewSet = true;
    pending_.viewAnimate = animate;
    ++pending_.viewSeq;
    markDirty();
    return ZSR_OK;
}

namespace {

// The p-quantile (nearest rank on the sorted copy) of v; -1 for no samples.
float quantile(std::vector<float>& v, double p) {
    if (v.empty()) return -1.0f;
    const size_t k = std::min(v.size() - 1, static_cast<size_t>(p * static_cast<double>(v.size() - 1) + 0.5));
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(k), v.end());
    return v[k];
}

}  // namespace

void Renderer::finishStats() {
    if (gpu_.ctx && !deviceLost_) {
        float total = 0;
        while (timer_.collect(gpu_.ctx.Get(), total, timerPasses_)) {
            std::lock_guard<std::mutex> g(statsMutex_);
            GpuFrame& f = gpuFrames_[gpuNext_];
            f = GpuFrame{};
            f.total = total;
            passCount_ = static_cast<int>(timerPasses_.size());
            for (size_t i = 0; i < timerPasses_.size() && i < GpuTimer::kMaxMarks; ++i) {
                f.pass[i] = timerPasses_[i].second;
                passNames_[i] = timerPasses_[i].first;
            }
            gpuNext_ = (gpuNext_ + 1) % kStatWindow;
            gpuCount_ = std::min(gpuCount_ + 1, kStatWindow);
            gpuLast_ = total;
        }
    }
    sampleThreadCpu(qpcNowNs());
}

void Renderer::sampleThreadCpu(int64_t nowQpcNs) {
    // Thread cycles over the elapsed TSC (spike pitfall 9: QueryThreadCycleTime counts cycles, not time). A window is at
    // least 1 s; a different calling thread (offscreen) starts a new window.
    const DWORD tid = GetCurrentThreadId();
    ULONG64 cycles = 0;
    if (!QueryThreadCycleTime(GetCurrentThread(), &cycles)) return;
    const uint64_t tsc = __rdtsc();
    if (tid != cpuThreadId_ || cpuQpc0_ == 0) {
        cpuThreadId_ = tid;
        cpuCycles0_ = cycles;
        cpuTsc0_ = tsc;
        cpuQpc0_ = nowQpcNs;
        cpuPct_ = -1.0f;
        return;
    }
    if (nowQpcNs - cpuQpc0_ < 1'000'000'000) return;
    const double dTsc = static_cast<double>(tsc - cpuTsc0_);
    if (dTsc > 0)
        cpuPct_ = static_cast<float>(std::clamp(100.0 * static_cast<double>(cycles - cpuCycles0_) / dTsc, 0.0, 100.0));
    cpuCycles0_ = cycles;
    cpuTsc0_ = tsc;
    cpuQpc0_ = nowQpcNs;
}

// Interval ring and DXGI present statistics, after each presented frame. GetFrameStatistics is called while holding
// statsMutex_ (at most every 100 ms): it is a cheap DXGI query, and the lock only ever blocks a zsr_get_stats caller for
// that long; keeping both under one lock keeps the sample ring consistent for the reader. When the call fails (the spike saw
// DISJOINT / INVALID_CALL), the samples are dropped and the deltas report -1 until a sample succeeds again; while the
// presents stop (idle renderer) no new sample is taken, so the 10 s delta stays frozen at its last value until the next
// frame instead of decaying to 0.
void Renderer::recordPresent(int64_t nowQpcNs) {
    std::lock_guard<std::mutex> g(statsMutex_);
    if (lastPresentQpcNs_ != 0) {
        intervals_[intervalNext_] = static_cast<float>(static_cast<double>(nowQpcNs - lastPresentQpcNs_) / 1e6);
        intervalNext_ = (intervalNext_ + 1) % kStatWindow;
        intervalCount_ = std::min(intervalCount_ + 1, kStatWindow);
    }
    lastPresentQpcNs_ = nowQpcNs;
    if (offscreen() || !target_) return;
    // DXGI frame statistics at most every 100 ms: 128 samples cover more than the 10 s asked for.
    if (lastPresentSampleNs_ != 0 && nowQpcNs - lastPresentSampleNs_ < 100'000'000) return;
    lastPresentSampleNs_ = nowQpcNs;
    uint32_t pc = 0, rc = 0;
    if (!target_->frameStatistics(pc, rc)) {
        presentStatsFailed_ = true;  // the spike saw failures: report -1 until a sample succeeds again
        presentSampleCount_ = presentSampleNext_ = 0;
        return;
    }
    presentStatsFailed_ = false;
    presentSamples_[presentSampleNext_] = {nowQpcNs, pc, rc};
    presentSampleNext_ = (presentSampleNext_ + 1) % kPresentSamples;
    presentSampleCount_ = std::min(presentSampleCount_ + 1, kPresentSamples);
}

void Renderer::getStats(zsr_stats& out) const {
    out.adapter_is_warp = warp_ ? 1 : 0;
    out.frames_rendered = framesRendered_;
    out.fft_frames_ingested = ingested_;
    out.fft_frames_dropped = dropped_;
    std::vector<float> gpu, iv;
    out.gpu_ms_last = -1.0f;
    out.present_count_delta = out.present_refresh_count_delta = -1;
    {
        std::lock_guard<std::mutex> g(statsMutex_);
        gpu.reserve(gpuCount_);
        for (size_t i = 0; i < gpuCount_; ++i) gpu.push_back(gpuFrames_[i].total);
        iv.assign(intervals_.begin(), intervals_.begin() + static_cast<std::ptrdiff_t>(intervalCount_));
        if (gpuCount_ != 0) out.gpu_ms_last = gpuLast_;
        // The newest sample against the oldest one within 10 s of it.
        if (!presentStatsFailed_ && presentSampleCount_ >= 2) {
            const size_t newest = (presentSampleNext_ + kPresentSamples - 1) % kPresentSamples;
            const PresentSample n = presentSamples_[newest];
            PresentSample o = n;
            for (size_t k = 1; k < presentSampleCount_; ++k) {
                const PresentSample& c = presentSamples_[(newest + kPresentSamples - k) % kPresentSamples];
                if (n.qpcNs - c.qpcNs > 10'000'000'000) break;
                o = c;
            }
            out.present_count_delta = static_cast<int64_t>(static_cast<uint32_t>(n.present - o.present));
            out.present_refresh_count_delta = static_cast<int64_t>(static_cast<uint32_t>(n.refresh - o.refresh));
        }
    }
    out.gpu_ms_p50 = quantile(gpu, 0.50);
    out.gpu_ms_p95 = quantile(gpu, 0.95);
    out.gpu_ms_p99 = quantile(gpu, 0.99);
    out.frame_interval_ms_p50 = quantile(iv, 0.50);
    out.frame_interval_ms_p99 = quantile(iv, 0.99);
    out.render_thread_cpu_pct = cpuPct_;
    out.refresh_hz = static_cast<float>(refreshHz());
    out.history_width = historyWidth_;
    out.history_rows = historyRows_;
}

std::vector<std::pair<std::string, float>> Renderer::debugPassMeansMs() const {
    std::vector<std::pair<std::string, float>> r;
    std::lock_guard<std::mutex> g(statsMutex_);
    for (int p = 0; p < passCount_; ++p) {
        double sum = 0;
        for (size_t i = 0; i < gpuCount_; ++i) sum += gpuFrames_[i].pass[p];
        r.emplace_back(passNames_[p], gpuCount_ ? static_cast<float>(sum / static_cast<double>(gpuCount_)) : -1.0f);
    }
    return r;
}

std::string Renderer::debugAdapterName() const { return adapterName_; }

size_t Renderer::debugCollectedFrames() const {
    std::lock_guard<std::mutex> g(statsMutex_);
    return gpuCount_;
}

// ---- Test seams -------------------------------------------------------------------------------------------------

void Renderer::setOptions(const RenderOptions& o) {
    std::lock_guard<std::mutex> g(stateMutex_);
    pending_.opts = o;
    markDirty();
}

RenderOptions Renderer::options() const {
    std::lock_guard<std::mutex> g(stateMutex_);
    return pending_.opts;
}

void Renderer::debugSimulateDeviceLoss() {
    std::lock_guard<std::mutex> g(stateMutex_);
    simulateLoss_ = true;
    markDirty();
}

Layout Renderer::currentLayout() const {
    std::lock_guard<std::mutex> g(stateMutex_);
    return computeLayout(std::min(pending_.w, kMaxTargetDim), std::min(pending_.h, kMaxTargetDim), pending_.scale,
                         pending_.display.split, (pending_.display.features & ZSR_FEAT_BAND_STRIP) != 0);
}

}  // namespace zsr::gpu


namespace zsr::gpu {

void Renderer::debugFailNext(FailPoint p, HRESULT hr) {
    (p == FailPoint::Resize    ? failResize_
     : p == FailPoint::Present ? failPresent_
     : p == FailPoint::Readback ? failReadback_
                                : failTextDraw_) = hr;
    std::lock_guard<std::mutex> g(stateMutex_);
    markDirty();
}

void Renderer::debugPostRequest(const zsr_request& q, int copies) {
    std::lock_guard<std::mutex> g(stateMutex_);
    for (int i = 0; i < copies; ++i) postedRequests_.push_back(q);
    markDirty();
}

void Renderer::debugSetStopTimeoutMs(uint32_t ms) { stopTimeoutMs_ = ms; }

void Renderer::debugFailNextThreadStart() { failThreadStart_ = true; }

void Renderer::setReduction(int reduction) {
    std::lock_guard<std::mutex> g(stateMutex_);
    pending_.display.reduction = reduction == kReduceAverage ? ZSR_REDUCE_AVERAGE : ZSR_REDUCE_PEAK;
    markDirty();
}

uint64_t Renderer::debugD3DErrorCount() const {
    if (!gpu_.dev) return 0;
    Microsoft::WRL::ComPtr<ID3D11InfoQueue> q;
    if (FAILED(gpu_.dev.As(&q))) return 0;
    uint64_t errors = 0;
    const UINT64 n = q->GetNumStoredMessages();
    for (UINT64 i = 0; i < n; ++i) {
        SIZE_T len = 0;
        if (FAILED(q->GetMessage(i, nullptr, &len)) || len == 0) continue;
        std::vector<uint8_t> buf(len);
        auto* msg = reinterpret_cast<D3D11_MESSAGE*>(buf.data());
        if (SUCCEEDED(q->GetMessage(i, msg, &len)) &&
            (msg->Severity == D3D11_MESSAGE_SEVERITY_ERROR || msg->Severity == D3D11_MESSAGE_SEVERITY_CORRUPTION))
            ++errors;
    }
    return errors;
}

}  // namespace zsr::gpu

// ---- Display settings, palettes, auto-levels and the frame cap (Task 8) -------------------------------------------

namespace zsr::gpu {

zsr_display_settings defaultDisplaySettings() {
    zsr_display_settings d{};
    d.struct_size = sizeof d;
    d.palette = 0;
    d.auto_levels = 1;
    d.min_db = kDefaultMinDb;
    d.max_db = kDefaultMaxDb;
    d.contrast = 1.0f;
    d.reduction = ZSR_REDUCE_PEAK;
    d.split = 0.3f;
    d.features = ZSR_FEAT_GLOW | ZSR_FEAT_FILL | ZSR_FEAT_PEAK_HOLD | ZSR_FEAT_TIME_TICKS | ZSR_FEAT_VIGNETTE |
                 ZSR_FEAT_BAND_STRIP | ZSR_FEAT_BOOKMARKS | ZSR_FEAT_CROSSHAIR;
    d.spectrum_averaging = 0.3f;
    d.peak_hold_decay_db_s = 10.0f;
    d.max_fps = 0;
    d.theme = ZSR_THEME_DARK;
    return d;
}

namespace {

constexpr uint32_t kKnownFeatures = ZSR_FEAT_GLOW | ZSR_FEAT_FILL | ZSR_FEAT_PEAK_HOLD | ZSR_FEAT_PERSISTENCE |
                                    ZSR_FEAT_BLOOM | ZSR_FEAT_TIME_TICKS | ZSR_FEAT_VIGNETTE | ZSR_FEAT_BAND_STRIP |
                                    ZSR_FEAT_BOOKMARKS | ZSR_FEAT_CROSSHAIR;
constexpr int32_t kMaxImportedPalettes = 32;

bool inRange(float v, float lo, float hi) { return std::isfinite(v) && v >= lo && v <= hi; }

double queryDwmRefreshHz() {
    DWM_TIMING_INFO t{};
    t.cbSize = sizeof t;
    if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &t)) && t.rateRefresh.uiDenominator != 0 &&
        t.rateRefresh.uiNumerator != 0) {
        const double hz = static_cast<double>(t.rateRefresh.uiNumerator) / t.rateRefresh.uiDenominator;
        if (hz >= 10.0 && hz <= 1000.0) return hz;
    }
    return 60.0;
}

}  // namespace

zsr_status Renderer::setDisplay(const zsr_display_settings* sp, std::string& err) {
    if (!sp || sp->struct_size < sizeof(zsr_display_settings)) {
        err = "zsr_set_display: s is NULL or s->struct_size is smaller than zsr_display_settings v1";
        return ZSR_ERR_INVALID_ARG;
    }
    const zsr_display_settings s = *sp;  // the v1 fields
    auto bad = [&](const char* msg) {
        err = std::string("zsr_set_display: ") + msg;
        return ZSR_ERR_INVALID_ARG;
    };
    // Everything is validated before anything is applied (R15).
    if (!std::isfinite(s.min_db) || !std::isfinite(s.max_db) || s.min_db >= s.max_db)
        return bad("min_db and max_db must be finite with min_db < max_db");
    if (!inRange(s.contrast, 0.25f, 4.0f)) return bad("contrast must be in [0.25, 4]");
    if (s.reduction != ZSR_REDUCE_PEAK && s.reduction != ZSR_REDUCE_AVERAGE)
        return bad("reduction must be ZSR_REDUCE_PEAK or ZSR_REDUCE_AVERAGE");
    if (!(s.split == 0.0f || inRange(s.split, 0.1f, 0.8f))) return bad("split must be 0 or in [0.1, 0.8]");
    if (s.features & ~kKnownFeatures) return bad("features has unknown bits");
    if (!inRange(s.spectrum_averaging, 0.0f, 0.95f)) return bad("spectrum_averaging must be in [0, 0.95]");
    if (!inRange(s.peak_hold_decay_db_s, 0.0f, 200.0f)) return bad("peak_hold_decay_db_s must be in [0, 200]");
    if (s.max_fps < 0 || s.max_fps > 1000) return bad("max_fps must be in [0, 1000]");
    if (s.theme != ZSR_THEME_DARK && s.theme != ZSR_THEME_LIGHT) return bad("theme must be ZSR_THEME_DARK or _LIGHT");
    std::lock_guard<std::mutex> g(stateMutex_);
    if (s.palette < 0 || s.palette >= static_cast<int32_t>(paletteLuts_.size()))
        return bad("palette is outside [0, zsr_palette_count)");
    if (s.palette != pending_.display.palette) ++pending_.lutRev;
    pending_.display = s;
    pending_.display.struct_size = sizeof(zsr_display_settings);
    pending_.display.auto_levels = s.auto_levels != 0 ? 1 : 0;
    markDirty();
    return ZSR_OK;
}

int32_t Renderer::paletteCount() const {
    std::lock_guard<std::mutex> g(stateMutex_);
    return static_cast<int32_t>(paletteLuts_.size());
}

bool Renderer::paletteName(int32_t index, std::string& out) const {
    std::lock_guard<std::mutex> g(stateMutex_);
    if (index < 0 || index >= static_cast<int32_t>(paletteNames_.size())) return false;
    out = paletteNames_[static_cast<size_t>(index)];
    return true;
}

zsr_status Renderer::importPalette(const char* json, int32_t& outIndex, std::string& err) {
    Palette p;
    std::string perr;
    if (!parsePaletteJson(json, p, perr)) {  // size, UTF-8 and depth limits are checked inside
        err = "zsr_import_palette_json: " + perr;
        return ZSR_ERR_PARSE;
    }
    const auto lut = buildLut(p);
    std::lock_guard<std::mutex> g(stateMutex_);
    if (importedPalettes_ >= kMaxImportedPalettes) {
        err = "zsr_import_palette_json: at most 32 palettes can be imported per renderer";
        return ZSR_ERR_STATE;
    }
    // Both vectors grow together or not at all (bad_alloc): reserve first, then the pushes cannot throw.
    paletteNames_.reserve(paletteNames_.size() + 1);
    paletteLuts_.reserve(paletteLuts_.size() + 1);
    paletteNames_.push_back(p.name);
    paletteLuts_.push_back(lut);
    ++importedPalettes_;
    outIndex = static_cast<int32_t>(paletteLuts_.size()) - 1;
    return ZSR_OK;
}

void Renderer::resetAutoLevels() {
    autoLevels_.reset();
    autoHaveTs_ = false;
}

void Renderer::updateAutoLevels(const FrameView& f) {
    double dt = 0.0;
    if (autoHaveTs_) dt = std::clamp(static_cast<double>(satSubNs(f.timestampNs, autoLastTsNs_)) * 1e-9, 0.0, 5.0);
    autoHaveTs_ = true;
    autoLastTsNs_ = f.timestampNs;
    size_t i0 = 0, i1 = f.bins;
    const View v = displayView();
    if (v.spanHz > 0 && f.spanHz > 0 && f.bins > 0) {
        // The bins inside the current view: the view window in Hz, mapped through this frame's own centre and span.
        const double centre = displayCenterHz() + v.offsetHz;
        const double lo = centre - v.spanHz / 2, hi = centre + v.spanHz / 2;
        const double flo = f.centerHz - f.spanHz / 2, binHz = f.spanHz / f.bins;
        const double a = std::clamp(std::floor((lo - flo) / binHz), 0.0, static_cast<double>(f.bins));
        const double b = std::clamp(std::ceil((hi - flo) / binHz), 0.0, static_cast<double>(f.bins));
        if (b > a) {
            i0 = static_cast<size_t>(a);
            i1 = static_cast<size_t>(b);
        }
    }
    autoLevels_.update(std::span<const float>(f.data + i0, i1 - i0), dt);
}

int Renderer::intervalFor(int32_t maxFps, double refresh) {
    if (maxFps <= 0) return 1;
    const double k = std::ceil(refresh / static_cast<double>(maxFps) - 1e-3);
    return static_cast<int>(std::clamp(k, 1.0, 4.0));
}

double Renderer::refreshHz() const {
    if (const double o = refreshOverrideHz_.load(); o > 0) return o;
    const int64_t now = qpcNowNs();
    const double cached = refreshCacheHz_.load();
    if (cached > 0 && now - refreshCacheNs_.load() < 1'000'000'000) return cached;
    const double hz = queryDwmRefreshHz();
    refreshCacheHz_ = hz;
    refreshCacheNs_ = now;
    return hz;
}

int Renderer::presentInterval() const {
    int32_t fps;
    {
        std::lock_guard<std::mutex> g(stateMutex_);
        fps = pending_.display.max_fps;
    }
    return intervalFor(fps, refreshHz());
}

zsr_display_settings Renderer::displaySettings() const {
    std::lock_guard<std::mutex> g(stateMutex_);
    return pending_.display;
}

// ---- Host data (Task 10) ------------------------------------------------------------------------------------------

std::vector<VfoInfo> Renderer::vfos() const {
    std::lock_guard<std::mutex> g(stateMutex_);
    return pending_.vfos ? *pending_.vfos : std::vector<VfoInfo>{};
}

zsr_status Renderer::setVfosJson(const char* json, std::string& err) {
    std::lock_guard<std::mutex> h(hostMutex_);  // the parse runs outside stateMutex_, so the render thread never waits
    std::vector<VfoInfo> v = vfos();             // labels of VFOs that keep their name carry over
    std::string perr;
    if (!parseVfoList(json, v, perr)) {
        err = "zsr_set_vfos_json: " + perr;
        return ZSR_ERR_PARSE;
    }
    auto snap = std::make_shared<const std::vector<VfoInfo>>(std::move(v));
    std::lock_guard<std::mutex> g(stateMutex_);
    pending_.vfos = std::move(snap);
    markDirty();
    return ZSR_OK;
}

zsr_status Renderer::applyVfoEventJson(const char* json, std::string& err) {
    std::lock_guard<std::mutex> h(hostMutex_);
    std::vector<VfoInfo> v = vfos();
    std::string perr;
    if (!applyVfoEvent(json, v, perr)) {
        err = "zsr_apply_vfo_event_json: " + perr;
        return ZSR_ERR_PARSE;
    }
    auto snap = std::make_shared<const std::vector<VfoInfo>>(std::move(v));
    std::lock_guard<std::mutex> g(stateMutex_);
    pending_.vfos = std::move(snap);
    markDirty();
    return ZSR_OK;
}

zsr_status Renderer::setVfoLabel(const char* vfo, const char* label, std::string& err) {
    constexpr size_t kMaxLabel = 32;
    const std::string_view l(label);
    if (l.size() > kMaxLabel) {
        err = "zsr_set_vfo_label: label is longer than 32 bytes";
        return ZSR_ERR_INVALID_ARG;
    }
    std::string uerr;
    if (!checkJsonInput(l, kMaxLabel, 64, uerr)) {  // UTF-8 validation (the depth limit can't trigger at 32 bytes)
        err = "zsr_set_vfo_label: label is not valid UTF-8";
        return ZSR_ERR_INVALID_ARG;
    }
    std::string name(vfo);
    truncateHostName(name);  // stored names are cut the same way (R27)
    std::lock_guard<std::mutex> h(hostMutex_);
    std::vector<VfoInfo> v = vfos();
    auto it = std::find_if(v.begin(), v.end(), [&](const VfoInfo& x) { return x.name == name; });
    if (it == v.end()) {
        err = "zsr_set_vfo_label: no VFO named \"" + name + "\"";
        return ZSR_ERR_NOT_FOUND;
    }
    it->label.assign(l);
    auto snap = std::make_shared<const std::vector<VfoInfo>>(std::move(v));
    std::lock_guard<std::mutex> g(stateMutex_);
    pending_.vfos = std::move(snap);
    markDirty();
    return ZSR_OK;
}

zsr_status Renderer::setBookmarksJson(const char* json, std::string& err) {
    std::lock_guard<std::mutex> h(hostMutex_);
    std::vector<Bookmark> v;
    std::string perr;
    if (!parseBookmarks(json, v, perr)) {
        err = "zsr_set_bookmarks_json: " + perr;
        return ZSR_ERR_PARSE;
    }
    auto snap = std::make_shared<const std::vector<Bookmark>>(std::move(v));
    std::lock_guard<std::mutex> g(stateMutex_);
    pending_.bookmarks = std::move(snap);
    markDirty();
    return ZSR_OK;
}

zsr_status Renderer::setBandPlanJson(const char* json, std::string& err) {
    std::lock_guard<std::mutex> h(hostMutex_);
    std::vector<BandSegment> v;
    std::string perr;
    if (!parseBandPlan(json, v, perr)) {
        err = "zsr_set_band_plan_json: " + perr;
        return ZSR_ERR_PARSE;
    }
    auto snap = std::make_shared<const std::vector<BandSegment>>(std::move(v));
    std::lock_guard<std::mutex> g(stateMutex_);
    pending_.bands = std::move(snap);
    markDirty();
    return ZSR_OK;
}

void Renderer::debugSetRefreshHz(double hz) { refreshOverrideHz_ = hz; }

}  // namespace zsr::gpu

// ---- Text layer, pointer input and the cursor readout (Task 11) ---------------------------------------------------

namespace zsr::gpu {

void Renderer::pushInput(const InputEvent& e) {
    if (inputQueue_.size() >= kMaxQueuedPointerEvents) {
        // Full (a flood between two frames): drop the oldest MOVE, which only the newest positions need; never a DOWN
        // or an UP while a MOVE can go instead.
        auto it = std::find_if(inputQueue_.begin(), inputQueue_.end(), [](const InputEvent& q) {
            return q.kind == InputEvent::Kind::Pointer && q.p.kind == ZSR_PTR_MOVE;
        });
        if (it != inputQueue_.end())
            inputQueue_.erase(it);
        else
            inputQueue_.pop_front();
    }
    inputQueue_.push_back(e);
    markDirty();
}

void Renderer::pointer(const zsr_pointer_event& e) {
    InputEvent q;
    q.kind = InputEvent::Kind::Pointer;
    q.p = e;
    std::lock_guard<std::mutex> g(stateMutex_);
    pushInput(q);
}

void Renderer::manipulation(float scale, float dx, float cx, float cy) {
    std::lock_guard<std::mutex> g(stateMutex_);
    if (!inputQueue_.empty() && inputQueue_.back().kind == InputEvent::Kind::Manipulation) {
        // Consecutive deltas between two frames merge into one (bounded, so the merge stays finite).
        InputEvent& m = inputQueue_.back();
        m.scale = std::clamp(m.scale * scale, 1e-6f, 1e6f);
        m.dx = std::clamp(m.dx + dx, -1e7f, 1e7f);
        m.cx = cx;
        m.cy = cy;
        markDirty();
        return;
    }
    InputEvent q;
    q.kind = InputEvent::Kind::Manipulation;
    q.scale = scale;
    q.dx = dx;
    q.cx = cx;
    q.cy = cy;
    pushInput(q);
}

void Renderer::key(int32_t vk, bool down, uint32_t mods) {
    InputEvent q;
    q.kind = InputEvent::Kind::Key;
    q.vk = vk;
    q.down = down;
    q.mods = mods;
    std::lock_guard<std::mutex> g(stateMutex_);
    pushInput(q);
}

InputContext Renderer::inputContext() const {
    InputContext c;
    c.centerHz = displayCenterHz();
    c.bandSpanHz = bandSpanHz();
    c.bins = history_.bins();
    const bool bandStrip = (cur_.display.features & ZSR_FEAT_BAND_STRIP) != 0;
    c.layout = computeLayout(clampTargetDim(cur_.w), clampTargetDim(cur_.h), cur_.scale, interaction_.split(), bandStrip);
    c.dpiScale = cur_.scale;
    c.vfos = hostVfos_ ? hostVfos_.get() : nullptr;  // the host's list: requests carry the host's names
    c.bookmarks = (cur_.display.features & ZSR_FEAT_BOOKMARKS) != 0 && cur_.bookmarks ? cur_.bookmarks.get() : nullptr;
    c.bands = bandStrip && cur_.bands ? cur_.bands.get() : nullptr;
    c.placed = placed_;  // written only by this thread (drawTextLayer); others read it under the lock
    c.doubleClickSec = doubleClickSec_;
    c.doubleClickPx = doubleClickPx_ * cur_.scale;
    c.split = cur_.display.split;
    return c;
}

bool Renderer::runInteraction(int64_t nowNs) {
    // Host changes first: zsr_set_view (once per call), a new VFO list (tune transitions), the split.
    if (cur_.viewSeq != appliedViewSeq_) {
        appliedViewSeq_ = cur_.viewSeq;
        interaction_.setHostView(cur_.view, cur_.viewAnimate, static_cast<double>(nowNs) * 1e-9);
    }
    if (!hostVfosSeen_ || cur_.vfos != hostVfos_) {
        hostVfosSeen_ = true;
        hostVfos_ = cur_.vfos;
        interaction_.setHostVfos(hostVfos_ ? *hostVfos_ : std::vector<VfoInfo>{});
    }
    interaction_.setHostSplit(cur_.display.split);
    const bool hadInput = !inputEvents_.empty();
    requests_.clear();
    InputContext c = inputContext();
    for (const InputEvent& e : inputEvents_) {
        switch (e.kind) {
            case InputEvent::Kind::Pointer:
                // The cursor position for the crosshair and the readout (Task 11).
                if (e.p.kind == ZSR_PTR_MOVE || e.p.kind == ZSR_PTR_DOWN || e.p.kind == ZSR_PTR_UP) {
                    cursorIn_ = true;
                    cursorX_ = e.p.x;
                    cursorY_ = e.p.y;
                } else if (e.p.kind == ZSR_PTR_LEAVE) {
                    cursorIn_ = false;
                }
                interaction_.setWheelMode(wheelMode_.load());  // ABI v3 (zsr_set_wheel_mode)
                interaction_.setWheelStep(wheelStepHz_.load());  // zsr_set_wheel_step
                interaction_.pointer(e.p, c, requests_);
                break;
            case InputEvent::Kind::Manipulation:
                interaction_.manipulation(e.scale, e.dx, e.cx, e.cy, c, requests_);
                break;
            case InputEvent::Kind::Key: interaction_.key(e.vk, e.down, e.mods, c, requests_); break;
        }
        // A splitter drag changes the layout the next event is hit-tested against.
        c.layout = computeLayout(clampTargetDim(cur_.w), clampTargetDim(cur_.h), cur_.scale, interaction_.split(),
                                 (cur_.display.features & ZSR_FEAT_BAND_STRIP) != 0);
    }
    inputEvents_.clear();
    interaction_.tick(static_cast<double>(nowNs) * 1e-9, c, requests_);
    // Requests leave through the outbox after the frame, on this thread, with no lock held (P12).
    for (const Request& rq : requests_) {
        zsr_request q{};
        q.struct_size = sizeof q;
        q.kind = rq.kind;
        q.a = rq.a;
        q.b = rq.b;
        const size_t n = std::min(rq.vfo.size(), sizeof q.vfo - 1);  // names are <= 127 bytes (R27)
        std::memcpy(q.vfo, rq.vfo.data(), n);
        q.vfo[n] = '\0';
        outbox_.push_back(q);
    }
    // VFOs are drawn where Interaction shows them (drag previews, tune transitions).
    if (hostVfos_ && interaction_.overridesVfos())
        cur_.vfos = std::make_shared<const std::vector<VfoInfo>>(interaction_.displayedVfos(*hostVfos_));
    return hadInput || !requests_.empty() || interaction_.animating();
}

void Renderer::cursorReadout(zsr_cursor_readout& out) const {
    std::lock_guard<std::mutex> g(stateMutex_);
    out.region = readout_.region;
    out.hz = readout_.hz;
    out.db = readout_.db;
    out.seconds_ago = readout_.seconds_ago;
}

PlacedRects Renderer::placedRects() const {
    std::lock_guard<std::mutex> g(stateMutex_);
    return placed_;
}

void Renderer::updateReadout(const View& view, double centerHz, int64_t nowNs) {
    ID3D11DeviceContext* ctx = gpu_.ctx.Get();
    constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
    // Collect last frame's readbacks first (1 frame latency, never a stall).
    {
        History::TexelKey k{};
        float v[History::kMaxReadTexels];
        if (history_.pollTexels(ctx, k, v)) {
            wfDone_ = k;
            std::copy(std::begin(v), std::end(v), std::begin(wfTexels_));
            wfDoneCombine_ = wfPendingCombine_;
            wfHave_ = true;
        }
        uint32_t col = 0;
        uint64_t serial = 0;
        std::array<float, 4> c{};
        if (spectrum_.pollColumn(ctx, col, serial, c)) {
            spDoneCol_ = col;
            spDoneSerial_ = serial;
            spDone_ = c;
            spHave_ = true;
        }
    }
    zsr_cursor_readout ro{};
    ro.struct_size = sizeof ro;
    ro.db = kNaN;
    readoutNeedsFrame_ = false;
    const Layout& lay = layout_;
    if (cursorIn_ && view.spanHz > 0 && lay.freqAxis.w >= 1.0f) {
        if (lay.spectrum.contains(cursorX_, cursorY_))
            ro.region = 1;
        else if (lay.waterfall.contains(cursorX_, cursorY_))
            ro.region = 2;
    }
    const bool peak = cur_.display.reduction == ZSR_REDUCE_PEAK;
    if (ro.region == 1) {
        const double hzPerPx = view.spanHz / lay.spectrum.w;
        ro.hz = centerHz + view.offsetHz - view.spanHz / 2 + (cursorX_ - lay.spectrum.x) * hzPerPx;
        // The drawn column under the cursor: max (peak) or mean (average) of the averaged spectrum, as spectrum_ps.
        if (spectrum_.columnsReady()) {
            const auto col = static_cast<uint32_t>(std::max(0.0f, std::floor(cursorX_ - lay.spectrum.x)));
            if (col < spectrum_.cols()) {
                if (!spectrum_.columnPending() && (!spHave_ || spDoneCol_ != col ||
                                                   spDoneSerial_ != spectrum_.columnsSerial()))
                    spectrum_.requestColumn(ctx, col);
                readoutNeedsFrame_ = spectrum_.columnPending();
            }
            if (spHave_) {
                const float v = peak ? spDone_[0] : spDone_[2];
                ro.db = v > -299.0f ? v : kNaN;  // a column outside the band is kHistoryMinDb (-300)
            }
        }
    } else if (ro.region == 2) {
        const Rect& wf = lay.waterfall;
        const double hzPerPx = view.spanHz / wf.w;
        const double viewLow = centerHz + view.offsetHz - view.spanHz / 2;
        ro.hz = viewLow + (cursorX_ - wf.x) * hzPerPx;
        // P8: screen row y blends ages floor(y) and floor(y) + 1 with weight p on the older; take the nearer.
        const double y = std::floor(static_cast<double>(cursorY_ - wf.y));
        const float p = scrollPhase(history_, nowNs);
        const double age = y + (p <= 0.5f ? 1.0 : 0.0);
        History::RowInfo ri{};
        if (age >= 0 && age < static_cast<double>(history_.rows()) &&
            history_.rowAt(static_cast<uint32_t>(age), ri) && ri.spanHz > 0 && history_.levels() > 0) {
            const double ageSec = static_cast<double>(satSubNs(nowNs, ri.timestampNs)) / 1e9;
            ro.seconds_ago = static_cast<float>(std::max(0.0, ageSec));
            // The texels waterfall_ps combines for this pixel (same level choice and bounds as the shader).
            const double width = history_.width();
            const double scale = width / ri.spanHz;  // columns per Hz
            const double px0 = std::floor(cursorX_ - wf.x);
            const double c0 = (viewLow + px0 * hzPerPx - (ri.centerHz - ri.spanHz / 2)) * scale;
            const double cpp = hzPerPx * scale;
            const double c1 = c0 + cpp, cc = c0 + 0.5 * cpp;
            if (cc >= 0 && cc < width) {
                History::TexelKey key{};
                key.row = ri.row;
                key.timestampNs = ri.timestampNs;
                WfCombine comb{};
                comb.reduction = cur_.display.reduction;  // the pyramid levels >= 1 depend on it
                if (cpp < 1.0) {
                    const double u = cc - 0.5, fl = std::floor(u);
                    const int w0 = static_cast<int>(width) - 1;
                    const int a = std::clamp(static_cast<int>(fl), 0, w0);
                    const int b = std::clamp(static_cast<int>(fl) + 1, 0, w0);
                    key.level = 0;
                    key.first = static_cast<uint32_t>(a);
                    key.count = static_cast<uint32_t>(b - a + 1);
                    comb.lerp = true;
                    comb.t = static_cast<float>(u - fl);
                } else {
                    const int levels = history_.levels();
                    const int level = std::clamp(static_cast<int>(std::floor(std::log2(cpp))), 0, levels - 1);
                    const double inv = std::ldexp(1.0, -level);
                    const int wl = static_cast<int>(history_.levelWidth(level));
                    const int t0 = std::clamp(static_cast<int>(std::floor(std::max(c0, 0.0) * inv)), 0, wl - 1);
                    const int t1 = std::clamp(static_cast<int>(std::ceil(std::min(c1, width) * inv)) - 1, t0,
                                              std::min(t0 + 2, wl - 1));
                    key.level = static_cast<uint32_t>(level);
                    key.first = static_cast<uint32_t>(t0);
                    key.count = static_cast<uint32_t>(t1 - t0 + 1);
                }
                const bool fresh = wfHave_ && wfDone_ == key && wfDoneCombine_.reduction == comb.reduction;
                if (!history_.texelPending() && !fresh && history_.requestTexels(ctx, key))
                    wfPendingCombine_ = comb;
                readoutNeedsFrame_ = history_.texelPending();
                if (wfHave_) {
                    // The last completed readback (this pixel's once it lands): combined with the active reduction.
                    const uint32_t n = std::min(wfDone_.count, History::kMaxReadTexels);
                    if (wfDoneCombine_.lerp) {
                        const float a = wfTexels_[0], b = n > 1 ? wfTexels_[1] : wfTexels_[0];
                        ro.db = a + (b - a) * wfDoneCombine_.t;
                    } else {
                        float mx = wfTexels_[0], sum = 0;
                        for (uint32_t i = 0; i < n; ++i) {
                            mx = std::max(mx, wfTexels_[i]);
                            sum += wfTexels_[i];
                        }
                        ro.db = peak ? mx : sum / static_cast<float>(std::max(n, 1u));
                    }
                }
            }
        }
    }
    std::lock_guard<std::mutex> g(stateMutex_);
    readout_ = ro;
}

std::string Renderer::localTimeLabel(int64_t tsNs) const {
    // Saturating: tsNs is an untrusted ring timestamp (final review item 9).
    const int64_t d = satSubNs(tsNs, timeBaseQpcNs_) / 100;
    const auto base = static_cast<int64_t>(timeBaseFt_);
    if (d > 0 && base > INT64_MAX - d) return {};
    const int64_t ft = base + d;
    if (ft < 0) return {};
    FILETIME f{};
    f.dwLowDateTime = static_cast<DWORD>(static_cast<uint64_t>(ft) & 0xFFFFFFFFu);
    f.dwHighDateTime = static_cast<DWORD>(static_cast<uint64_t>(ft) >> 32);
    SYSTEMTIME utc{}, local{};
    if (!FileTimeToSystemTime(&f, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) return {};
    char buf[16];
    std::snprintf(buf, sizeof buf, "%02u:%02u:%02u", static_cast<unsigned>(local.wHour),
                  static_cast<unsigned>(local.wMinute), static_cast<unsigned>(local.wSecond));
    return buf;
}

void Renderer::drawTextLayer(const View& view, double centerHz, float minDb, float maxDb) {
    const Layout& lay = layout_;
    const float s = cur_.scale;
    const uint32_t feat = cur_.display.features;
    TextFrame& f = textFrame_;  // reused every frame: no per-frame allocations once the capacities have grown
    f.reset();
    f.layout = lay;
    f.dpiScale = s;
    f.theme = cur_.display.theme;
    const float w = lay.freqAxis.w;
    const bool haveView = view.spanHz > 0 && bandSpanHz() > 0 && w >= 1.0f;
    const double low = centerHz + view.offsetHz - view.spanHz / 2;
    constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
    auto xOf = [&](double absHz) {  // target x, kept finite and near the target (as buildCompositeInputs)
        const double x = lay.freqAxis.x + (absHz - low) / view.spanHz * w;
        return static_cast<float>(std::clamp(x, -4.0 * w, 5.0 * w));
    };
    if (haveView) {
        f.viewLowHz = low;
        f.viewSpanHz = view.spanHz;
        // The spectrum grid's spacing (R26), so the labels sit on the grid lines.
        frequencyTicks(low, low + view.spanHz, w, 90.0 * s, f.freqTicks);
    }
    const DbRange r = spectrumRange(minDb, maxDb);
    f.dbLo = r.lo;
    f.dbHi = r.hi;
    if (lay.spectrum.h >= 1.0f) dbTicks(r.lo, r.hi, lay.spectrum.h, 30.0 * s, f.dbTicks);
    // The snapshot puts the time labels in its left margin (composeSnapshot) and keeps only the tick lines in the frame.
    for (size_t i = 0; !snapshotMode_ && i < compositeIn_.tickRowsY.size() && i < tickLabelTs_.size(); ++i) {
        std::string label = localTimeLabel(tickLabelTs_[i]);  // 8 characters: small-string, no heap
        if (!label.empty()) f.timeLabels.emplace_back(compositeIn_.tickRowsY[i], std::move(label));
    }
    // VFO chips (compositeIn_.vfoBands is index-aligned with the VFO list, up to kMaxVfoBands). A VFO whose passband
    // is entirely outside the view has no chip.
    if (cur_.vfos) {
        const std::vector<VfoInfo>& vs = *cur_.vfos;
        const size_t nChips = std::min(vs.size(), compositeIn_.vfoBands.size());
        // The chip texts first: the chips below view them, so vfoTexts must not reallocate afterwards.
        if (f.vfoTexts.size() < nChips) f.vfoTexts.resize(nChips);
        for (size_t i = 0; i < nChips; ++i)
            f.vfoTexts[i] = formatChip(vs[i].label, centerHz + vs[i].geom.offsetHz, vs[i].geom.bandwidthHz);
        for (size_t i = 0; i < nChips; ++i) {
            const VfoBand& b = compositeIn_.vfoBands[i];
            const bool visible = b.x1 >= lay.freqAxis.x && b.x0 <= lay.freqAxis.right();
            f.vfoChips.push_back({visible ? (b.x0 + b.x1) / 2 : kNaN, std::string_view(f.vfoTexts[i]), b.accent});
            if (vs[i].selected && (f.primaryVfoChip < 0 || !vs[static_cast<size_t>(f.primaryVfoChip)].selected))
                f.primaryVfoChip = static_cast<int>(i);
        }
        if (f.primaryVfoChip < 0 && !f.vfoChips.empty()) f.primaryVfoChip = 0;
    }
    // Bookmark chips: one per bookmark (placed().bookmarkChips is index-aligned with the bookmark list).
    if ((feat & ZSR_FEAT_BOOKMARKS) != 0 && cur_.bookmarks && haveView) {
        f.bookmarkChips.reserve(cur_.bookmarks->size());
        for (const Bookmark& b : *cur_.bookmarks) {
            const bool inView = b.hz >= low && b.hz <= low + view.spanHz;
            f.bookmarkChips.push_back({inView ? xOf(b.hz) : kNaN, inView ? std::string_view(b.name) : std::string_view(), b.rgba, b.priority});
        }
        // ABI v3: the card of the chip the pointer rested on (Interaction decides), while that bookmark is unchanged
        const Interaction::Hover hv = interaction_.hover();
        if (hv.region == 2 && hv.chipIndex >= 0 && static_cast<size_t>(hv.chipIndex) < cur_.bookmarks->size()) {
            const Bookmark& b = (*cur_.bookmarks)[static_cast<size_t>(hv.chipIndex)];
            if (b.hz == hv.chipHz && b.name == hv.chipName) {
                f.hoverCard = true;
                f.cardTitle = b.name;
                f.cardHint = b.hint;
                f.cardX = hv.x;
                f.cardChip = hv.chipRect;
            }
        }
    }
    // Band names (drawn only where they fit) and the hover card of the band under the cursor.
    if ((feat & ZSR_FEAT_BAND_STRIP) != 0 && cur_.bands && haveView && lay.bandStrip.h >= 1.0f) {
        // At most kMaxBandLabels visible labels per frame, the topmost (last) ones, so a 2048-band plan cannot thrash the
        // layout cache (final review item 11). Collected newest first, then drawn oldest first (the topmost last).
        constexpr size_t kMaxBandLabels = 64;
        for (size_t i = cur_.bands->size(); i-- > 0 && f.bandLabels.size() < kMaxBandLabels;) {
            const BandSegment& seg = (*cur_.bands)[i];
            if (seg.endHz <= low || seg.startHz >= low + view.spanHz) continue;
            const float x0 = std::max(xOf(seg.startHz), lay.freqAxis.x);
            const float x1 = std::min(xOf(seg.endHz), lay.freqAxis.right());
            if (!(x1 > x0)) continue;
            f.bandLabels.emplace_back(Rect{x0, lay.bandStrip.y, x1 - x0, lay.bandStrip.h}, seg.name);
        }
        std::reverse(f.bandLabels.begin(), f.bandLabels.end());
        // Task 12: Interaction decides which band is hovered (the last, topmost segment under the cursor) and keeps
        // the card up while the cursor travels from the strip to its "Tune here" button; the card stays anchored where
        // the cursor last was over the band.
        const Interaction::Hover hv = interaction_.hover();
        // Only while the index still names the band that was hovered (the host may have replaced the list, item 12).
        const BandSegment* hs = hv.region == 1 && hv.bandIndex >= 0 && static_cast<size_t>(hv.bandIndex) < cur_.bands->size()
                                    ? &(*cur_.bands)[static_cast<size_t>(hv.bandIndex)]
                                    : nullptr;
        if (hs && hs->startHz == hv.bandStartHz && hs->endHz == hv.bandEndHz && hs->name == hv.bandName) {
            const BandSegment& seg = *hs;
            f.hoverCard = true;
            f.cardTitle = seg.name;
            f.cardHint = seg.hint;
            f.cardX = hv.x;
        }
    }
    // Crosshair and readout card (the readout itself doesn't depend on the feature).
    zsr_cursor_readout ro{};
    {
        std::lock_guard<std::mutex> g(stateMutex_);
        ro = readout_;
    }
    // The snapshot never carries the crosshair, readout card or hover card (Task 13).
    if (snapshotMode_) f.hoverCard = false;
    if ((feat & ZSR_FEAT_CROSSHAIR) != 0 && ro.region != 0 && !snapshotMode_) {
        f.crosshair = true;
        f.readoutLines.push_back(formatReadoutFrequency(ro.hz, view.spanHz / w));
        if (std::isfinite(ro.db)) {
            char buf[32];
            std::snprintf(buf, sizeof buf, "%.1f dB", static_cast<double>(ro.db));
            f.readoutLines.emplace_back(buf);
        }
        if (ro.region == 2) f.readoutLines.push_back(formatSecondsAgo(ro.seconds_ago));
    }
    f.cx = cursorX_;
    f.cy = cursorY_;

    ID3D11DeviceContext* ctx = gpu_.ctx.Get();
    ID3D11RenderTargetView* none = nullptr;
    ctx->OMSetRenderTargets(1, &none, nullptr);  // D2D binds the backbuffer through its own bitmap
    HRESULT hr = text_.draw(f);
    if (const HRESULT fail = failTextDraw_.exchange(S_OK); fail != S_OK) hr = fail;
    // D2D shares the immediate context: start the next frame (and the readback) from the default state.
    ctx->ClearState();
    if (hr == D2DERR_RECREATE_TARGET || isDeviceLoss(hr)) {
        textLost_ = true;
    } else if (FAILED(hr)) {
        if (!textErrorLogged_) {
            textErrorLogged_ = true;
            OutputDebugStringA((hrText("zeesdr_render: text EndDraw", hr) + "\n").c_str());
        }
    } else {
        textErrorLogged_ = false;
    }
    std::lock_guard<std::mutex> g(stateMutex_);
    placed_ = text_.placed();
}

}  // namespace zsr::gpu

// ---- Snapshot (Task 13) ------------------------------------------------------------------------------------------


namespace zsr::gpu {

struct Renderer::SnapshotJob {
    std::wstring path;
    std::mutex m;
    std::condition_variable cv;
    bool done = false, started = false, cancelled = false;
    zsr_status status = ZSR_OK;
    std::string err;
    // The first completion wins; later ones (a stop racing the render thread) are ignored.
    void finish(zsr_status s, std::string e) {
        std::lock_guard<std::mutex> g(m);
        if (done) return;
        done = true;
        status = s;
        err = std::move(e);
        cv.notify_all();
    }
};

void Renderer::failQueuedSnapshots(zsr_status status, const char* msg, bool stopAccepting) {
    std::deque<std::shared_ptr<SnapshotJob>> jobs;
    {
        std::lock_guard<std::mutex> g(stateMutex_);
        jobs.swap(snapJobs_);
        snapQueued_ = false;
        if (stopAccepting) snapAccepting_ = false;
    }
    for (const auto& j : jobs) j->finish(status, msg);
}

void Renderer::serviceSnapshots() {
    for (;;) {
        std::shared_ptr<SnapshotJob> job;
        {
            std::lock_guard<std::mutex> g(stateMutex_);
            if (snapJobs_.empty()) {
                snapQueued_ = false;
                return;
            }
            job = std::move(snapJobs_.front());
            snapJobs_.pop_front();
        }
        {
            std::lock_guard<std::mutex> g(job->m);
            if (job->done || job->cancelled) continue;  // the caller timed out or the job was failed
            job->started = true;
        }
        std::string err;
        zsr_status st = ZSR_ERR_INTERNAL;
        try {
            st = runSnapshot(job->path, qpcNowNs(), err, [&job] {
                std::lock_guard<std::mutex> g(job->m);
                return !job->cancelled && !job->done;
            });
        } catch (const std::bad_alloc&) {
            err = "zsr_snapshot_png: out of memory";
        } catch (...) {
            err = "zsr_snapshot_png: internal error";
        }
        job->finish(st, std::move(err));
        // runSnapshot drew into the backbuffer without presenting: draw the live frame again.
        std::lock_guard<std::mutex> g(stateMutex_);
        markDirty();
    }
}

zsr_status Renderer::runSnapshot(const std::wstring& path, int64_t nowNs, std::string& err,
                                const std::function<bool()>& wanted) {
    if (deviceLost_) {
        err = "zsr_snapshot_png: the device was lost; call zsr_recover";
        return ZSR_ERR_DEVICE_LOST;
    }
    if (!target_ || !rtv_ || framesRendered_.load() == 0 || cur_.w <= 0 || cur_.h <= 0) {
        err = "zsr_snapshot_png: no frame rendered yet";
        return ZSR_ERR_STATE;
    }
    if (!text_.ready()) {
        err = "zsr_snapshot_png: the text layer is unavailable";
        return ZSR_ERR_INTERNAL;
    }
    if (clampTargetDim(cur_.w) != target_->width() || clampTargetDim(cur_.h) != target_->height() ||
        cur_.scale != target_->scale()) {
        err = "zsr_snapshot_png: a resize is in progress; try again";
        return ZSR_ERR_STATE;
    }
    // The current frame again, at the frame's now_ns, but without the crosshair, hover card and readout (R5).
    PlacedRects savedPlaced;
    {
        std::lock_guard<std::mutex> g(stateMutex_);
        savedPlaced = placed_;
    }
    snapshotMode_ = true;
    draw(nowNs);
    snapshotMode_ = false;
    {
        std::lock_guard<std::mutex> g(stateMutex_);
        placed_ = std::move(savedPlaced);
    }
    if (textLost_) {
        markLost();
        err = "zsr_snapshot_png: the device was lost; call zsr_recover";
        return ZSR_ERR_DEVICE_LOST;
    }

    // Axes content from the frame just drawn (the same ticks as the live frame's text layer).
    SnapshotContent sc;
    sc.dpiScale = cur_.scale;
    const View view = displayView();
    const double center = displayCenterHz();
    const float w = layout_.freqAxis.w;
    if (view.spanHz > 0 && bandSpanHz() > 0 && w >= 1.0f) {
        sc.lowHz = center + view.offsetHz - view.spanHz / 2;
        sc.spanHz = view.spanHz;
        sc.freqTicks = frequencyTicks(sc.lowHz, sc.lowHz + view.spanHz, w, 90.0 * cur_.scale);
    }
    for (size_t i = 0; i < compositeIn_.tickRowsY.size() && i < tickLabelTs_.size(); ++i) {
        std::string label = localTimeLabel(tickLabelTs_[i]);
        if (!label.empty()) sc.timeLabels.emplace_back(compositeIn_.tickRowsY[i], std::move(label));
    }
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char when[32];
    std::snprintf(when, sizeof when, "%04u-%02u-%02u %02u:%02u:%02u", static_cast<unsigned>(st.wYear),
                  static_cast<unsigned>(st.wMonth), static_cast<unsigned>(st.wDay), static_cast<unsigned>(st.wHour),
                  static_cast<unsigned>(st.wMinute), static_cast<unsigned>(st.wSecond));
    sc.header = "ZeeSDR \u00B7 " + formatChipFrequency(center + view.offsetHz) + " \u00B7 " + when;

    std::vector<uint8_t> bgra;
    int iw = 0, ih = 0;
    const HRESULT hr = composeSnapshot(gpu_, text_, target_->backbuffer(), sc, bgra, iw, ih);
    gpu_.ctx->ClearState();  // D2D shares the immediate context
    if (FAILED(hr)) {
        if (isDeviceLoss(hr) || hr == D2DERR_RECREATE_TARGET) {
            markLost();
            err = "zsr_snapshot_png: the device was lost; call zsr_recover";
            return ZSR_ERR_DEVICE_LOST;
        }
        err = hrText("zsr_snapshot_png: composing the image", hr);
        return ZSR_ERR_INTERNAL;
    }
    return writePngAtomic(path, bgra, iw, ih, err, wanted);
}

zsr_status Renderer::snapshotPng(const char* pathUtf8, std::string& err) {
    if (inCallback()) {
        err = "zsr_snapshot_png: not allowed from the renderer callback";
        return ZSR_ERR_STATE;
    }
    std::wstring path;
    if (const zsr_status s = snapshotPathToWide(pathUtf8, path, err); s != ZSR_OK) return s;
    if (offscreen()) {
        // No render thread: synchronously on the caller, at the last frame's now_ns. (One thread at a time, as for
        // zsr_render_frame and zsr_read_pixels: the offscreen lock refuses a concurrent call.)
        std::unique_lock<std::recursive_mutex> busy(offscreenMutex_, std::try_to_lock);
        if (!busy.owns_lock()) {
            err = std::string("zsr_snapshot_png") + kOffscreenBusy;
            return ZSR_ERR_STATE;
        }
        if (deviceLost_) {
            err = "zsr_snapshot_png: the device was lost; call zsr_recover";
            return ZSR_ERR_DEVICE_LOST;
        }
        if (!haveFrame_) {
            err = "zsr_snapshot_png: no frame rendered yet";
            return ZSR_ERR_STATE;
        }
        return runSnapshot(path, lastNowNs_, err);
    }
    auto job = std::make_shared<SnapshotJob>();
    job->path = std::move(path);
    {
        std::lock_guard<std::mutex> g(stateMutex_);
        if (deviceLost_) {
            err = "zsr_snapshot_png: the device was lost; call zsr_recover";
            return ZSR_ERR_DEVICE_LOST;
        }
        if (!snapAccepting_) {
            err = "zsr_snapshot_png: the renderer is not running";
            return ZSR_ERR_STATE;
        }
        snapJobs_.push_back(job);
        snapQueued_ = true;
        // Under the lock: a concurrent zsr_destroy (shutdown takes stateMutex_ in failQueuedSnapshots before the handle
        // is closed) cannot close snapEvent_ between the push and this call.
        SetEvent(snapEvent_);
    }
    // From here on only `job` and the caller's own storage are touched: the renderer may be destroyed while we wait
    // (the destroy completes the job with an error).
    std::unique_lock<std::mutex> lk(job->m);
    if (!job->cv.wait_for(lk, std::chrono::milliseconds(kSnapshotWaitMs), [&] { return job->done; })) {
        job->cancelled = true;  // not yet started: the render thread skips it
        err = "zsr_snapshot_png: timed out waiting for the render thread";
        return ZSR_ERR_INTERNAL;
    }
    err = job->err;
    return job->status;
}

}  // namespace zsr::gpu
