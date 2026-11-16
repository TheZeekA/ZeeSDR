// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpu/renderer.h"

#include <avrt.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <span>
#include <system_error>
#include <utility>

#include <dwmapi.h>

#include "core/clock.h"
#include "core/format.h"
#include "core/palette.h"
#include "gpu/constants.h"

namespace zsr::gpu {

namespace {

// The renderer whose callback is running on this thread (re-entry checks, P12).
thread_local const Renderer* tlsCallbackOwner = nullptr;

std::string hrText(const char* what, HRESULT hr) {
    char buf[160];
    std::snprintf(buf, sizeof buf, "%s failed (HRESULT 0x%08lX)", what, static_cast<unsigned long>(hr));
    return buf;
}

}  // namespace

// ---- Creation and teardown --------------------------------------------------------------------------------------

zsr_status Renderer::create(const zsr_create_desc& desc, std::unique_ptr<Renderer>& out, std::string& err) {
    std::unique_ptr<Renderer> r(new Renderer());
    r->kind_ = desc.target_kind;
    r->adapter_ = desc.adapter;
    r->debugLayer_ = (desc.flags & ZSR_CREATE_DEBUG_LAYER) != 0;
    r->cb_ = desc.callback;
    r->user_ = desc.user;
    r->pending_.w = desc.width_px;
    r->pending_.h = desc.height_px;
    r->pending_.scale = desc.dpi_scale;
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
    if (!r->wakeEvent_ || !r->stopEvent_) {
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
    releaseGpu();
    if (wakeEvent_) CloseHandle(wakeEvent_);
    if (stopEvent_) CloseHandle(stopEvent_);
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
    if (SUCCEEDED(hr)) hr = createLutTexture(gpu_.dev.Get(), lutData, lut_);
    if (FAILED(hr)) {
        err = hrText("waterfall/spectrum pass creation", hr);
        releaseGpu();
        return hr;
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
    rtv_.Reset();
    history_.release();
    historyWidth_ = 0;
    historyRows_ = 0;
    waterfallPass_ = WaterfallPass{};
    spectrum_ = SpectrumPass{};  // the settings live in cur_/pending_; createGpu re-inits the pass on the new device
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
    thread_ = std::thread([this] { threadMain(); });
}

bool Renderer::shutdown() {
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
    std::lock_guard<std::mutex> g(cbMutex_);  // waits for an offscreen callback in flight on another thread
    cb_ = nullptr;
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
        DWORD r;
        if (deviceLost_) {
            // Stopped until zsr_recover (which stops this thread) or zsr_destroy: no spinning on a dead device.
            r = WaitForSingleObject(stopEvent_, kWaitableTimeoutMs);
        } else if (presented && waitable) {
            HANDLE hs[2] = {stopEvent_, waitable};
            r = WaitForMultipleObjects(2, hs, FALSE, kWaitableTimeoutMs);
        } else {
            HANDLE hs[2] = {stopEvent_, wakeEvent_};
            r = WaitForMultipleObjects(2, hs, FALSE, kIdleWakeTimeoutMs);
        }
        if (r == WAIT_OBJECT_0) break;
        if (deviceLost_) {
            presented = false;
            continue;
        }
        presented = step(false, qpcNowNs()) == Step::Presented;
        deliverRequests();
    }
    if (av) AvRevertMmThreadCharacteristics(av);
}

void Renderer::markDirty() {
    pendingDirty_ = true;
    SetEvent(wakeEvent_);
}

Renderer::Step Renderer::step(bool force, int64_t nowNs) {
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
    }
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
    layout_ = computeLayout(clampTargetDim(cur_.w), clampTargetDim(cur_.h), cur_.scale, cur_.display.split, bandStrip);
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
    const size_t n = reader_.poll([this](const FrameView& f) { ingestFrame(f); }, kMaxFramesPerPoll);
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
            // ResizeBuffers needs every reference to the buffers released (spike R4).
            rtv_.Reset();
            gpu_.ctx->ClearState();
            gpu_.ctx->Flush();
            HRESULT hr = target_->resize(w, h, cur_.scale);
            if (const HRESULT f = failResize_.exchange(S_OK); f != S_OK) hr = f;
            if (SUCCEEDED(hr)) hr = createViews();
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

    draw(nowNs);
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
    {
        std::lock_guard<std::mutex> g(stateMutex_);
        presentedResizeSeq_ = appliedResizeSeq_;
        if (scrolling) pendingDirty_ = true;
    }
    presentedCv_.notify_all();
    // An occluded present doesn't signal a frame; don't wait on the waitable after it.
    return hr == DXGI_STATUS_OCCLUDED ? Step::Occluded : Step::Presented;
}

void Renderer::draw(int64_t nowNs) {
    ID3D11DeviceContext* ctx = gpu_.ctx.Get();
    ID3D11RenderTargetView* rtv = rtv_.Get();
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    D3D11_VIEWPORT vp{};
    vp.Width = static_cast<float>(target_->width());
    vp.Height = static_cast<float>(target_->height());
    vp.MaxDepth = 1.0f;
    ctx->RSSetViewports(1, &vp);
    ctx->ClearRenderTargetView(rtv, kNightRgba);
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
    drawSpectrum(lay.spectrum, view, center, minDb, maxDb);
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
        for (const Tick& t : frequencyTicks(low, low + view.spanHz, sp.w, 90.0 * cur_.scale))
            gridX_.push_back(static_cast<float>(sp.x + (t.value - low) / view.spanHz * sp.w));
    }
    const DbRange r = spectrumRange(minDb, maxDb);
    for (const Tick& t : dbTicks(r.lo, r.hi, sp.h, 30.0 * cur_.scale))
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
    if (spectrumHaveTs_) dt = std::clamp(static_cast<double>(f.timestampNs - spectrumLastTsNs_) * 1e-9, 0.0, 5.0);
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
    const View v = cur_.viewSet ? cur_.view : View{0, band};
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
    static_cast<void>(animate);  // Task 12 springs to the new view
    if (!std::isfinite(offsetHz) || !std::isfinite(spanHz) || spanHz <= 0) {
        err = "zsr_set_view: offset and span must be finite and span > 0";
        return ZSR_ERR_INVALID_ARG;
    }
    std::lock_guard<std::mutex> g(stateMutex_);
    pending_.view = View{offsetHz, spanHz};
    pending_.viewSet = true;
    markDirty();
    return ZSR_OK;
}

void Renderer::getStats(zsr_stats& out) const {
    out.adapter_is_warp = warp_ ? 1 : 0;
    out.frames_rendered = framesRendered_;
    out.fft_frames_ingested = ingested_;
    out.fft_frames_dropped = dropped_;
    // Timing and presentation statistics arrive in Task 14.
    out.gpu_ms_last = out.gpu_ms_p50 = out.gpu_ms_p95 = out.gpu_ms_p99 = -1.0f;
    out.frame_interval_ms_p50 = out.frame_interval_ms_p99 = -1.0f;
    out.render_thread_cpu_pct = -1.0f;
    out.refresh_hz = -1.0f;
    out.present_count_delta = out.present_refresh_count_delta = -1;
    out.history_width = historyWidth_;
    out.history_rows = historyRows_;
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
    (p == FailPoint::Resize ? failResize_ : p == FailPoint::Present ? failPresent_ : failReadback_) = hr;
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
    if (autoHaveTs_) dt = std::clamp(static_cast<double>(f.timestampNs - autoLastTsNs_) * 1e-9, 0.0, 5.0);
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

void Renderer::debugSetRefreshHz(double hz) { refreshOverrideHz_ = hz; }

}  // namespace zsr::gpu
