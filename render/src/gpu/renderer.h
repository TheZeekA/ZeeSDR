// SPDX-License-Identifier: GPL-3.0-or-later
// gpu::Renderer: owns the device, the target, the render thread (none offscreen), the pending-state latch, the FFT
// ring reader and the host callback. Every zsr_* function maps to one public method (src/abi/render_abi.cpp).
#pragma once
#include <windows.h>

#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/auto_levels.h"
#include "core/host_data.h"
#include "core/interaction.h"
#include "core/layout.h"
#include "core/ring_reader.h"
#include "core/view.h"
#include "gpu/constants.h"
#include "gpu/device.h"
#include "gpu/gpu_timer.h"
#include "gpu/history.h"
#include "gpu/target.h"
#include "gpu/text_layer.h"
#include "gpu/post_pass.h"
#include "gpu/spectrum_pass.h"
#include "gpu/waterfall_pass.h"
#include "zeesdr_render.h"

namespace zsr::gpu {

struct RenderOptions {
    bool drawText = true;          // false for goldens (P18)
    bool drawHandles = true;       // false skips the VFO bandwidth handles (Overlay.LockedVfoHasNoHandles)
    bool forcePostFallback = false;  // true draws as if the post targets were unavailable (no overlays, opaque)
};

// The documented defaults of zsr_display_defaults.
zsr_display_settings defaultDisplaySettings();

class Renderer {
public:
    // desc is validated by the caller (render_abi.cpp) except for the target itself. On failure returns the status
    // and sets err; `out` stays empty.
    static zsr_status create(const zsr_create_desc& desc, std::unique_ptr<Renderer>& out, std::string& err);
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    // Stops the render thread (waits up to kThreadStopTimeoutMs, including an in-flight callback) and disables the
    // callback. Returns false if the thread didn't stop; the object must then be leaked, not destroyed.
    bool shutdown();
    // True while this renderer's callback runs on the calling thread.
    bool inCallback() const;
    bool offscreen() const { return kind_ == ZSR_TARGET_OFFSCREEN; }
    // True on the thread that called zsr_create (zsr_recover and zsr_destroy run there only).
    bool onCreatorThread() const { return GetCurrentThreadId() == creatorThread_; }

    zsr_status resize(int32_t w, int32_t h, float scale, std::string& err);
    zsr_status setVisible(bool visible);
    zsr_status recover(std::string& err);
    zsr_status renderFrame(int64_t nowNs, std::string& err);
    zsr_status readPixels(uint8_t* bgra, size_t cap, size_t* needed, int32_t* w, int32_t* h, std::string& err);
    zsr_status attachRing(const zse_fft_ring* ring, std::string& err);
    zsr_status setCenterFrequency(double hz, bool locked, std::string& err);
    zsr_status setSampleRate(double hz, std::string& err);
    zsr_status setView(double offsetHz, double spanHz, bool animate, std::string& err);
    void getStats(zsr_stats& out) const;  // writes the v1 fields only (struct_size is left alone)
    zsr_status setDisplay(const zsr_display_settings* s, std::string& err);
    int32_t paletteCount() const;
    bool paletteName(int32_t index, std::string& out) const;
    zsr_status importPalette(const char* json, int32_t& outIndex, std::string& err);
    // Host data (Task 10). Untrusted JSON through the core/host_data.h parsers and their limits: ZSR_ERR_PARSE on any
    // error, with the previous state unchanged. Kept across zsr_recover and zsr_resize (CPU state).
    zsr_status setVfosJson(const char* json, std::string& err);
    zsr_status applyVfoEventJson(const char* json, std::string& err);
    // ZSR_ERR_INVALID_ARG for a label over 32 bytes or invalid UTF-8; ZSR_ERR_NOT_FOUND for an unknown VFO name.
    zsr_status setVfoLabel(const char* vfo, const char* label, std::string& err);
    // ABI v3: ZSR_WHEEL_TUNE or ZSR_WHEEL_ZOOM (validated by the ABI); any thread, applied to the next wheel event
    void setWheelMode(int mode) { wheelMode_.store(mode); }
    // ABI v3, additive (owner bug beta.5): the wheel step in Hz, 0 = off (validated by the ABI); any thread
    void setWheelStep(double hz) { wheelStepHz_.store(hz); }
    zsr_status setBookmarksJson(const char* json, std::string& err);
    zsr_status setBandPlanJson(const char* json, std::string& err);
    // Input and the cursor readout (Task 11). `e` is validated by render_abi.cpp; queued (bounded, oldest MOVE dropped) and
    // consumed at the start of the next frame by Interaction (Task 12); MOVE/LEAVE also drive the readout cursor.
    void pointer(const zsr_pointer_event& e);
    // Task 12: validated by render_abi.cpp; queued with the pointer events (consecutive manipulations are merged).
    void manipulation(float scale, float dx, float cx, float cy);
    void key(int32_t vk, bool down, uint32_t mods);
    // The readout of the last rendered frame (v1 fields only; struct_size is left alone).
    void cursorReadout(zsr_cursor_readout& out) const;

