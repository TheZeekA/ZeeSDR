// SPDX-License-Identifier: GPL-3.0-or-later
// Headless engine start-up. Config defaults and migration are ported from SDR++ sdrpp_main() (core.cpp at the
// pinned commit); IQ front end set-up and module loading from MainWindow::init() (gui/main_window.cpp), minus
// everything UI-related.
#include <zeesdr/engine.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <cctype>
#include <cmath>
#include <thread>
#include <vector>
#include <core.h>
#include <signal_path/signal_path.h>
#include <utils/flog.h>
#include <zeesdr/config_repair.h>
#include <zeesdr/core_settings.h>
#include <zeesdr/engine_internal.h>
#include <zeesdr/events/event_bus.h>
#include <zeesdr/events/log_forwarder.h>
#include <zeesdr/log_sink.h>
#include <zeesdr/fft/fft_ring.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/telemetry/signal_meter.h>
#include <zeesdr/telemetry/telemetry.h>
#include <zeesdr/tuning/tuner.h>
#include <zeesdr/view/vfo_registry.h>

namespace zeesdr {

using detail::ConfigLock;
using detail::engineRunning;

namespace {

enum class EngineState { Never, Running, Failed, ShutDown };  // Failed: init threw after an irreversible step

// flog warnings/errors -> ZSE_EVT_LOG. The forwarder is leaked: flog can be called during static destruction.
void forwardLog(flog::Type type, const std::string& message) {
    static LogForwarder* fwd = new LogForwarder([](const std::string& level, const std::string& msg, uint64_t suppressed) {
        nlohmann::json p = {{"level", level}, {"message", truncateUtf8(msg, 1024)}, {"suppressed", suppressed}};
        events().emit(ZSE_EVT_LOG, "core", p);
    });
    fwd->onLog(type, message);
}
std::mutex engineMtx;
EngineState engineState = EngineState::Never;

dsp::stream<dsp::complex_t> dummyStream;  // IQ front end input until a source is selected

// IQ front end FFT callbacks -> zeesdr::fftRing(). They run on the front end's FFT thread; IQFrontEnd::handler
// writes exactly its _fftSize floats into a non-null buffer and always calls release (also after a null acquire).
// `bins` mirrors the front end's _fftSize (upstream has no getter). Upstream IQFrontEnd::setFFTSize assigns
// _fftSize *before* its updateFFTPath joins the FFT thread, so a handler between acquire and release could write
// the new size into a frame labelled with the old one. Engine::setFFTSize therefore sets `paused` and then waits
// for `inFlight` == 0 before calling upstream: acquire increments inFlight first and only then checks paused
// (both seq_cst, Dekker-style), so either setFFTSize waits for that handler's release, or the handler sees
// paused and writes nothing. `holding` (FFT thread only; handler threads are serialised by tempStop/tempStart
// joins) records whether release owes an inFlight decrement.
// Frame metadata: center_hz = vfos().viewCenterHz (the engine's view centre, which replaces gui::waterfall's
// centre frequency; kept current by onRetune below), sample_rate = iqFrontEnd.getEffectiveSamplerate() (rate after
// decimation, i.e. the FFT span; a plain double inside upstream IQFrontEnd, read here as upstream's GUI did).
// The frame fields after `holding` are FFT-thread-only too: the frame being written (null if beginWrite refused it)
// and its labels, for the signal meter, which runs in release on the frame just written.
struct FftFeed {
    std::atomic<uint32_t> bins{0};
    std::atomic<bool> paused{false};
    std::atomic<int> inFlight{0};
    bool holding = false;
    float* frame = nullptr;
    uint32_t frameBins = 0;
    double frameSpanHz = 0;
    std::chrono::steady_clock::time_point lastMeter{};
};
FftFeed fftFeed;

// ---- Per-VFO signal meter (telemetry "signalDbfs" / "snrDb", owner = VFO name) ----
// The FFT thread measures every VFO on the frame it just wrote, at most every kMeterInterval, and publishes the values
// rounded to 0.1 (equal values then dedupe in Telemetry). meterMtx is held by the FFT thread for the whole measure +
// publish step and by every path that nulls or clears VFO meters (clearVfoTelemetry, the VFO removal handler), so no
// value can be published after the null that a stop or removal just published. meterActive (guarded by meterMtx) is
// set by Engine::startSource before the source starts and cleared by clearVfoTelemetry. Module DSP threads publish
// their readouts through publishIfStreaming (try-locks meterMtx, publishes only while meterActive).
// Lock order: [module lock, e.g. the radio's telemetryMtx] -> meterMtx -> VfoRegistry lock (list/get, released before
// publishing) / Telemetry lock -> EventBus lock. Nothing that holds one of those ever takes meterMtx (or a module
// lock), meterMtx is never held while a thread is joined, and the FFT thread never takes an API lock (engineMtx,
// apiMutex, sourceMtx, config lock), so the meter cannot block the API and the API never waits on the meter for long.
constexpr auto kMeterInterval = std::chrono::milliseconds(100);
constexpr const char* kSignalKey = "signalDbfs";
constexpr const char* kSnrKey = "snrDb";
std::mutex meterMtx;
bool meterActive = false;
uint64_t vfoMeterSub = 0;  // vfos().onChanged subscription (VFO removal -> clearOwner); 0 = none

double round1(double v) { return std::round(v * 10.0) / 10.0; }

void publishMeters(const float* frame, uint32_t bins, double spanHz) {
    std::lock_guard<std::mutex> lk(meterMtx);
    if (!meterActive) { return; }
    for (const VfoState& v : vfos().list()) {
        float strength = 0, snr = 0;
        nlohmann::json s, n;  // null: cannot be measured (outside the band)
        if (meter::vfoSignalInfo(frame, bins, spanHz, tuning::centerOffsetOf(v), v.bandwidthHz, strength, snr) &&
            std::isfinite(strength) && std::isfinite(snr)) {
            s = round1(strength);
            n = round1(snr);
        }
        telemetry().publish(v.name, kSignalKey, std::move(s));
        telemetry().publish(v.name, kSnrKey, std::move(n));
    }
}

// Stops metering and clears the telemetry of every VFO owner (null, unthrottled, for every key: the engine's meter keys
// and the readouts a module publishes under its VFO's name, such as the radio's squelchOpen/rdsPS). Called on every
// SOURCE_STOPPED (emitSourceStopped, before the event) and after a failed start. Module readouts go through
// publishIfStreaming, which takes meterMtx and checks meterActive, so a late DSP block cannot republish after this.
void clearVfoTelemetry() {
    {
        std::lock_guard<std::mutex> lk(meterMtx);
        meterActive = false;
        for (const VfoState& v : vfos().list()) { telemetry().clearOwner(v.name); }
    }
    // clearOwner queues its nulls in the Telemetry outbox and only delivers them itself if no other thread (the
    // flusher, a module) is delivering at the moment: wait until they are in the event queue, so they precede the
    // caller's SOURCE_STOPPED. Waited for after meterMtx is released; the other deliverer's sink is EventBus::emit,
    // which never blocks (it drops on overflow), so this always ends.
    telemetry().waitDelivered();
}

float* acquireFFTBuffer(void* ctx) {
    auto* feed = static_cast<FftFeed*>(ctx);
    feed->inFlight.fetch_add(1);  // seq_cst: must precede the paused check
    if (feed->paused.load()) {
        feed->inFlight.fetch_sub(1);
        return nullptr;
    }
    feed->holding = true;
    const double centerHz = vfos().viewCenterHz.load(std::memory_order_relaxed);
    feed->frameBins = feed->bins.load();
    feed->frameSpanHz = sigpath::iqFrontEnd.getEffectiveSamplerate();
    feed->frame = fftRing().beginWrite(feed->frameBins, centerHz, feed->frameSpanHz);
    return feed->frame;
}
void releaseFFTBuffer(void* ctx) {
    auto* feed = static_cast<FftFeed*>(ctx);
    if (!feed->holding) { return; }  // acquire saw paused
    fftRing().endWrite();            // no-op if beginWrite refused the frame
    // Meter on the frame just written. Still "in flight": Engine::setFFTSize cannot reallocate the ring meanwhile, and
    // only this thread writes the slot (again 32 frames later). Retired allocations are never freed anyway.
    if (feed->frame != nullptr) {
        const auto now = std::chrono::steady_clock::now();
        if (now - feed->lastMeter >= kMeterInterval) {
            feed->lastMeter = now;
            try {
                publishMeters(feed->frame, feed->frameBins, feed->frameSpanHz);
            }
            catch (const std::exception& e) {
                flog::error("Signal meter failed: {0}", e.what());
            }
            catch (...) {
                flog::error("Signal meter failed");
            }
        }
        feed->frame = nullptr;
    }
    feed->holding = false;
    feed->inFlight.fetch_sub(1);
}

// sourceManager.onRetune -> view centre + ZSE_EVT_FREQUENCY_CHANGED (replaces upstream's
// gui::waterfall.setCenterFrequency in tuning.cpp). Runs on every retune, also one a module starts.
// onRetune carries freq + tuneOffset (the hardware frequency). Frequency offsets are not ported yet, so the
// offset is 0 and this equals the displayed centre; when offsets land, subtract the offset here.
void onRetune(double freq, void*) { detail::setCenterFrequency(freq); }
EventHandler<double> retuneHandler(onRetune, nullptr);
// vfos().onCenterLockChanged -> FREQUENCY_CHANGED {"locked"} (a lock flip without a retune). 0 = not subscribed.
uint64_t centerLockSub = 0;

// Paths: every std::string path inside the engine (config path, core::args["root"], conf["modulesDirectory"], module
// paths) is UTF-8. path::string() would use the ANSI code page and mangle or reject non-ASCII characters.
std::string u8str(const std::filesystem::path& p) {
    std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}
// Empty path if s is not valid UTF-8.
std::filesystem::path fromU8(const std::string& s) {
    try {
        return std::filesystem::path(std::u8string(s.begin(), s.end()));
    }
    catch (const std::exception&) {
        flog::warn("Ignoring path that is not valid UTF-8");
        return {};
    }
}

// ---- Source selection/running state (Engine::selectSource etc.) ----
// SourceManager has no getter for its selection, so it is mirrored here. sourceMtx (recursive) guards the two
// fields and is never held while calling into SourceManager or a source, except in onSourceUnregister (which
// SourceManager calls while removing the source).
std::recursive_mutex sourceMtx;
std::string selectedSourceName;
bool sourceIsRunning = false;
// Device-lost bookkeeping (also guarded by sourceMtx). Every start attempt is a new run: Engine::startSource bumps
// sourceRunId before the start handler runs (sourceStarting while it runs), so a loss reported by a worker the start
// handler spawned is accepted, and a task for an older run can tell that its run has ended.
uint64_t sourceRunId = 0;
bool sourceStarting = false;
uint64_t lostReportedRun = 0;  // run whose loss was already reported (runs start at 1)
// A loss reported while sourceStarting (from inside the start handler, or by a worker it spawned before the start
// returned): its DEVICE_LOST payload, held back until Engine::startSource knows the outcome. Emitted after
// SOURCE_STARTED (and the stop task posted then) if the start succeeded, dropped if it failed.
std::optional<nlohmann::json> pendingLostPayload;

// reportSourceStartFailed() capture, armed only while Engine::startSource runs the source's start handler.
std::mutex startFailMtx;
bool startInProgress = false;
bool startFailed = false;
std::string startFailMessage;

// Every ZSE_EVT_SOURCE_STOPPED goes through here: {} for a stop, {"reason": reason} otherwise ("lost").
// The VFO owners' telemetry is cleared first (P10), so every stop reason (user stop, device lost, unregister,
// shutdown) clears it and the UI sees the nulls before SOURCE_STOPPED.
void emitSourceStopped(const std::string& name, const char* reason = nullptr) {
    clearVfoTelemetry();
    if (reason != nullptr) {
        events().emit(ZSE_EVT_SOURCE_STOPPED, name, nlohmann::json{{"reason", reason}});
    }
    else {
        events().emit(ZSE_EVT_SOURCE_STOPPED, name, "{}");
    }
}

// Sets the visibleWhen context "@source" to selectedSourceName. Called with sourceMtx held, right after every change of
// selectedSourceName, so concurrent selection changes cannot leave a stale value behind. Lock order: sourceMtx ->
// registry lock (a leaf: the registry calls nothing while holding it); onVisibilityChanged then runs with sourceMtx
// held, and its only engine subscriber (engine_abi) just queues an event.
void syncSourceContextLocked() { settings().setContext("@source", selectedSourceName); }

// The selected source is going away: SourceManager deselects it (upstream sources stop in deselect).
void onSourceUnregister(std::string name, void*) {
    bool wasRunning = false;
    {
        std::lock_guard<std::recursive_mutex> lk(sourceMtx);
        if (name != selectedSourceName) { return; }
        wasRunning = sourceIsRunning;
        sourceIsRunning = false;
        selectedSourceName.clear();
        syncSourceContextLocked();
    }
    if (wasRunning) { emitSourceStopped(name); }
}
EventHandler<std::string> sourceUnregisterHandler(onSourceUnregister, nullptr);

}  // namespace

bool publishIfStreaming(const std::function<void()>& fn) {
    std::unique_lock<std::mutex> lk(meterMtx, std::try_to_lock);
    if (!lk.owns_lock() || !meterActive) { return false; }
    fn();
    return true;
}

bool detail::engineRunning() {
    std::lock_guard<std::mutex> lk(engineMtx);
    return engineState == EngineState::Running;
}

namespace {

// ---- Engine task thread ----
// Runs work that must not happen on the thread asking for it: a device-lost report usually comes from the source's
// worker, and the source's stop handler joins that worker. Started by Engine::init, stopped and joined by
// Engine::shutdown BEFORE it takes engineMtx. Each task runs with Engine::apiMutex() held, so it serialises with the
// C ABI. The mutex is taken by polling try_lock every 10 ms until it is acquired or `stop_` is set: zse_shutdown holds
// apiMutex while it calls Engine::shutdown, which then joins this thread. The wait never touches engineMtx (P2).
// Leaked on purpose: a joinable std::thread destroyed at DLL unload (process exit without shutdown) would terminate.
// Phase 3a (ruling B1): tasks carry an owner (postEngineTask / cancelEngineTasks). The task taken from the queue is
// "current" from then until it has run or been dropped: cancel() drops it while it waits for apiMutex, and (unless called
// from the task thread) waits until it is gone, its function destroyed, before returning.
class TaskThread {
public:
    void start() {
        std::lock_guard<std::mutex> jl(joinMtx_);
        {
            std::lock_guard<std::mutex> lk(m_);
            stop_ = false;
        }
        if (!th_.joinable()) { th_ = std::thread([this] { run(); }); }
    }
    void post(std::string owner, std::function<void()> fn) {
        {
            std::lock_guard<std::mutex> lk(m_);
            if (stop_) { return; }
            q_.push_back({std::move(owner), std::move(fn)});
        }
        cv_.notify_all();
    }
    // Drops the pending tasks of `owner` and the taken one if it has not started. Off the task thread it then waits until
    // that owner's taken task is gone (dropped, or run to the end) and its function destroyed, so nothing of the owner's
    // runs or is destroyed after this returns. That wait never needs apiMutex: a taken task that has not started gives
    // up as soon as it sees the cancel flag (the task thread waits for apiMutex on cv_, which this notifies), and a
    // running one already holds apiMutex, which the caller then cannot hold. On the task thread itself (a task
    // cancelling its own owner) it does not wait. The dropped functions are destroyed after m_ is released. "" (the
    // engine's own tasks) is ignored.
    void cancel(const std::string& owner) {
        if (owner.empty()) { return; }
        std::deque<Task> dropped;
        {
            std::unique_lock<std::mutex> lk(m_);
            for (auto it = q_.begin(); it != q_.end();) {
                if (it->owner == owner) {
                    dropped.push_back(std::move(*it));
                    it = q_.erase(it);
                }
                else { ++it; }
            }
            if (hasCurrent_ && currentOwner_ == owner) {
                if (!running_) { currentCancelled_ = true; }
                cv_.notify_all();
                if (std::this_thread::get_id() != taskThreadId_) {
                    // Wait for THIS taken task only (review of Task 10, I5): the owner may post more meanwhile, and the
                    // task thread may take the next one at once; that one is not waited for.
                    const uint64_t waitId = currentId_;
                    cv_.wait(lk, [&] { return !(hasCurrent_ && currentId_ == waitId); });
                }
            }
        }
        dropped.clear();  // outside m_: a destructor may post or cancel
    }
    // Pending and in-wait tasks are dropped (destroyed after m_ is released). Idempotent; safe to call when never
    // started.
    void stopAndJoin() {
        std::lock_guard<std::mutex> jl(joinMtx_);
        {
            std::lock_guard<std::mutex> lk(m_);
            stop_ = true;
        }
        cv_.notify_all();
        if (th_.joinable()) { th_.join(); }
        std::deque<Task> dropped;
        {
            std::lock_guard<std::mutex> lk(m_);
            dropped.swap(q_);
            hasCurrent_ = running_ = false;
        }
        cv_.notify_all();
    }

private:
    struct Task {
        std::string owner;
        std::function<void()> fn;
    };

