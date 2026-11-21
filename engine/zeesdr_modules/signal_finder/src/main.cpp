// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR's own module (not from SDR++; Phase 5a Task 2): the Signal Finder marks the active signals in the view. While
// enabled, one worker thread wakes every 250 ms, reads the FFT frames written since its last look from the engine's FFT
// ring (as the scanner's reader does), keeps a dB exponential average, finds the regions above a local noise floor and
// tracks them (zeesdr/detect/signal_detector.h: pure functions, unit-tested). Owner = the instance name, "Signal Finder".
// Nothing runs while it is off: the constructor registers settings and methods only (decoders and this module follow the
// same rule), and enable()/disable() are idempotent. disable() joins the worker, clears the signals under the data
// mutex, then publishes state "off", count 0 and seq + 1 (pre-flight ruling I8).
//
// Method "signals" {} -> {"seq", "centerHz", "sampleRate", "noiseFloorDb" (null before the first analysis), "signals":
// [{"id","hz","bandwidthHz","peakDb","snrDb","active","ageMs"}]} sorted by hz; disabled: {"seq", "signals": []}. The
// readout "seq" is only a doorbell: it counts up when the published list changes (throttled; the final value is never
// lost). The frozen contract is in docs/superpowers/plans/2026-11-20-phase5a-polish.md (Shared contracts).
//
// Source state: the module follows the engine's running flag (Engine::isSourceRunning, the state behind
// SOURCE_STARTED / SOURCE_STOPPED) every cycle. The list is emptied when the source stops, because the view is gone.
#define NOMINMAX
#include <module.h>
#include <config.h>
#include <core.h>
#include <signal_path/signal_path.h>
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <zeesdr/detect/signal_detector.h>
#include <zeesdr/engine.h>
#include <zeesdr/fft/fft_ring.h>
#include <zeesdr/methods/method_registry.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/telemetry/telemetry.h>

SDRPP_MOD_INFO{
    /* Name:            */ "signal_finder",
    /* Description:     */ "Marks active signals in the spectrum (ZeeSDR)",
    /* Author:          */ "ZeeSDR",
    /* Version:         */ 0, 1, 0,
    /* Max instances    */ 1
};

ConfigManager config;