    // Task 13: the PNG snapshot (zsr_snapshot_png). ZSR_ERR_INVALID_ARG for a bad path, ZSR_ERR_STATE from the callback,
    // before the first frame (offscreen) or when the renderer goes away while a request is pending, ZSR_ERR_IO for a
    // WIC or file failure. Offscreen: synchronous on the caller at the last frame's now_ns. HWND/panel: handed to the
    // render thread; the caller waits up to kSnapshotWaitMs (ZSR_ERR_INTERNAL on timeout).
    zsr_status snapshotPng(const char* pathUtf8, std::string& err);

    // ---- Test seams ----
    void setOptions(const RenderOptions& o);
    RenderOptions options() const;
    // The next render iteration behaves as if Present/ResizeBuffers returned DXGI_ERROR_DEVICE_REMOVED.
    void debugSimulateDeviceLoss();
    // (TextEndDraw: the next TextLayer EndDraw result.)
    // Fault injection: the next resize / present / offscreen readback returns hr instead of the real result.
    enum class FailPoint { Resize, Present, Readback, TextEndDraw };
    void debugFailNext(FailPoint p, HRESULT hr);
    // Queues `copies` copies of q for delivery through the callback in one batch (next render iteration).
    void debugPostRequest(const zsr_request& q, int copies = 1);
    // How long shutdown()/recover() wait for the render thread (default kThreadStopTimeoutMs).
    void debugSetStopTimeoutMs(uint32_t ms);
    // The next startThread() throws std::system_error, as std::thread does when no thread can be created.
    void debugFailNextThreadStart();
    Layout currentLayout() const;  // computeLayout for the latched size, split and band strip
    // Sets only display.reduction (the other display fields keep their values).
    void setReduction(int reduction);
    // The history, for inspection by tests on the rendering thread (offscreen: the zsr_render_frame caller).
    const History& history() const { return history_; }
    // The spectrum pass, for inspection by tests on the rendering thread.
    const SpectrumPass& spectrum() const { return spectrum_; }
    // R15: a copy of the latched display settings (the last successful zsr_set_display).
    zsr_display_settings displaySettings() const;
    // The latched VFO list (labels included).
    std::vector<VfoInfo> vfos() const;
    // R14: Present sync interval for the latched max_fps and the refresh rate (DWM, 60 Hz when unavailable).
    int presentInterval() const;
    // The sync interval step() last passed to present() (0 before the first frame).
    int debugLastPresentInterval() const { return lastPresentInterval_.load(); }
    // Replaces the DWM refresh rate (0 = query DWM again).
    void debugSetRefreshHz(double hz);
    // The text layer (font families), for inspection by tests.
    const TextLayer& text() const { return text_; }
    // The rects the text layer placed in the last rendered frame (a copy, under the state lock).
    PlacedRects placedRects() const;
    // Messages of severity ERROR or CORRUPTION stored in the device's ID3D11InfoQueue (debug layer); 0 without it.
    uint64_t debugD3DErrorCount() const;
    // Task 14: the mean of the last 240 collected frames per pass, in pass order (ingest, waterfall, spectrum, post, text).
    std::vector<std::pair<std::string, float>> debugPassMeansMs() const;
    // The adapter description (UTF-8) of the current device; empty before creation.
    std::string debugAdapterName() const;
    // Frames in the GPU timing window (0 right after the device was (re)created, at most 240).
    size_t debugCollectedFrames() const;

private:
    Renderer() = default;