    void finishCurrent() {
        {
            std::lock_guard<std::mutex> lk(m_);
            hasCurrent_ = running_ = currentCancelled_ = false;
            currentOwner_.clear();
        }
        cv_.notify_all();  // a cancel() waiting for this task
    }

    void run() {
        {
            std::lock_guard<std::mutex> lk(m_);
            taskThreadId_ = std::this_thread::get_id();
        }
        for (;;) {
            std::function<void()> fn;
            {
                std::unique_lock<std::mutex> lk(m_);
                cv_.wait(lk, [&] { return stop_.load() || !q_.empty(); });
                if (stop_) { return; }
                fn = std::move(q_.front().fn);
                currentOwner_ = std::move(q_.front().owner);
                q_.pop_front();
                hasCurrent_ = true;
                currentId_ = ++nextId_;
                currentCancelled_ = false;
            }
            bool locked = false;
            while (!stop_) {
                if (Engine::apiMutex().try_lock()) {
                    locked = true;
                    break;
                }
                // Woken early by cancel() and stopAndJoin()
                std::unique_lock<std::mutex> lk(m_);
                if (cv_.wait_for(lk, std::chrono::milliseconds(10), [&] { return currentCancelled_ || stop_.load(); })) { break; }
            }
            if (!locked) {
                fn = nullptr;  // destroyed before a waiting cancel() returns
                finishCurrent();
                if (stop_) { return; }  // shutdown: the source is stopped there anyway
                continue;               // cancelled while it waited
            }
            std::lock_guard<std::recursive_mutex> api(Engine::apiMutex(), std::adopt_lock);
            {
                // Under m_ with cancel(): it either dropped the task before this point, or it sees running_ and waits
                std::lock_guard<std::mutex> lk(m_);
                if (currentCancelled_) { fn = nullptr; }
                else { running_ = true; }
            }
            if (fn) {
                try {
                    fn();
                }
                catch (const std::exception& e) {
                    flog::error("Engine task failed: {0}", e.what());
                }
                catch (...) {
                    flog::error("Engine task failed");
                }
            }
            fn = nullptr;  // destroy its captures while apiMutex is still held
            finishCurrent();
        }
    }