namespace {

using zeesdr::SettingDescriptor;
using zeesdr::SettingType;
using zeesdr::Tier;
using nlohmann::json;
namespace det = zeesdr::detect;

constexpr const char* kGroup = "Signal finder";
constexpr auto kCycle = std::chrono::milliseconds(250);
constexpr int64_t kPausedAfterMs = 1000;  // no new frame for this long while the source runs: paused
constexpr float kAlpha = 0.3f;            // the dB average's weight of a new frame (P15)
constexpr int kMaxFramesPerCycle = 16;    // older frames weigh 0.7^16 = 0.3 %: not worth reading
constexpr int kMinFrames = 3;             // frames averaged before the first analysis after a reset

int64_t steadyMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

SettingDescriptor base(const char* key, const char* label, SettingType type) {
    SettingDescriptor d;
    d.key = key;
    d.group = kGroup;
    d.label = label;
    d.type = type;
    d.tier = Tier::Advanced;
    return d;
}

std::vector<SettingDescriptor> makeDescriptors() {
    std::vector<SettingDescriptor> out;

    auto thr = base("thresholdDb", "Sensitivity threshold", SettingType::Float);
    thr.unit = "dB";
    thr.min = 3;
    thr.max = 30;
    thr.step = 0.5;
    thr.defaultValue = 8.0;
    thr.help = { "How far above the background hiss a signal must rise to be marked.",
                 "The finder measures the background hiss across the spectrum and marks anything that stands this far "
                 "above it. Changing it starts the list again.",
                 "A lower value marks weaker signals, and also more false marks from the hiss itself; a higher value "
                 "marks only strong signals.",
                 "Lower it if a signal you can see is not marked; raise it if the finder marks things that are not there." };
    out.push_back(thr);

    auto hold = base("holdMs", "Keep stopped signals", SettingType::Int);
    hold.unit = "ms";
    hold.min = 0;
    hold.max = 30000;
    hold.step = 100;
    hold.defaultValue = 3000;
    hold.help = { "How long a signal that has stopped stays listed, faded.",
                  "Signals such as voice come and go. A stopped signal is kept, shown faded, for this long before it is "
                  "removed from the list.",
                  "A longer time keeps the list steady; a shorter time removes stopped signals sooner.",
                  "Raise it for signals that pause for a long time; lower it to see only what is on the air now." };
    out.push_back(hold);

    auto maxs = base("maxSignals", "Most signals shown", SettingType::Int);
    maxs.min = 1;
    maxs.max = 64;
    maxs.step = 1;
    maxs.defaultValue = 32;
    maxs.help = { "The most signals the finder lists at once.",
                  "When more signals than this are found, the strongest ones are listed.",
                  "A smaller number gives a shorter, tidier list; a larger number shows busy bands in full.",
                  "Lower it on a crowded band if the list is too long to use." };
    out.push_back(maxs);

    auto spike = base("ignoreCentreSpike", "Ignore the centre spike", SettingType::Bool);
    spike.defaultValue = true;
    spike.help = { "Skips the spike an RTL-SDR makes at the very middle of the view.",
                   "Many RTL-SDR dongles show a narrow false spike exactly at the centre frequency. The finder leaves a "
                   "few bins around the centre out of its search.",
                   "On: the spike is never marked as a signal. Off: a signal exactly at the centre can be marked, and so "
                   "can the spike.",
                   "Turn it off only if you are looking for a signal right at the centre of the view." };
    out.push_back(spike);

    auto readout = [&](const char* key, const char* label, SettingType type, const char* unit, const char* shortHelp) {
        auto r = base(key, label, type);
        r.unit = unit;
        r.readOnly = true;
        r.help.shortText = shortHelp;
        out.push_back(r);
    };
    readout("state", "Status", SettingType::String, "", "What the finder is doing: off, waiting, finding or paused.");
    readout("count", "Signals found", SettingType::Int, "", "How many signals are listed now.");
    readout("noiseFloorDb", "Background hiss", SettingType::Float, "dBFS", "The typical level of the background hiss in the view.");
    readout("seq", "List changes", SettingType::Int, "", "Counts up each time the list of signals changes.");
    return out;
}

double round1(double v) { return std::round(v * 10.0) / 10.0; }

}  // namespace

class SignalFinderModule : public ModuleManager::Instance {
public:
    SignalFinderModule(std::string instanceName) : name(std::move(instanceName)) {
        config.acquire();
        loadConfigLocked(config.conf);
        config.release(true);

        ownerRegistered = zeesdr::settings().registerOwner(name, makeDescriptors(),
                                                           [this](const std::string& key, json& v) { return onSetting(key, v); });
        if (ownerRegistered) {
            zeesdr::settings().setFromModule(name, "thresholdDb", (double)thresholdDb.load());
            zeesdr::settings().setFromModule(name, "holdMs", holdMs.load());
            zeesdr::settings().setFromModule(name, "maxSignals", maxSignals.load());
            zeesdr::settings().setFromModule(name, "ignoreCentreSpike", ignoreSpike.load());
            zeesdr::methods().registerMethod(name, "signals", [this](const json&, json& r) {
                signalsMethod(r);
                return ZSE_OK;
            });
#ifdef ZEESDR_TESTING  // test hooks exist only in Debug builds
            zeesdr::methods().registerMethod(name, "_test", [this](const json& p, json& r) {
                if (p.is_object()) {
                    if (p.contains("ignoreFrames") && p["ignoreFrames"].is_boolean()) ignoreFrames = p["ignoreFrames"].get<bool>();
                    if (p.contains("centreShiftHz") && p["centreShiftHz"].is_number()) centreShiftHz = p["centreShiftHz"].get<double>();
                }
                std::lock_guard<std::mutex> lk(lifeMtx);
                r = { { "runningBlocks", 0 }, { "threads", worker.joinable() ? 1 : 0 } };
                return ZSE_OK;
            });
#endif
            zeesdr::telemetry().publishNow(name, "state", "off");
            zeesdr::telemetry().publishNow(name, "count", 0);
            zeesdr::telemetry().publishNow(name, "seq", 0);
            lastState = "off";
        }
    }