    // State latched by every setter under stateMutex_ and copied once per iteration by the rendering thread.
    struct State {
        int w = 0, h = 0;
        float scale = 1.0f;
        bool visible = true;
        RenderOptions opts;
        View view{0, 0};
        bool viewSet = false;
        uint64_t viewSeq = 0;      // incremented by every zsr_set_view (Task 12 hands it to Interaction once)
        bool viewAnimate = false;  // of the last zsr_set_view
        double centerHz = 0;
        bool centerSet = false, centerLocked = false;
        double sampleRate = 0;
        bool sampleRateSet = false;
        zsr_display_settings display = defaultDisplaySettings();
        uint64_t lutRev = 0;  // incremented whenever display.palette changes
        // Host data (Task 10): immutable snapshots, so the per-iteration copy into cur_ is cheap. null = empty.
        std::shared_ptr<const std::vector<VfoInfo>> vfos;
        std::shared_ptr<const std::vector<Bookmark>> bookmarks;
        std::shared_ptr<const std::vector<BandSegment>> bands;
    };
    enum class Step { Idle, Presented, Occluded, Lost };
    struct StepStats;  // per-step statistics guard (renderer.cpp)

    HRESULT createGpu(std::string& err);  // device + target + views, on the calling thread
    void releaseGpu();
    HRESULT createViews();
    void startThread();
    void threadMain();
    void markDirty();  // under stateMutex_; also wakes the render thread
    // One render iteration on the rendering thread. force: render even when nothing changed (offscreen).
    Step step(bool force, int64_t nowNs);
    // Ingests one FFT frame into the history (P7a centre, FFT size changes: Review Focus 1).
    void ingestFrame(const FrameView& f);
    // P7a: the host-set centre / band span once set, else the latest ingested frame's.
    double displayCenterHz() const;
    double bandSpanHz() const;
    View displayView() const;
    void draw(int64_t nowNs);
    void markLost();
    void deliverRequests();
    void updateAutoLevels(const FrameView& f);
    void resetAutoLevels();
    // The levels the waterfall and the spectrum colour with: auto-levels when on and valid, else the manual ones.
    void activeLevels(float& minDb, float& maxDb) const;
    // Restarts spectrum averaging, peak hold and persistence (history cleared, ring re-attached, device recreated).
    void resetSpectrum();
    // Spectrum per FFT frame (R8): accumulate the frame History just uploaded, then persistence when it is on.
    void spectrumIngest(const FrameView& f);
    // Columns, grid and the spectrum pass into `sp` (nothing at split 0).
    void drawSpectrum(const Rect& sp, const View& view, double centerHz, float minDb, float maxDb);
    static int intervalFor(int32_t maxFps, double refreshHz);
    // The overlay geometry of this iteration (VFOs, band strip, bookmarks, time ticks) into compositeIn_.
    void buildCompositeInputs(const View& view, double centerHz, int64_t nowNs);
    // Task 11/12: the input queued since the last frame -> the cursor state and Interaction (host view, VFO and split
    // changes first, then the events, then tick()); requests go to outbox_ and displayed VFOs into cur_.vfos.
    bool runInteraction(int64_t nowNs);  // true when anything was consumed or moves
    // The InputContext for Interaction from cur_, the host VFO list and the latest placed rects.
    InputContext inputContext() const;
    // The cursor readout of this frame (region, Hz, dB, age) from the no-wait readbacks of what is drawn: the spectrum
    // column and the waterfall texels the shader combines. Published to readout_.
    void updateReadout(const View& view, double centerHz, int64_t nowNs);
    // The text layer frame of this iteration (after buildCompositeInputs), drawn on the backbuffer.
    void drawTextLayer(const View& view, double centerHz, float minDb, float maxDb);
    // Local "HH:MM:SS" of a QPC-based ns timestamp (QPC mapped to the system time at creation).
    std::string localTimeLabel(int64_t tsNs) const;