    std::mutex joinMtx_;  // serialises start/stopAndJoin (std::thread::join from two threads is undefined)
    std::mutex m_;        // guards q_ and the current-task fields; stop_ is written under it so the cv cannot miss it
    std::condition_variable cv_;
    std::deque<Task> q_;
    std::atomic<bool> stop_{false};
    std::thread th_;
    bool hasCurrent_ = false;        // a task was taken from q_ and has not finished or been dropped
    bool running_ = false;           // ... and it is running now
    bool currentCancelled_ = false;  // ... and cancel() dropped it before it started
    std::string currentOwner_;
    uint64_t currentId_ = 0, nextId_ = 0;  // id of the taken task (guarded by m_)
    std::thread::id taskThreadId_;   // set by run() under m_
};
TaskThread& tasks() {
    static TaskThread* t = new TaskThread;
    return *t;
}

// Device-lost task (engine task thread, apiMutex held): stop the source if run `run` of `name` is still the current one.
void handleSourceLost(const std::string& name, uint64_t run) {
    if (!engineRunning()) { return; }
    {
        std::lock_guard<std::recursive_mutex> lk(sourceMtx);
        if (name != selectedSourceName || !sourceIsRunning || sourceRunId != run) {
            flog::info("Source '{0}': device-lost report is stale (stopped or restarted since), ignoring it", name);
            return;
        }
    }
    // Directly, not Engine::stopSource: that one emits a plain SOURCE_STOPPED {}
    sigpath::sourceManager.stop();
    {
        std::lock_guard<std::recursive_mutex> lk(sourceMtx);
        sourceIsRunning = false;
    }
    emitSourceStopped(name, "lost");
}

bool isValidFFTSize(long long s) { return s >= 1024 && s <= 524288 && (s & (s - 1)) == 0; }


// The default instance of each bundled module (defaultConfig's moduleInstances; ensureBundledModules). Decoders are
// bundled with enabledByDefault = false (Phase 4a: a decoder that is off costs nothing).
using config::BundledModule;
const BundledModule kBundledModules[] = {
    {"file_source.dll", "file_source", "File Source", true},
    {"rtl_sdr_source.dll", "rtl_sdr_source", "RTL-SDR Source", true},
    {"radio.dll", "radio", "Radio", true},
    {"audio_sink.dll", "audio_sink", "Audio Sink", true},
    {"rtl_tcp_source.dll", "rtl_tcp_source", "RTL-TCP Source", true},
    {"recorder.dll", "recorder", "Recorder", true},
    {"scanner.dll", "scanner", "Scanner", true},
    {"rigctl_server.dll", "rigctl_server", "Rigctl Server", true},
    {"pager_decoder.dll", "pager_decoder", "Pager Decoder", false},
    {"vor_receiver.dll", "vor_receiver", "VOR Receiver", false},
    {"meteor_demodulator.dll", "meteor_demodulator", "Meteor Decoder", false},
    {"network_sink.dll", "network_sink", "Network Sink", true},
    {"signal_finder.dll", "signal_finder", "Signal Finder", false},
    {"iq_exporter.dll", "iq_exporter", "IQ Exporter", true},
    {"sstv_decoder.dll", "sstv_decoder", "SSTV Decoder", false},
    {"aprs_decoder.dll", "aprs_decoder", "APRS Decoder", false},
    {"satellite_predictor.dll", "satellite_predictor", "Satellite Predictor", false},
};

// Modules whose instances always start off at launch (Phase 4a ruling B2): Engine::init rewrites their "enabled" to
// false, so a decoder left on last time never starts by itself.
const char* const kDecoderModules[] = {"pager_decoder", "meteor_demodulator", "vor_receiver", "sstv_decoder", "aprs_decoder"};

// Config "modules" entries name files case-insensitively (Windows).
bool sameFileName(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) {
               return std::tolower(x) == std::tolower(y);
           });
}

bool ensureBundledModulesImpl(json& conf, const std::vector<BundledModule>& bundled) {
    if (!conf.is_object()) { return false; }
    if (!conf.contains("modules") || !conf["modules"].is_array()) { return false; }  // repair() makes it an array
    if (!conf.contains("moduleInstances") || !conf["moduleInstances"].is_object()) { conf["moduleInstances"] = json::object(); }
    json& modules = conf["modules"];
    json& instances = conf["moduleInstances"];
    bool changed = false;
    for (const BundledModule& b : bundled) {
        const bool listed = std::any_of(modules.begin(), modules.end(), [&](const json& m) {
            return m.is_string() && sameFileName(m.get<std::string>(), b.file);
        });
        if (listed) { continue; }
        modules.push_back(b.file);
        changed = true;
        flog::info("Config: adding the bundled module {0}", b.file);
        const bool hasInstance = std::any_of(instances.begin(), instances.end(), [&](const json& inst) {
            return inst.is_object() && inst.contains("module") && inst["module"].is_string() && inst["module"].get<std::string>() == b.module;
        });
        if (hasInstance) { continue; }
        if (instances.contains(b.instance)) {
            flog::warn("Config: module instance name '{0}' is taken by another module; {1} gets no instance", b.instance, b.module);
            continue;
        }
        instances[b.instance] = {{"module", b.module}, {"enabled", b.enabledByDefault}};
    }
    return changed;
}

