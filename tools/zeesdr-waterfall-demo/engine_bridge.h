// SPDX-License-Identifier: GPL-3.0-or-later
// EngineBridge: the glue between the engine (zse_*) and the renderer (zsr_*) in the waterfall demo.
//   - Engine events arrive on the engine dispatcher thread and are forwarded to the renderer there (zsr_* setters only
//     latch state under a short lock, so they never block the dispatcher).
//   - Renderer requests (view, tune, VFO offset/bandwidth) are copied and handed to ONE worker thread, because zse_*
//     calls can block for seconds. VIEW requests are coalesced: only the latest pending one is kept.
//   - Every zse_* call the demo makes runs on that worker (start-up included), except that stop() calls zse_stop and
//     zse_shutdown itself, on the UI thread, once the worker has joined and the message loop has ended.
#pragma once
#include <zeesdr/abi/zeesdr_engine.h>
#include <zeesdr_render.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

// Command-line options (main.cpp parses them). Strings are UTF-8.
struct DemoOptions {
    std::string source;        // --source NAME
    std::string file;          // --file PATH
    bool synth = false;        // --synth
    bool haveFreq = false;     // --freq HZ
    double freqHz = 0;
    std::string configDir;     // --config DIR (default %LOCALAPPDATA%\ZeeSDR\demo)
    bool configExplicit = false;
    std::string modulesDir;    // --modules DIR (default <exe dir>\modules)
    std::string adapter = "default";  // --adapter warp|default|N
    std::string bandPlan;      // --bandplan PATH (default <exe dir>\data\sample_bandplan.json)
    std::string bookmarks;     // --bookmarks PATH (default <exe dir>\data\sample_bookmarks.json)
    bool bandPlanExplicit = false, bookmarksExplicit = false;  // explicit files must load; the defaults are optional
    std::string paletteJson;   // --palette-json PATH
    int maxFps = 0;            // --max-fps N
    bool stats = false;        // --stats
    bool offscreen = false;    // --offscreen
    bool selfTest = false;     // --self-test SECONDS
    double selfTestSec = 0;
};

class EngineBridge {
public:
    // Registers zse_set_event_callback BEFORE zse_init (header contract: events emitted while no callback is set are
    // dropped) and starts the worker thread.
    explicit EngineBridge(zsr_renderer* r);
    ~EngineBridge();  // calls stop()
    EngineBridge(const EngineBridge&) = delete;
    EngineBridge& operator=(const EngineBridge&) = delete;

    // On the worker: (self-test) delete the engine's own config files, zse_init, pick and select the source,
    // write/point at the synthetic IQ file, --freq, the initial reads (FFT ring, VFOs, view, centre, VFO modes),
    // zse_start. false with a message on any failure. Waits at most 120 s (40 s with --self-test, so start-up plus
    // the self-test fit inside the CTest TIMEOUT); on that timeout a zse_* call is stuck, so it prints the step and
    // terminates the process (exit 3 with --self-test, else 4): nothing can be shut down cleanly past a stuck call.
    bool start(const DemoOptions& o, std::string& err);
    // From the renderer callback (render thread): copies the request and posts it to the worker. Never blocks.
    // Handles VIEW (coalesced), TUNE, VFO_OFFSET and VFO_BANDWIDTH; other kinds are the window's business.
    void onRendererRequest(const zsr_request& req);
    // Stops forwarding renderer requests; the worker finishes its job, runs zse_stop + zse_shutdown (on the thread that
    // ran zse_init) and exits (bounded wait), then the event callback is cleared. Idempotent. Call before zsr_destroy.
    void stop();

    struct Status {
        std::string source;
        double centerHz = 0;
        bool running = false;
        bool deviceLost = false;
    };
    Status status() const;

    // Posts arbitrary work (snapshot, start/stop toggle, self-test moves) to the worker. Ignored after stop().
    void post(std::function<void()> job);

    // ---- State mirrored from the engine (for the self-test and the x of a frequency) ----
    struct VfoInfo {
        double offsetHz = 0, bandwidthHz = 0, snapInterval = 0;
        bool selected = false;
    };
    bool vfo(const std::string& name, VfoInfo& out) const;
    // The engine's view window clamped into the band like the renderer does; false while the band is unknown.
    bool viewInBand(double& offsetHz, double& spanHz) const;
    // TUNE requests posted to the worker so far.
    uint64_t tuneRequestsPosted() const;
    // Serial of the last VFO_CHANGED received (0 = none yet).
    uint64_t vfoEventSerial() const;
    // VFO_CHANGED payloads the renderer refused (zsr_apply_vfo_event_json failed); the self-test fails on any.
    uint64_t vfoApplyFailures() const { return vfoApplyFailures_.load(); }
    // true if a VFO_CHANGED for `name` with serial > afterSerial, received when at least minTunes TUNE requests had
    // been posted, carries an offsetHz within tolHz of targetHz.
    bool sawVfoEvent(const std::string& name, uint64_t afterSerial, uint64_t minTunes, double targetHz,
                     double tolHz) const;

private:
    static void engineEventThunk(zse_event_type type, const char* owner, const char* payload, void* user);
    void onEngineEvent(zse_event_type type, const std::string& owner, const std::string& payload);
    void workerLoop();
    void refreshFromEngine();          // worker: FFT ring, VFOs, view, centre, VFO modes
    void attachRing();                 // fft attach + zsr_attach_ring (any thread)
    void noteVfoJson(const std::string& objJson, bool fromEvent);
    void applyLabel(const std::string& vfo, const std::string& modeJson);

    zsr_renderer* r_;

    // Worker queue.
    std::mutex qm_;
    std::condition_variable qcv_;
    std::deque<std::function<void()>> jobs_;
    std::optional<std::pair<double, double>> pendingView_;
    bool quit_ = false;
    bool workerDone_ = false;
    std::thread worker_;

    std::atomic<bool> requestsOpen_{true};
    std::atomic<bool> engineInitialised_{false};
    std::atomic<bool> stopped_{false};
    std::atomic<uint64_t> vfoApplyFailures_{0};
    std::atomic<const char*> stage_{"queued"};  // the start-up step in progress (reported on a timeout)

    // Mirrored engine state.
    mutable std::mutex m_;
    Status status_;
    std::set<std::string> sources_;
    std::map<std::string, VfoInfo> vfos_;
    double viewOffsetHz_ = 0, viewSpanHz_ = 0;
    double bandHz_ = 0;
    uint64_t tunesPosted_ = 0;
    struct VfoEvent {
        std::string name;
        double offsetHz;
        uint64_t serial;
        uint64_t tunesAtReceipt;
    };
    std::deque<VfoEvent> vfoEvents_;   // the most recent 1024
    uint64_t vfoSerial_ = 0;
};

// UTF-8 <-> UTF-16 helpers shared by main.cpp and the bridge.
std::wstring widen(const std::string& s);
std::string narrow(const std::wstring& s);