    // ---- Snapshot (Task 13) ----
    struct SnapshotJob;
    // Rendering thread (offscreen: the caller): redraws the current frame at nowNs without crosshair / hover card,
    // composes the image from it and writes `path`. Restores the placed rects; the live frame is redrawn by the next
    // iteration (HWND).
    zsr_status runSnapshot(const std::wstring& path, int64_t nowNs, std::string& err,
                          const std::function<bool()>& wanted = {});
    // Rendering thread: runs every queued job.
    void serviceSnapshots();
    // Completes every queued job with (status, msg) and, with stopAccepting, refuses new ones. Any thread.
    void failQueuedSnapshots(zsr_status status, const char* msg, bool stopAccepting);

    // Immutable after create.
    int32_t kind_ = 0;
    DWORD creatorThread_ = 0;  // the zsr_create caller (final review item 3)
    // Offscreen: zsr_render_frame, zsr_read_pixels, zsr_snapshot_png and zsr_recover take it with try_lock and return
    // ZSR_ERR_STATE on contention (final review item 2). Recursive: the callback runs inside zsr_render_frame on the
    // same thread and may call zsr_read_pixels.
    std::recursive_mutex offscreenMutex_;
    HWND hwnd_ = nullptr;
    Microsoft::WRL::ComPtr<IUnknown> panel_;
    int32_t adapter_ = 0;
    bool debugLayer_ = false;
    zsr_callback cb_ = nullptr;  // guarded by cbMutex_ (cleared by shutdown)
    void* user_ = nullptr;

    // Latched state.
    mutable std::mutex stateMutex_;
    std::mutex hostMutex_;  // serialises host-data mutations (held while parsing; never by the rendering thread)
    std::condition_variable presentedCv_;
    State pending_;
    bool pendingDirty_ = true;
    // Palettes (under stateMutex_): 7 built-ins then up to 32 imported ones; entries are append-only.
    std::vector<std::string> paletteNames_;
    std::vector<std::array<uint32_t, 256>> paletteLuts_;
    int32_t importedPalettes_ = 0;
    bool ringChanged_ = false;
    const zse_fft_ring* pendingRing_ = nullptr;
    bool simulateLoss_ = false;
    uint64_t resizeSeq_ = 0;           // incremented by every zsr_resize
    uint64_t presentedResizeSeq_ = 0;  // the resize seq of the last presented frame