std::vector<BundledModule> bundledList() { return std::vector<BundledModule>(std::begin(kBundledModules), std::end(kBundledModules)); }

// Ruling B2: every instance of a decoder module starts off. Returns true if anything changed.
bool decodersStartOffImpl(json& conf) {
    if (!conf.is_object() || !conf.contains("moduleInstances") || !conf["moduleInstances"].is_object()) { return false; }
    bool changed = false;
    for (auto& [name, inst] : conf["moduleInstances"].items()) {
        if (!inst.is_object() || !inst.contains("module") || !inst["module"].is_string()) { continue; }
        const std::string module = inst["module"].get<std::string>();
        const bool decoder = std::any_of(std::begin(kDecoderModules), std::end(kDecoderModules), [&](const char* d) { return module == d; });
        if (!decoder) { continue; }
        if (!inst.contains("enabled") || !inst["enabled"].is_boolean() || inst["enabled"].get<bool>()) {
            inst["enabled"] = false;
            changed = true;
        }
    }
    return changed;
}

json defaultConfigImpl(const std::vector<BundledModule>& bundled) {
    json defConfig;
    defConfig["bandColors"]["amateur"] = "#FF0000FF";
    defConfig["bandColors"]["aviation"] = "#00FF00FF";
    defConfig["bandColors"]["broadcast"] = "#0000FFFF";
    defConfig["bandColors"]["marine"] = "#00FFFFFF";
    defConfig["bandColors"]["military"] = "#FFFF00FF";
    defConfig["bandPlan"] = "General";
    defConfig["bandPlanEnabled"] = true;
    defConfig["bandPlanPos"] = 0;
    defConfig["centerTuning"] = false;
    defConfig["colorMap"] = "Classic";
    defConfig["fftHold"] = false;
    defConfig["fftHoldSpeed"] = 60;
    defConfig["fftSmoothing"] = false;
    defConfig["fftSmoothingSpeed"] = 100;
    defConfig["snrSmoothing"] = false;
    defConfig["snrSmoothingSpeed"] = 20;
    defConfig["fastFFT"] = false;
    defConfig["fftHeight"] = 300;
    defConfig["fftRate"] = 20;
    defConfig["fftSize"] = 65536;
    defConfig["fftWindow"] = 2;
    defConfig["frequency"] = 100000000.0;
    defConfig["fullWaterfallUpdate"] = false;
    defConfig["max"] = 0.0;
    defConfig["maximized"] = false;
    defConfig["fullscreen"] = false;

    // Menu (SDR++ UI layout; kept so configs stay interchangeable with SDR++)
    defConfig["menuElements"] = json::array();
    const char* const menuNames[] = {"Source", "Radio", "Recorder", "Sinks", "Frequency Manager", "VFO Color", "Band Plan", "Display"};
    for (int i = 0; i < 8; i++) {
        defConfig["menuElements"][i]["name"] = menuNames[i];
        defConfig["menuElements"][i]["open"] = true;
    }
    defConfig["menuWidth"] = 300;
    defConfig["min"] = -120.0;

    // Module instances: the bundled modules (kBundledModules)
    for (const BundledModule& b : bundled) { defConfig["moduleInstances"][b.instance] = {{"module", b.module}, {"enabled", b.enabledByDefault}}; }

    defConfig["theme"] = "Dark";
    defConfig["uiScale"] = 1.0f;
    defConfig["uiTier"] = "simple";  // core setting ui.tier: "simple" or "advanced" (validated by initLocked)

    // Module files to load: bare file names inside Engine::init's modulesDir (moduleFileNameProblem)
    defConfig["modules"] = json::array();
    for (const BundledModule& b : bundled) { defConfig["modules"].push_back(b.file); }

    defConfig["offsets"]["SpyVerter"] = 120000000.0;
    defConfig["offsets"]["Ham-It-Up"] = 125000000.0;
    defConfig["offsets"]["MMDS S-band (1998MHz)"] = -1998000000.0;
    defConfig["offsets"]["DK5AV X-Band"] = -6800000000.0;
    defConfig["offsets"]["Ku LNB (9750MHz)"] = -9750000000.0;
    defConfig["offsets"]["Ku LNB (10700MHz)"] = -10700000000.0;

    defConfig["selectedOffset"] = "None";
    defConfig["manualOffset"] = 0.0;
    defConfig["showMenu"] = true;
    defConfig["showWaterfall"] = true;
    defConfig["source"] = "";
    defConfig["decimation"] = 1;
    defConfig["iqCorrection"] = false;
    defConfig["invertIQ"] = false;

    defConfig["streams"]["Radio"]["muted"] = false;
    defConfig["streams"]["Radio"]["sink"] = "Audio";
    defConfig["streams"]["Radio"]["volume"] = 1.0f;

    defConfig["windowSize"]["h"] = 720;
    defConfig["windowSize"]["w"] = 1280;

    defConfig["vfoOffsets"] = json::object();
    defConfig["selectedVfo"] = "";  // ABI v3 zse_select_vfo; "" = the engine's default (the first VFO)
    defConfig["vfoColors"]["Radio"] = "#FFFFFF";
    defConfig["lockMenuOrder"] = false;

    defConfig["modulesDirectory"] = "./modules";
    defConfig["resourcesDirectory"] = "./res";
    return defConfig;
}

// True if v may stand where defConfig has def: same JSON type, or both numbers (int/unsigned/float).
bool sameKind(const json& v, const json& def) {
    if (def.is_number()) { return v.is_number(); }
    return v.type() == def.type();
}