    ~SignalFinderModule() {
        // Hard rule (engine.h): join the worker first, then cancel
        disable();
        if (ownerRegistered) {
            zeesdr::methods().unregisterOwner(name);
            zeesdr::cancelEngineTasks(name);
            zeesdr::telemetry().clearOwner(name);
            zeesdr::settings().unregisterOwner(name);
        }
    }

    // Like every SDR++ module, an instance is created enabled; the engine disables it right away when the config says
    // off (and the finder is off by default). The worker therefore starts here, after that decision, not in the
    // constructor: an instance that ends up off never runs anything.
    void postInit() {
        std::lock_guard<std::mutex> lk(lifeMtx);
        if (enabled && !worker.joinable()) startLocked();
    }

    void enable() {
        std::lock_guard<std::mutex> lk(lifeMtx);
        if (enabled && worker.joinable()) return;  // idempotent (ruling I8)
        enabled = true;
        startLocked();
    }

    void disable() {
        std::lock_guard<std::mutex> lk(lifeMtx);
        const bool wasRunning = worker.joinable();
        enabled = false;
        if (!wasRunning) return;  // idempotent (ruling I8); nothing was running, so nothing changes
        {
            std::lock_guard<std::mutex> wl(wakeMtx);
            stopReq = true;
        }
        wakeCv.notify_all();
        if (worker.joinable()) worker.join();
        zeesdr::cancelEngineTasks(name);
        uint64_t s;
        {
            std::lock_guard<std::mutex> dl(dataMtx);  // the signals are cleared under the mutex the method reads them with
            snapshot.clear();
            centerHz = sampleRate = 0;
            haveNoise = false;
            tracker.reset();
            averager.reset();
            s = ++seq;
        }
        zeesdr::telemetry().publishNow(name, "state", "off");
        zeesdr::telemetry().publishNow(name, "count", 0);
        zeesdr::telemetry().publishNow(name, "noiseFloorDb", json());
        zeesdr::telemetry().publish(name, "seq", s);
        lastState = "off";
    }

    bool isEnabled() { return enabled; }

private:
    void startLocked() {  // lifeMtx held, enabled == true, no worker
        {
            std::lock_guard<std::mutex> wl(wakeMtx);
            stopReq = false;
        }
        resetRequested = false;
        sourceWasRunning = false;
        haveShape = false;
        framesSinceReset = 0;
        lastSeq = -1;
        setState(zeesdr::Engine::isSourceRunning() ? "finding" : "waiting");
        worker = std::thread([this] { run(); });
    }

    // ---- config ----
    void loadConfigLocked(json& c) {
        if (!c.is_object()) c = json::object();
        auto num = [&](const char* k, double def, double lo, double hi) {
            if (c.contains(k) && c[k].is_number()) {
                const double v = c[k].get<double>();
                if (std::isfinite(v)) return std::clamp(v, lo, hi);
            }
            return def;
        };
        thresholdDb = (float)num("thresholdDb", 8, 3, 30);
        holdMs = (int)num("holdMs", 3000, 0, 30000);
        maxSignals = (int)num("maxSignals", 32, 1, 64);
        ignoreSpike = !(c.contains("ignoreCentreSpike") && c["ignoreCentreSpike"].is_boolean() && !c["ignoreCentreSpike"].get<bool>());
        writeConfigLocked(c);
    }
    void writeConfigLocked(json& c) {
        c["thresholdDb"] = thresholdDb.load();
        c["holdMs"] = holdMs.load();
        c["maxSignals"] = maxSignals.load();
        c["ignoreCentreSpike"] = ignoreSpike.load();
    }
    void saveConfig() {
        config.acquire();
        writeConfigLocked(config.conf);
        config.release(true);
    }

    // ---- settings ----
    bool onSetting(const std::string& key, json& v) {
        if (key == "thresholdDb") {
            thresholdDb = v.get<float>();
            resetRequested = true;  // the worker empties the list at its next cycle (a changed threshold changes what a signal is)
        }
        else if (key == "holdMs") holdMs = v.get<int>();
        else if (key == "maxSignals") maxSignals = v.get<int>();
        else if (key == "ignoreCentreSpike") ignoreSpike = v.get<bool>();
        else return false;
        saveConfig();
        return true;
    }