    // Rendering thread only (the render thread, or the zsr_render_frame caller offscreen; zsr_recover while the
    // thread is stopped).
    State cur_;
    RingReader reader_;
    uint64_t appliedResizeSeq_ = 0;
    bool lossNotified_ = false;
    std::vector<zsr_request> outbox_;
    DeviceBundle gpu_;
    std::unique_ptr<Target> target_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv_;
    History history_;
    WaterfallPass waterfallPass_;
    SpectrumPass spectrum_;
    PostPass post_;
    CompositeInputs compositeIn_;      // reused every frame
    Layout layout_{};                 // of the current iteration's latched size (set before frames are ingested)
    int64_t spectrumLastTsNs_ = 0;    // timestamp of the last accumulated frame (peak-hold dt)
    bool spectrumHaveTs_ = false;
    bool persistenceOn_ = false;      // ZSR_FEAT_PERSISTENCE in the last iteration (turning it on starts clean)
    std::vector<float> gridX_, gridY_;  // spectrum grid line positions, reused every frame (M6)
    std::vector<Tick> gridTicks_;       // the ticks they come from, reused
    TextFrame textFrame_;               // the text layer input of the iteration, reused every frame
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> lut_;  // the selected palette
    double frameCenterHz_ = 0, frameSpanHz_ = 0;  // of the latest ingested frame (P7a fallback)
    bool generationSeen_ = false;  // the current ring's generation change has already cleared the history
    int appliedReduction_ = kReducePeak;
    uint64_t appliedLutRev_ = 0;
    std::atomic<int> lastPresentInterval_{0};
    AutoLevels autoLevels_;
    bool appliedAutoLevels_ = false;
    int64_t autoLastTsNs_ = 0;
    bool autoHaveTs_ = false;
    std::atomic<double> refreshOverrideHz_{0.0};
    mutable std::atomic<double> refreshCacheHz_{0.0};
    mutable std::atomic<int64_t> refreshCacheNs_{0};
    double refreshHz() const;
    uint32_t historyRowsWanted_ = 2048;  // P6, from the current layout
    // Task 11: text, cursor and readout. The text layer lives with the device (rendering thread).
    TextLayer text_;
    bool textLost_ = false;          // EndDraw reported a lost target/device this iteration
    bool textErrorLogged_ = false;
    std::vector<int64_t> tickLabelTs_;  // time-tick label timestamps, parallel to compositeIn_.tickRowsY
    bool cursorIn_ = false;
    float cursorX_ = 0, cursorY_ = 0;
    // Readouts read back what is drawn (fix round 1), one frame later, and keep the last completed value while a new
    // readback is in flight. Waterfall: the texels the shader combines at its pyramid level.
    struct WfCombine {
        bool lerp = false;  // below one column per pixel: level 0 interpolated (t between the 2 texels)
        float t = 0;
        int reduction = 0;  // the reduction active when the readback was issued
    };
    History::TexelKey wfDone_{};       // key of the last completed waterfall readback
    float wfTexels_[History::kMaxReadTexels] = {};
    WfCombine wfDoneCombine_{}, wfPendingCombine_{};
    bool wfHave_ = false;
    // Spectrum: the drawn column (float4 max, min, mean, peakMax).
    uint32_t spDoneCol_ = 0;
    uint64_t spDoneSerial_ = 0;
    std::array<float, 4> spDone_{};
    bool spHave_ = false;
    bool readoutNeedsFrame_ = false;  // a readout readback is in flight: render once more to collect it
    // Input queued by zsr_pointer / zsr_manipulation / zsr_key (Task 12).
    struct InputEvent {
        enum class Kind : uint8_t { Pointer, Manipulation, Key } kind = Kind::Pointer;
        zsr_pointer_event p{};
        float scale = 1, dx = 0, cx = 0, cy = 0;
        int32_t vk = 0;
        bool down = false;
        uint32_t mods = 0;
    };
    void pushInput(const InputEvent& e);  // under stateMutex_: bounded, drops the oldest MOVE first
    std::deque<InputEvent> inputEvents_;  // taken from inputQueue_ at the start of the iteration
    Interaction interaction_;
    uint64_t appliedViewSeq_ = 0;
    std::shared_ptr<const std::vector<VfoInfo>> hostVfos_;  // the host list Interaction last saw
    bool hostVfosSeen_ = false;
    std::vector<Request> requests_;  // reused every iteration
    double doubleClickSec_ = 0.5;    // GetDoubleClickTime
    double doubleClickPx_ = 4;       // SM_CXDOUBLECLK (scaled by the dpi scale per frame)
    int64_t timeBaseQpcNs_ = 0;   // QPC ns ...
    uint64_t timeBaseFt_ = 0;     // ... and the system time (FILETIME, 100 ns) at creation
    // Snapshot handoff (HWND/panel). Jobs and snapAccepting_ are under stateMutex_; snapEvent_ wakes the render thread
    // in every wait state without starting a frame (auto-reset).
    std::deque<std::shared_ptr<SnapshotJob>> snapJobs_;
    bool snapAccepting_ = false;
    std::atomic<bool> snapQueued_{false};
    HANDLE snapEvent_ = nullptr;
    bool snapshotMode_ = false;   // rendering thread: draw() omits the crosshair, hover card and readout readbacks
    int64_t lastNowNs_ = 0;       // now_ns of the last drawn frame (rendering thread)
    std::vector<uint8_t> lastFrame_;  // offscreen readback of the last frame
    int lastW_ = 0, lastH_ = 0;
    bool haveFrame_ = false;