bool isHexColor(const json& v) {
    if (!v.is_string()) { return false; }
    const std::string& s = v.get_ref<const std::string&>();
    if ((s.size() != 7 && s.size() != 9) || s[0] != '#') { return false; }
    return std::all_of(s.begin() + 1, s.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
}

// Same repair/migration steps as sdrpp_main(), plus type checks so a hand-edited or corrupt config can never make a
// later read throw (see config_repair.h).
bool repairConfigImpl(json& conf, const json& defConfig) {
    bool changed = false;
    if (!conf.is_object()) {
        flog::warn("Config is not a JSON object, resetting it to defaults");
        conf = defConfig;
        changed = true;
    }

    // Fix missing elements in config; replace values of the wrong type
    for (auto const& item : defConfig.items()) {
        if (!conf.contains(item.key())) {
            flog::info("Missing key in config {0}, repairing", item.key());
            conf[item.key()] = item.value();
            changed = true;
        }
        else if (!sameKind(conf[item.key()], item.value())) {
            flog::warn("Config key {0} has the wrong type, using the default", item.key());
            conf[item.key()] = item.value();
            changed = true;
        }
    }

    // Remove unused elements
    std::vector<std::string> unused;
    for (auto const& item : conf.items()) {
        if (!defConfig.contains(item.key())) { unused.push_back(item.key()); }
    }
    for (const auto& key : unused) {
        flog::info("Unused key in config {0}, repairing", key);
        conf.erase(key);
        changed = true;
    }

    // Module instances: update upstream's legacy string form, drop entries that cannot name a module
    json instances = json::object();
    for (auto const& item : conf["moduleInstances"].items()) {
        const json& inst = item.value();
        json fixed;
        if (inst.is_string()) {
            fixed = {{"module", inst.get<std::string>()}, {"enabled", true}};
        }
        else if (inst.is_object() && inst.contains("module") && inst["module"].is_string()) {
            fixed = inst;
            if (!fixed.contains("enabled") || !fixed["enabled"].is_boolean()) { fixed["enabled"] = true; }
        }
        else {
            flog::warn("Module instance {0} in config is not valid, removing it", item.key());
            changed = true;
            continue;
        }
        if (fixed != inst) { changed = true; }
        instances[item.key()] = std::move(fixed);
    }
    conf["moduleInstances"] = std::move(instances);

    // Streams: SinkManager indexes into each entry, so each must be an object (it type-checks the fields)
    std::vector<std::string> badStreams;
    for (auto const& item : conf["streams"].items()) {
        if (!item.value().is_object()) { badStreams.push_back(item.key()); }
    }
    for (const auto& key : badStreams) {
        flog::warn("Stream {0} in config is not valid, removing it", key);
        conf["streams"].erase(key);
        changed = true;
    }

    // Colours: each child must be "#RRGGBB" or "#RRGGBBAA"; others are removed, missing default band colours restored
    for (const char* group : {"bandColors", "vfoColors"}) {
        std::vector<std::string> badColors;
        for (auto const& item : conf[group].items()) {
            if (!isHexColor(item.value())) { badColors.push_back(item.key()); }
        }
        for (const auto& key : badColors) {
            flog::warn("Colour {0}.{1} in config is not valid, removing it", group, key);
            conf[group].erase(key);
            changed = true;
        }
    }
    for (auto const& item : defConfig["bandColors"].items()) {
        if (!conf["bandColors"].contains(item.key())) {
            conf["bandColors"][item.key()] = item.value();
            changed = true;
        }
    }
    return changed;
}

// Same list and fallbacks as upstream displaymenu::init: index 0..2 clamped (rectangular, blackman, nuttall).
IQFrontEnd::FFTWindow fftWindowFromConfig(int w) {
    const IQFrontEnd::FFTWindow list[] = {IQFrontEnd::FFTWindow::RECTANGULAR, IQFrontEnd::FFTWindow::BLACKMAN, IQFrontEnd::FFTWindow::NUTTALL};
    return list[std::clamp(w, 0, 2)];
}

// displaymenu offers powers of two from 1024 to 524288; anything else falls back to 65536.
int validFFTSize(const json& v) {
    if (!v.is_number_integer()) { return 65536; }
    long long s = v.get<long long>();
    bool ok = isValidFFTSize(s);
    if (!ok) { flog::warn("Invalid fftSize {0} in config, using 65536", s); }
    return ok ? (int)s : 65536;
}

// displaymenu keeps the FFT rate >= 1; the "fft.rate" setting also caps it at 200.
double validFFTRate(const json& v) {
    if (!v.is_number()) { return 20.0; }
    return std::clamp(v.get<double>(), 1.0, 200.0);
}

int validFFTWindow(const json& v) {
    return v.is_number_integer() ? std::clamp(v.get<int>(), 0, 2) : 2;
}

// SDR++ decimation: powers of two up to 64; anything else (wrong type, out of range) means none.
int validDecimation(const json& v) {
    if (!v.is_number_integer()) { return 1; }
    const long long d = v.get<long long>();
    return (d >= 1 && d <= 64 && (d & (d - 1)) == 0) ? (int)d : 1;
}

// Sources that reported a usable device (reportSourceAvailability); guarded by its own mutex, callable before init.
std::mutex availabilityMtx;
std::map<std::string, bool> sourceAvailability;

// Source for a fresh config: the first source with a usable device, else "File", else the first registered.
std::string defaultSource(const std::vector<std::string>& sources) {
    std::lock_guard<std::mutex> lk(availabilityMtx);
    for (const auto& s : sources) {
        auto it = sourceAvailability.find(s);
        if (it != sourceAvailability.end() && it->second) { return s; }
    }
    if (std::find(sources.begin(), sources.end(), "File") != sources.end()) { return "File"; }
    return sources.front();
}

void loadModules(const std::filesystem::path& modulesDir) {
    json modules, modList;
    {
        ConfigLock cfg;
        modules = cfg.conf()["modules"];
        modList = cfg.conf()["moduleInstances"];
    }

    if (!modules.is_array() || modules.empty()) {
        flog::warn("Config \"modules\" list is empty, no modules will be loaded");
        modules = json::array();
    }
    for (auto const& entry : modules) {
        if (!entry.is_string()) { continue; }
        const std::string name = entry.get<std::string>();
        const std::string problem = moduleFileNameProblem(name);
        if (!problem.empty()) {
            flog::warn("Module '{0}' in the config is not a bare file name in the modules directory ({1}), skipping", name, problem);
            continue;
        }
        const std::filesystem::path p = modulesDir / fromU8(name);
        if (!std::filesystem::is_regular_file(p)) {
            flog::warn("Module {0} not found, skipping", u8str(p));
            continue;
        }
        flog::info("Loading {0}", u8str(p));
        core::moduleManager.loadModule(u8str(p));
    }

    if (!modList.is_object()) { modList = json::object(); }  // config::repair guarantees an object
    for (auto const& [name, inst] : modList.items()) {
        if (!inst.is_object() || !inst.contains("module") || !inst["module"].is_string()) { continue; }
        std::string mod = inst["module"];
        bool enabled = !inst.contains("enabled") || !inst["enabled"].is_boolean() || inst["enabled"].get<bool>();
        const std::string problem = instanceNameProblem(name);
        if (!problem.empty()) {
            flog::warn("Module instance '{0}' from the config was not created: {1}", name, problem);
            continue;
        }
        if (core::moduleManager.modules.find(mod) == core::moduleManager.modules.end()) {
            flog::warn("Module instance '{0}' from the config was not created: module '{1}' is not loaded", name, mod);
            continue;
        }
        // Phase 3c review: the receiver limit, in a plain sentence (the radio module's maxInstances would refuse it too,
        // with an upstream message)
        if (mod == "radio" && core::moduleManager.countModuleInstances(mod) >= Engine::kMaxReceivers) {
            flog::warn("Up to {0} receivers at once: \xE2\x80\x9C{1}\xE2\x80\x9D in config.json was not loaded.", Engine::kMaxReceivers, name);
            continue;
        }
        flog::info("Initializing {0} ({1})", name, mod);
        if (core::moduleManager.createInstance(name, mod) == 0 && !enabled) {
            core::moduleManager.disableInstance(name);
        }
    }
    core::moduleManager.doPostInitAll();
}

json defaultConfig() { return defaultConfigImpl(bundledList()); }

// Engine::init after the config directory checks, with engineMtx held. `irreversible` is set before the first step
// that cannot be undone (binding SDR++ handlers, starting the IQ front end, loading modules). Returns the FFT ring
// generation to announce (0 = none).
uint32_t initLocked(const std::filesystem::path& absConfig, const std::filesystem::path& absModules, bool& irreversible) {
    // Command line args (upstream sdrpp_main defines + parses them). Modules read core::args["root"],
    // ["server"] etc.; an undefined arg throws. Defaults from defineAll(), root = the config directory.
    core::args.defineAll();
    core::args.define('r', "root", "Root directory, where all config files are stored", u8str(absConfig));

    // Load config
    flog::info("Loading config");
    json defConfig = defaultConfig();
    core::configManager.setPath(u8str(absConfig / "config.json"));
    core::configManager.load(defConfig);
    core::configManager.enableAutoSave();
    int fftSize, fftWindow;
    double fftRate, frequency;
    bool centerTuning;
    std::string uiTier;
    {
        ConfigLock cfg;
        config::repair(cfg.conf(), defConfig);
        config::ensureBundledModules(cfg.conf());  // a config from an older version gains the modules bundled since
        config::decodersStartOff(cfg.conf());      // ruling B2: decoders never start by themselves
        cfg.conf()["modulesDirectory"] = u8str(absModules);
        cfg.modified = true;
        fftSize = validFFTSize(cfg.conf()["fftSize"]);
        fftRate = validFFTRate(cfg.conf()["fftRate"]);
        fftWindow = validFFTWindow(cfg.conf()["fftWindow"]);
        frequency = cfg.conf()["frequency"].get<double>();  // a number after repair
        if (!std::isfinite(frequency) || frequency < 0 || frequency > Engine::kMaxFrequencyHz) { frequency = defConfig["frequency"].get<double>(); }
        centerTuning = cfg.conf()["centerTuning"].get<bool>();  // a bool after repair (upstream MainWindow::init)
        uiTier = cfg.conf()["uiTier"].get<std::string>();       // a string after repair, but maybe not a known tier
        if (uiTier != "simple" && uiTier != "advanced") {
            uiTier = "simple";
            cfg.conf()["uiTier"] = uiTier;
        }
    }
    core_settings::uiTierChanged(uiTier);  // core ui.tier and the visibleWhen context "@tier"
    // Owner "core" settings fft.size / fft.rate / fft.window and tuning.mode reflect the loaded values
    core_settings::fftChanged(fftSize, fftRate, fftWindow);
    core_settings::tuningModeChanged(centerTuning ? core_settings::TuningMode::Center : core_settings::TuningMode::Normal);

    // IQ front end (upstream MainWindow::init), 8 MHz until a source sets its rate. FFT frames go to fftRing().
    irreversible = true;
    vfos().viewBandwidthHz = 8000000;
    vfos().viewCenterHz = frequency;
    sigpath::sourceManager.onRetune.bindHandler(&retuneHandler);
    sigpath::sourceManager.onSourceUnregister.bindHandler(&sourceUnregisterHandler);
    centerLockSub = vfos().onCenterLockChanged.subscribe([](const bool&) { detail::emitFrequencyChanged(); });
    detail::bindVfoOffsets();  // before modules create their VFOs
    // A removed VFO's telemetry is cleared (null for every key). Under meterMtx, so an FFT-thread measurement that listed
    // the VFO before its removal has published before the clear; get() re-checks that it was not added again since.
    vfoMeterSub = vfos().onChanged.subscribe([](const std::string& name) {
        try {
            if (vfos().get(name)) { return; }  // not a removal (offset/bandwidth/selection change): skip meterMtx
            std::lock_guard<std::mutex> lk(meterMtx);
            if (!vfos().get(name)) { telemetry().clearOwner(name); }
        }
        catch (const std::exception& e) {
            flog::error("Clearing telemetry of VFO '{0}' failed: {1}", name, e.what());
        }
    });
    const uint32_t ringGen = fftRing().reallocate((std::max)(fftRing().header()->max_bins, (uint32_t)fftSize));
    fftFeed.bins.store((uint32_t)fftSize, std::memory_order_release);
    sigpath::iqFrontEnd.init(&dummyStream, 8000000, true, 1, false, fftSize, fftRate, fftWindowFromConfig(fftWindow), acquireFFTBuffer, releaseFFTBuffer, &fftFeed);
    sigpath::iqFrontEnd.start();

    flog::info("Loading modules");
    loadModules(absModules);

    // Sinks (upstream sinkmenu::init)
    std::string selectedSource;
    config::IqConfig iq;
    {
        ConfigLock cfg;
        sigpath::sinkManager.loadSinksFromConfig();
        selectedSource = cfg.conf()["source"].get<std::string>();  // types guaranteed by config::repair
        iq = config::loadIqConfig(cfg.conf());
    }
    for (const std::string& w : iq.warnings) { flog::warn("{0}", w); }  // LOG events (logForwarder)

    // Source and front end settings (upstream sourcemenu::init; frequency offsets are not ported yet)
    std::vector<std::string> sources = sigpath::sourceManager.getSourceNames();
    if (!sources.empty()) {
        bool known = std::find(sources.begin(), sources.end(), selectedSource) != sources.end();
        std::string pick = selectedSource;
        if (!known) {
            pick = defaultSource(sources);
            if (selectedSource.empty()) {  // fresh config: record the pick. A saved but unregistered source is only overridden for this session.
                ConfigLock cfg;
                cfg.conf()["source"] = pick;
                cfg.modified = true;
            }
        }
        sigpath::sourceManager.selectSource(pick);
        std::lock_guard<std::recursive_mutex> slk(sourceMtx);
        selectedSourceName = pick;
    }
    {
        std::lock_guard<std::recursive_mutex> slk(sourceMtx);
        syncSourceContextLocked();  // "" when no source is registered
    }
    sigpath::iqFrontEnd.setDCBlocking(iq.dcBlock);
    sigpath::iqFrontEnd.setInvertIQ(iq.invert);
    sigpath::iqFrontEnd.setDecimation(iq.decimation);
    core_settings::iqChanged(iq.dcBlock, iq.invert, iq.decimation);  // core iq.* reflect the loaded values
    // A source with a fixed centre (file source) has tuned itself on selection; retuning would mislabel the view
    if (!vfos().centerFrequencyLocked.load()) { sigpath::sourceManager.tune(frequency); }

    // ABI v3: the VFO selected last time (zse_select_vfo), if it was created again
    std::optional<std::string> selectVfo;
    {
        std::vector<std::string> names;
        for (const VfoState& v : vfos().list()) {
            if (v.selectable) { names.push_back(v.name); }  // never a decoder VFO (ruling I3)
        }
        ConfigLock cfg;
        selectVfo = config::selectedVfoToRestore(cfg.conf(), names);
    }
    if (selectVfo) { vfos().select(*selectVfo); }
    return ringGen;
}

}  // namespace