    // ---- the method ----
    void signalsMethod(json& r) {
        std::lock_guard<std::mutex> lk(dataMtx);
        json list = json::array();
        for (const det::Tracked& t : snapshot) {
            list.push_back({ { "id", t.id },
                             { "hz", (int64_t)std::llround(t.peak.hz) },
                             { "bandwidthHz", (int64_t)std::llround(t.peak.bandwidthHz) },
                             { "peakDb", round1(t.peak.peakDb) },
                             { "snrDb", round1(t.peak.snrDb) },
                             { "active", t.active },
                             { "ageMs", std::max<int64_t>(0, snapshotMs - t.firstMs) } });
        }
        if (!enabled) {
            r = { { "seq", seq }, { "signals", json::array() } };
            return;
        }
        r = { { "seq", seq },
              { "centerHz", centerHz },
              { "sampleRate", sampleRate },
              { "noiseFloorDb", haveNoise ? json(round1(noiseFloorDb)) : json() },
              { "signals", std::move(list) } };
    }

    // ---- the worker ----
    void setState(const char* s) {
        if (lastState == s) return;
        lastState = s;
        zeesdr::telemetry().publishNow(name, "state", s);
    }

    // Worker thread. The tracker and the average belong to the worker alone (disable() touches them only after the join);
    // dataMtx guards what the "signals" method reads: the published copy.
    void clearAll(bool resetAverage) {
        tracker.reset();
        if (resetAverage) averager.reset();
        framesSinceReset = 0;
        bool had;
        uint64_t s = 0;
        {
            std::lock_guard<std::mutex> lk(dataMtx);
            had = !snapshot.empty();
            snapshot.clear();
            haveNoise = false;
            if (had) s = ++seq;
        }
        if (had) {
            zeesdr::telemetry().publishNow(name, "count", 0);
            zeesdr::telemetry().publish(name, "seq", s);
        }
        zeesdr::telemetry().publishNow(name, "noiseFloorDb", json());
    }

    void run() {
        std::unique_lock<std::mutex> wl(wakeMtx);
        while (!stopReq) {
            wakeCv.wait_for(wl, kCycle, [this] { return stopReq; });
            if (stopReq) break;
            wl.unlock();
            cycle();
            wl.lock();
        }
    }

    void cycle() {
        const int64_t nowMs = steadyMs();
        if (!zeesdr::Engine::isSourceRunning()) {
            if (sourceWasRunning) {
                sourceWasRunning = false;
                clearAll(true);  // the view is gone with the source
            }
            setState("waiting");
            return;
        }
        const zse_fft_ring* ring = zeesdr::fftRing().header();
        if (!sourceWasRunning) {  // the source just started (or the finder was just enabled): only frames from now on
            sourceWasRunning = true;
            lastFrameMs = nowMs;
            const int64_t ws0 = std::atomic_ref<const volatile int64_t>(ring->write_seq).load();
            lastSeq = ws0;  // -1 when there is no frame yet
            gen = std::atomic_ref<const volatile uint32_t>(ring->generation).load();
        }
        if (resetRequested.exchange(false)) clearAll(false);

        // Frames written since the last cycle. A reallocated ring starts over; frames the writer lapped are lost.
        int newFrames = 0;
        const uint32_t g = std::atomic_ref<const volatile uint32_t>(ring->generation).load();
        if (g != gen) {
            gen = g;
            lastSeq = -1;
        }
        const int64_t ws = std::atomic_ref<const volatile int64_t>(ring->write_seq).load();
        if (!ignoreFrames && ws >= 0 && ws > lastSeq) {
            const int64_t first = std::max<int64_t>(lastSeq + 1, ws - (kMaxFramesPerCycle - 1));
            for (int64_t n = first; n <= ws; n++) {
                if (!zeesdr::FftRing::readFrom(ring, n, buf, hdr)) continue;  // lapped or not complete: lost
                const double centre = hdr.center_hz + centreShiftHz.load();
                if (hdr.bins == 0 || !std::isfinite(centre) || !(hdr.sample_rate > 0) || !std::isfinite(hdr.sample_rate)) continue;
                if (haveShape && (centre != curCentre || hdr.sample_rate != curRate)) clearAll(true);  // a retune empties the list at once
                curCentre = centre;
                curRate = hdr.sample_rate;
                haveShape = true;
                averager.add(buf, curCentre, curRate, kAlpha);
                framesSinceReset++;
                newFrames++;
            }
            lastSeq = ws;
        }
        if (newFrames > 0) lastFrameMs = nowMs;
        if (newFrames == 0) {
            if (nowMs - lastFrameMs >= kPausedAfterMs) setState("paused");
            return;  // nothing new to analyse: the list is neither aged nor changed while paused
        }
        setState("finding");
        if (framesSinceReset < kMinFrames) return;
        analyse(nowMs);
    }