    std::atomic<bool> deviceLost_{false};
    std::atomic<bool> warp_{false};
    std::atomic<int> wheelMode_{ZSR_WHEEL_TUNE};  // ABI v3 (zsr_set_wheel_mode)
    std::atomic<double> wheelStepHz_{0};          // zsr_set_wheel_step
    std::string adapterName_;  // set by createGpu on the creating thread, read after create
    std::atomic<uint64_t> framesRendered_{0}, ingested_{0}, dropped_{0};
    std::atomic<uint32_t> historyWidth_{0}, historyRows_{0};

    // ---- Statistics (Task 14) ----
    static constexpr size_t kStatWindow = 240;  // frames in the GPU and frame-interval percentiles
    static constexpr size_t kPresentSamples = 128;
    struct GpuFrame {
        float total = 0;
        float pass[GpuTimer::kMaxMarks] = {};
    };
    // Rendering thread: collects every finished timer frame and samples the CPU time; called at the end of each step.
    void finishStats();
    // Rendering thread: one frame was presented (or read back) at nowQpcNs: the interval and the DXGI statistics.
    void recordPresent(int64_t nowQpcNs);
    void sampleThreadCpu(int64_t nowQpcNs);
    GpuTimer timer_;  // rendering thread
    std::vector<std::pair<const char*, float>> timerPasses_;  // reused by finishStats
    int64_t lastPresentQpcNs_ = 0;
    int64_t lastPresentSampleNs_ = 0;
    // CPU load window (rendering thread): thread cycles and TSC at its start.
    DWORD cpuThreadId_ = 0;
    uint64_t cpuCycles0_ = 0, cpuTsc0_ = 0;
    int64_t cpuQpc0_ = 0;
    std::atomic<float> cpuPct_{-1.0f};
    mutable std::mutex statsMutex_;  // guards the rings below (written by the rendering thread, read by zsr_get_stats)
    std::array<GpuFrame, kStatWindow> gpuFrames_{};
    const char* passNames_[GpuTimer::kMaxMarks] = {};
    int passCount_ = 0;
    size_t gpuCount_ = 0, gpuNext_ = 0;
    float gpuLast_ = -1.0f;
    std::array<float, kStatWindow> intervals_{};
    size_t intervalCount_ = 0, intervalNext_ = 0;
    struct PresentSample {
        int64_t qpcNs;
        uint32_t present, refresh;
    };
    std::array<PresentSample, kPresentSamples> presentSamples_{};
    size_t presentSampleCount_ = 0, presentSampleNext_ = 0;
    bool presentStatsFailed_ = false;

    // Test seams (fix round 1).
    std::atomic<HRESULT> failResize_{S_OK}, failPresent_{S_OK}, failReadback_{S_OK}, failTextDraw_{S_OK};
    std::vector<zsr_request> postedRequests_;  // under stateMutex_
    std::deque<InputEvent> inputQueue_;  // under stateMutex_, bounded (kMaxQueuedPointerEvents)
    zsr_cursor_readout readout_{};                // under stateMutex_
    PlacedRects placed_;                          // under stateMutex_
    std::atomic<uint32_t> stopTimeoutMs_{kThreadStopTimeoutMs};
    std::atomic<bool> failThreadStart_{false};
    std::atomic<bool> abandoned_{false};  // the render thread didn't stop in time: never call back again
    bool resizeErrorLogged_ = false;       // rendering thread only

    std::mutex cbMutex_;
    std::thread thread_;
    HANDLE wakeEvent_ = nullptr;  // auto-reset
    HANDLE stopEvent_ = nullptr;  // manual-reset
};

}  // namespace zsr::gpu

namespace zsr {
// Test seam: the renderer behind an ABI handle (defined in render_abi.cpp). nullptr for nullptr.
gpu::Renderer* internalRenderer(zsr_renderer* r);
}  // namespace zsr