namespace config {
json defaultConfig() { return ::zeesdr::defaultConfig(); }
bool repair(json& conf, const json& defConfig) { return repairConfigImpl(conf, defConfig); }
bool ensureBundledModules(json& conf) { return ensureBundledModulesImpl(conf, bundledList()); }
std::vector<BundledModule> bundledModules() { return bundledList(); }
json defaultConfigWith(const std::vector<BundledModule>& bundled) { return defaultConfigImpl(bundled); }
bool ensureBundledModulesWith(json& conf, const std::vector<BundledModule>& bundled) { return ensureBundledModulesImpl(conf, bundled); }
bool decodersStartOff(json& conf) { return decodersStartOffImpl(conf); }
std::optional<std::string> selectedVfoToRestore(const json& conf, const std::vector<std::string>& vfoNames) {
    if (!conf.is_object()) { return std::nullopt; }
    auto it = conf.find("selectedVfo");
    if (it == conf.end() || !it->is_string()) { return std::nullopt; }
    const std::string name = it->get<std::string>();
    if (name.empty() || std::find(vfoNames.begin(), vfoNames.end(), name) == vfoNames.end()) { return std::nullopt; }
    return name;
}
IqConfig loadIqConfig(const json& conf) {
    IqConfig c;
    if (!conf.is_object()) { return c; }
    auto flag = [&](const char* key) {
        auto it = conf.find(key);
        return it != conf.end() && it->is_boolean() && it->get<bool>();
    };
    c.dcBlock = flag("iqCorrection");
    c.invert = flag("invertIQ");
    auto it = conf.find("decimation");
    if (it != conf.end()) {
        c.decimation = validDecimation(*it);
        const bool kept = it->is_number_integer() && it->get<long long>() == c.decimation;
        if (!kept) { c.warnings.push_back("Invalid decimation " + it->dump() + " in config, using 1 (off)"); }
    }
    return c;
}
}  // namespace config

std::string instanceNameProblem(const std::string& name) {
    if (name.empty()) { return "the name is empty"; }
    if (name == core_settings::kOwner) { return "'core' is reserved for the engine's own settings"; }
    for (const char* prefix : {"source.", "sink.", "stream."}) {
        if (name.rfind(prefix, 0) == 0) { return std::string("names starting with '") + prefix + "' are reserved for engine settings"; }
    }
    if (settings().hasOwner(name)) { return "a settings owner named '" + name + "' already exists"; }
    return "";
}

std::string moduleFileNameProblem(const std::string& name) {
    if (name.empty() || name == ".") { return "the name is empty"; }
    if (name.find("..") != std::string::npos) { return "it contains \"..\""; }
    for (unsigned char c : name) {
        if (c == '/' || c == '\\') { return "it contains a path separator"; }
        if (c == ':') { return "it contains ':' (drive or stream)"; }
        if (c < 0x20 || c == 0x7F) { return "it contains a control character"; }
    }
    return "";
}