    void analyse(int64_t nowMs) {
        det::DetectorParams p;
        p.thresholdDb = thresholdDb.load();
        p.ignoreCentreSpike = ignoreSpike.load();
        const std::span<const float> avg = averager.value();
        if (avg.empty()) return;
        const std::vector<det::Peak> found = det::findPeaks(avg, curCentre, curRate, p);
        const double binHz = curRate / static_cast<double>(avg.size());
        const bool changed = tracker.update(found, nowMs, holdMs.load(), maxSignals.load(), binHz);
        std::vector<det::Tracked> now = tracker.published();
        const float floorDb = det::medianFloor(avg, p.segments);
        const bool haveFloor = std::isfinite(floorDb);
        const size_t count = now.size();
        uint64_t s;
        {
            std::lock_guard<std::mutex> lk(dataMtx);
            snapshot = std::move(now);
            snapshotMs = nowMs;
            centerHz = curCentre;
            sampleRate = curRate;
            haveNoise = haveFloor;
            noiseFloorDb = haveFloor ? floorDb : 0.0f;
            if (changed) ++seq;
            s = seq;
        }
        // The telemetry throttle coalesces; its final value is never lost
        zeesdr::telemetry().publish(name, "count", (int64_t)count);
        if (haveFloor) zeesdr::telemetry().publish(name, "noiseFloorDb", round1(floorDb));
        if (changed) zeesdr::telemetry().publish(name, "seq", s);
    }

    std::string name;
    bool ownerRegistered = false;

    std::mutex lifeMtx;  // enable / disable / the thread handle
    std::atomic<bool> enabled{ true };  // created enabled, like every SDR++ module (see postInit)
    std::thread worker;
    std::mutex wakeMtx;
    std::condition_variable wakeCv;
    bool stopReq = false;  // under wakeMtx

    // Settings, written on the API thread, read by the worker
    std::atomic<float> thresholdDb{ 8 };
    std::atomic<int> holdMs{ 3000 }, maxSignals{ 32 };
    std::atomic<bool> ignoreSpike{ true };
    std::atomic<bool> resetRequested{ false };
    std::atomic<bool> ignoreFrames{ false };      // test hook: behave as if no frames arrive
    std::atomic<double> centreShiftHz{ 0 };       // test hook: added to every frame's centre

    // The worker alone (disable() only after the join): the tracker and the average
    det::Tracker tracker;
    det::Averager averager;
    // Shared with the "signals" method, under dataMtx
    std::mutex dataMtx;
    std::vector<det::Tracked> snapshot;
    int64_t snapshotMs = 0;
    double centerHz = 0, sampleRate = 0;
    float noiseFloorDb = 0;
    bool haveNoise = false;
    uint64_t seq = 0;

    // Worker only (cycle() runs on the worker thread; disable()/enable() touch them only while it is not running)
    std::string lastState;
    bool sourceWasRunning = false;
    int64_t lastSeq = -1;
    uint32_t gen = 0;
    int64_t lastFrameMs = 0;
    int framesSinceReset = 0;
    bool haveShape = false;
    double curCentre = 0, curRate = 0;
    std::vector<float> buf;
    zse_fft_slot_header hdr{};
};

MOD_EXPORT void _INIT_() {
    config.setPath(core::args["root"].s() + "/signal_finder_config.json");
    config.load(json::object());
    config.enableAutoSave();
}

MOD_EXPORT ModuleManager::Instance* _CREATE_INSTANCE_(std::string name) {
    return new SignalFinderModule(name);
}

MOD_EXPORT void _DELETE_INSTANCE_(void* instance) {
    delete (SignalFinderModule*)instance;
}

MOD_EXPORT void _END_() {
    config.disableAutoSave();
    config.save();
}