int Engine::init(const std::filesystem::path& configDir, const std::filesystem::path& modulesDir) {
    std::unique_lock<std::mutex> lk(engineMtx);
    if (engineState != EngineState::Never) {
        flog::error("Engine::init: already initialised in this process");
        return ERR_ALREADY_USED;
    }

    // Check root directory
    std::error_code ec;
    if (!std::filesystem::exists(configDir, ec)) {
        flog::warn("Config directory {0} does not exist, creating it", u8str(configDir));
        if (!std::filesystem::create_directories(configDir, ec)) {
            flog::error("Could not create config directory {0}", u8str(configDir));
            return ERR_CONFIG_DIR;
        }
    }
    if (!std::filesystem::is_directory(configDir, ec)) {
        flog::error("{0} is not a directory", u8str(configDir));
        return ERR_CONFIG_DIR;
    }
    engineState = EngineState::Running;
    flog::zeesdrSetSink(&forwardLog);  // before modules load, so their warnings reach the UI
    telemetry();  // construct the hub (and start its flusher) here rather than on the FFT thread's first frame

    const std::filesystem::path absModules = std::filesystem::absolute(modulesDir, ec);
    const std::filesystem::path absConfig = std::filesystem::absolute(configDir, ec);
    bool irreversible = false;
    uint32_t ringGen = 0;
    try {
        ringGen = initLocked(absConfig, absModules, irreversible);
    }
    catch (...) {
        if (irreversible) {
            engineState = EngineState::Failed;  // modules / IQ front end cannot be undone: restart the process
        }
        else {
            core::configManager.disableAutoSave();
            engineState = EngineState::Never;  // nothing irreversible happened yet: init may be retried
            flog::zeesdrSetSink(nullptr);
        }
        throw;
    }

    tasks().start();  // under engineMtx (engineMtx -> task locks; shutdown never holds a task lock while taking engineMtx)
    flog::info("Ready.");
    lk.unlock();
    if (ringGen) { fftRing().onGenerationChanged.emit(ringGen); }  // outside engineMtx
    return OK;
}

int Engine::setFFTSize(int size) {
    uint32_t newGen = 0;
    {
        std::lock_guard<std::mutex> lk(engineMtx);
        if (engineState != EngineState::Running) { return ERR_NOT_RUNNING; }
        if (!isValidFFTSize(size)) { return ERR_INVALID_ARG; }

        // Order matters (see FftFeed): (1) pause, then wait until no handler is between acquire and release, so
        // no frame can be written with one size and labelled with the other; (2) make the ring big enough;
        // (3) upstream setFFTSize joins and restarts the FFT thread with the new size; (4) publish the new bin
        // count; (5) resume.
        fftFeed.paused.store(true);  // seq_cst, pairs with acquireFFTBuffer
        while (fftFeed.inFlight.load() != 0) { std::this_thread::yield(); }
        if ((uint32_t)size > fftRing().header()->max_bins) { newGen = fftRing().reallocate((uint32_t)size); }
        sigpath::iqFrontEnd.setFFTSize(size);
        fftFeed.bins.store((uint32_t)size);
        fftFeed.paused.store(false);
    }
    if (newGen) { fftRing().onGenerationChanged.emit(newGen); }  // outside engineMtx: handlers may call back in
    return OK;
}

int Engine::setFFTRate(double fps) {
    std::lock_guard<std::mutex> lk(engineMtx);
    if (engineState != EngineState::Running) { return ERR_NOT_RUNNING; }
    if (!std::isfinite(fps) || fps < 1.0 || fps > 200.0) { return ERR_INVALID_ARG; }
    sigpath::iqFrontEnd.setFFTRate(fps);
    return OK;
}

int Engine::setFFTWindow(int window) {
    std::lock_guard<std::mutex> lk(engineMtx);
    if (engineState != EngineState::Running) { return ERR_NOT_RUNNING; }
    if (window < 0 || window > 2) { return ERR_INVALID_ARG; }
    sigpath::iqFrontEnd.setFFTWindow(fftWindowFromConfig(window));
    return OK;
}

int Engine::setIqDcBlocking(bool enabled) {
    std::lock_guard<std::mutex> lk(engineMtx);
    if (engineState != EngineState::Running) { return ERR_NOT_RUNNING; }
    sigpath::iqFrontEnd.setDCBlocking(enabled);
    return OK;
}

int Engine::setIqInvert(bool enabled) {
    std::lock_guard<std::mutex> lk(engineMtx);
    if (engineState != EngineState::Running) { return ERR_NOT_RUNNING; }
    sigpath::iqFrontEnd.setInvertIQ(enabled);
    return OK;
}

int Engine::setDecimation(int ratio) {
    std::lock_guard<std::mutex> lk(engineMtx);
    if (engineState != EngineState::Running) { return ERR_NOT_RUNNING; }
    if (validDecimation(ratio) != ratio) { return ERR_INVALID_ARG; }
    // Nothing else to do: upstream setDecimation ends with core::setInputSampleRate, which announces the new
    // effective rate (SAMPLE_RATE_CHANGED) and re-clamps the VFOs / resets the view (detail::onSampleRateChanged, which
    // takes neither engineMtx nor the API mutex; Engine::init runs the same call with engineMtx held).
    sigpath::iqFrontEnd.setDecimation(ratio);
    return OK;
}

int Engine::selectSource(const std::string& name) {
    if (!engineRunning()) { return ERR_NOT_RUNNING; }
    std::vector<std::string> sources = sigpath::sourceManager.getSourceNames();
    if (std::find(sources.begin(), sources.end(), name) == sources.end()) { return ERR_UNKNOWN_SOURCE; }
    {
        std::lock_guard<std::recursive_mutex> lk(sourceMtx);
        if (sourceIsRunning) { return ERR_SOURCE_RUNNING; }  // SDR++ disables the source list while playing
    }
    sigpath::sourceManager.selectSource(name);
    {
        std::lock_guard<std::recursive_mutex> lk(sourceMtx);
        selectedSourceName = name;
        syncSourceContextLocked();
    }
    double frequency;
    {
        ConfigLock cfg;
        cfg.conf()["source"] = name;
        cfg.modified = true;
        const json& f = cfg.conf()["frequency"];
        frequency = f.is_number() ? f.get<double>() : 0.0;
    }
    // As Engine::init: a source without a fixed centre is tuned to the configured frequency (otherwise it keeps
    // whatever it was tuned to before, and the view centre still shows the previous source's fixed frequency).
    if (!vfos().centerFrequencyLocked.load() && std::isfinite(frequency) && frequency >= 0 && frequency <= kMaxFrequencyHz) { sigpath::sourceManager.tune(frequency); }
    return OK;
}

std::string Engine::selectedSource() {
    std::lock_guard<std::recursive_mutex> lk(sourceMtx);
    return selectedSourceName;
}

int Engine::startSource(std::string& error) {
    if (!engineRunning()) { return ERR_NOT_RUNNING; }
    std::string name;
    {
        std::lock_guard<std::recursive_mutex> lk(sourceMtx);
        if (selectedSourceName.empty()) { return ERR_NO_SOURCE; }
        if (sourceIsRunning) { return OK; }
        name = selectedSourceName;
        ++sourceRunId;          // a new run: device-lost reports for older runs are stale from here on
        sourceStarting = true;  // a worker spawned by the start handler may report a loss before we return
        pendingLostPayload.reset();
    }
    {
        std::lock_guard<std::mutex> lk(startFailMtx);
        startInProgress = true;
        startFailed = false;
        startFailMessage.clear();
    }
    {
        std::lock_guard<std::mutex> lk(meterMtx);
        meterActive = true;  // before the start handler: the first frames are metered
    }
    sigpath::sourceManager.start();  // runs the source's start handler on this thread
    bool failed;
    {
        std::lock_guard<std::mutex> lk(startFailMtx);
        startInProgress = false;
        failed = startFailed;
        error = startFailMessage;
    }
    std::optional<nlohmann::json> lostWhileStarting;
    uint64_t run;
    {
        // A loss report made during the start is in pendingLostPayload (taken here). SOURCE_STARTED and that held-back
        // DEVICE_LOST are queued under sourceMtx, so a report made after this block (which sees !sourceStarting and
        // emits directly, and lostReportedRun stops a second one) is always queued after SOURCE_STARTED.
        // Lock order sourceMtx -> EventBus lock, as syncSourceContextLocked (emit only queues, never blocks).
        std::lock_guard<std::recursive_mutex> lk(sourceMtx);
        sourceStarting = false;
        sourceIsRunning = !failed;
        lostWhileStarting = std::move(pendingLostPayload);
        pendingLostPayload.reset();
        run = sourceRunId;
        if (!failed) {
            events().emit(ZSE_EVT_SOURCE_STARTED, name, "{}");
            if (lostWhileStarting) { events().emit(ZSE_EVT_DEVICE_LOST, name, *lostWhileStarting); }
        }
    }
    if (failed) {
        if (lostWhileStarting) { flog::info("Source '{0}': the start failed, dropping the device-lost report made during it", name); }
        clearVfoTelemetry();  // no SOURCE_STOPPED for a start that failed; drop anything metered meanwhile
        return ERR_SOURCE_FAILED;
    }
    // The stop runs on the engine task thread (it needs Engine::apiMutex, which the caller holds), as for any loss
    if (lostWhileStarting) { tasks().post("", [name, run] { handleSourceLost(name, run); }); }
    return OK;
}

int Engine::stopSource() {
    if (!engineRunning()) { return ERR_NOT_RUNNING; }
    std::string name;
    {
        std::lock_guard<std::recursive_mutex> lk(sourceMtx);
        if (!sourceIsRunning) { return OK; }
        name = selectedSourceName;
    }
    sigpath::sourceManager.stop();
    {
        std::lock_guard<std::recursive_mutex> lk(sourceMtx);
        sourceIsRunning = false;
    }
    emitSourceStopped(name);
    return OK;
}

bool Engine::isSourceRunning() {
    std::lock_guard<std::recursive_mutex> lk(sourceMtx);
    return sourceIsRunning;
}

std::recursive_mutex& Engine::apiMutex() {
    static std::recursive_mutex m;
    return m;
}

int Engine::tune(double hz) {
    if (!engineRunning()) { return ERR_NOT_RUNNING; }
    if (!std::isfinite(hz) || hz < 0 || hz > kMaxFrequencyHz) { return ERR_INVALID_ARG; }
    if (vfos().centerFrequencyLocked.load()) { return ERR_CENTER_LOCKED; }
    if (selectedSource().empty()) {
        detail::setCenterFrequency(hz);  // the source is tuned to conf["frequency"] when one is selected
    }
    else {
        sigpath::sourceManager.tune(hz);  // onRetune moves the view centre
    }
    ConfigLock cfg;
    cfg.conf()["frequency"] = hz;
    cfg.modified = true;
    return OK;
}

void detail::instancesChanged() {
    json instances = json::object();
    for (auto& [name, inst] : core::moduleManager.instances) {
        instances[name]["module"] = inst.module.info->name;
        instances[name]["enabled"] = inst.instance->isEnabled();
    }
    {
        ConfigLock cfg;
        cfg.conf()["moduleInstances"] = std::move(instances);
        cfg.modified = true;
    }
    events().emit(ZSE_EVT_MODULES_CHANGED, core_settings::kOwner, "{}");
}

// Locks: apiMutex only (recursive; the C ABI already holds it). The module's disable() joins its DSP threads on this
// thread with its own lock held (the radio's radioMtx); no engine lock is held here at that point (engineMtx is
// released by engineRunning, the config lock is taken only afterwards by instancesChanged), and the threads being
// joined never wait for apiMutex, engineMtx or the config lock (they only try-lock the meter lock), so the join ends.
int Engine::enableInstance(const std::string& name, bool enabled) {
    std::lock_guard<std::recursive_mutex> api(apiMutex());
    if (!engineRunning()) { return ERR_NOT_RUNNING; }
    auto it = core::moduleManager.instances.find(name);
    if (it == core::moduleManager.instances.end()) { return ERR_UNKNOWN_INSTANCE; }
    if (it->second.instance->isEnabled() == enabled) { return OK; }
    if (enabled) { core::moduleManager.enableInstance(name); }
    else { core::moduleManager.disableInstance(name); }
    detail::instancesChanged();
    return OK;
}

void reportSourceStartFailed(const std::string& source, const std::string& message) {
    std::lock_guard<std::mutex> lk(startFailMtx);
    flog::error("Source '{0}' failed to start: {1}", source, message);
    if (!startInProgress) { return; }
    startFailed = true;
    startFailMessage = source + ": " + message;
}

void reportSourceLost(const std::string& source, const std::string& message, const nlohmann::json& extra) {
    uint64_t run = 0;
    nlohmann::json payload;
    {
        std::lock_guard<std::recursive_mutex> lk(sourceMtx);
        if (source != selectedSourceName || !(sourceIsRunning || sourceStarting)) {
            flog::info("Source '{0}' reported a lost device but is not the running source, ignoring it", source);
            return;
        }
        if (lostReportedRun == sourceRunId) { return; }  // this run's loss is already being handled
        run = sourceRunId;
        lostReportedRun = run;
        payload = extra.is_object() ? extra : nlohmann::json::object();
        payload["message"] = message;
        if (sourceStarting) {
            // Not started yet: Engine::startSource emits it after SOURCE_STARTED, or drops it if the start fails
            flog::info("Source '{0}' lost its device while starting: {1}", source, message);
            pendingLostPayload = std::move(payload);
            return;
        }
    }
    flog::info("Source '{0}' lost its device: {1}", source, message);
    events().emit(ZSE_EVT_DEVICE_LOST, source, payload);
    tasks().post("", [source, run] { handleSourceLost(source, run); });
}

void postEngineTask(const std::string& owner, std::function<void()> fn) {
    if (!fn) { return; }
    tasks().post(owner, std::move(fn));
}

void cancelEngineTasks(const std::string& owner) { tasks().cancel(owner); }

int Engine::selectVfo(const std::string& vfo) {
    if (!engineRunning()) { return ERR_NOT_RUNNING; }
    const auto st = vfos().get(vfo);
    if (!st) { return ERR_UNKNOWN_VFO; }
    if (!st->selectable) { return ERR_NOT_SELECTABLE; }  // a decoder's VFO (Phase 3c review)
    if (vfos().selected() == vfo) { return OK; }
    vfos().select(vfo);  // VFO_CHANGED for the old selection, then the new
    ConfigLock cfg;
    cfg.conf()["selectedVfo"] = vfo;
    cfg.modified = true;
    return OK;
}

void reportSourceAvailability(const std::string& source, bool hasDevice) {
    std::lock_guard<std::mutex> lk(availabilityMtx);
    sourceAvailability[source] = hasDevice;
}

void Engine::shutdown() {
    // Before engineMtx (P2): a task waiting for apiMutex (held by zse_shutdown) gives up, and a running task, which
    // may take engineMtx, finishes first.
    tasks().stopAndJoin();
    std::lock_guard<std::mutex> lk(engineMtx);
    if (engineState != EngineState::Running) { return; }
    {
        std::lock_guard<std::mutex> alk(availabilityMtx);
        sourceAvailability.clear();
    }

    // Stop the source first (upstream sources also stop when their instance is deleted)
    std::string runningSource;
    {
        std::lock_guard<std::recursive_mutex> slk(sourceMtx);
        if (sourceIsRunning) { runningSource = selectedSourceName; }
    }
    if (!runningSource.empty()) {
        sigpath::sourceManager.stop();
        {
            std::lock_guard<std::recursive_mutex> slk(sourceMtx);
            sourceIsRunning = false;
        }
        emitSourceStopped(runningSource);
    }

    // Delete instances first so their streams/VFOs unregister, then end each module (upstream only ends them).
    std::vector<std::string> instances;
    for (auto& [name, inst] : core::moduleManager.instances) { instances.push_back(name); }
    for (auto& name : instances) { core::moduleManager.deleteInstance(name); }
    for (auto& [name, mod] : core::moduleManager.modules) { mod.end(); }

    sigpath::sourceManager.onRetune.unbindHandler(&retuneHandler);
    sigpath::sourceManager.onSourceUnregister.unbindHandler(&sourceUnregisterHandler);
    vfos().onCenterLockChanged.unsubscribe(centerLockSub);
    centerLockSub = 0;
    detail::unbindVfoOffsets();  // after the instances (and their VFOs) are gone
    vfos().onChanged.unsubscribe(vfoMeterSub);  // likewise: their removal has cleared their telemetry
    vfoMeterSub = 0;
    sigpath::iqFrontEnd.stop();
    // After the FFT thread and every telemetry producer of the engine have stopped: join the flusher (never from
    // DllMain: the hub is leaked) and emit what is still pending, before zse_shutdown drains the event queue.
    telemetry().stopFlusher();

    core::configManager.disableAutoSave();
    core::configManager.save();
    engineState = EngineState::ShutDown;
    flog::info("Engine shut down");
    flog::zeesdrSetSink(nullptr);  // after the last log line
}

}  // namespace zeesdr
