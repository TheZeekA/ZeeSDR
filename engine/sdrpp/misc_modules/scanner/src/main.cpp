// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR: SDR++'s scanner ported to the headless engine (Phase 3a Task 10, range mode). The ImGui menu is replaced by
// settings descriptors (owner = the instance name, "Scanner"), the GUI waterfall's latest line by the engine's FFT ring,
// tuner::normalTuning by Engine::tuneVfoExact run as an engine task (ruling B1: the worker never takes the API mutex),
// and upstream's level slider by three level modes. The decisions are pure functions in scan_logic.h. Hits go to a
// ring read with the "hits" method; telemetry "hitSeq" is only a doorbell (ruling B2). Frames are accepted only with
// the expected centre and once the dwell after the retune has passed (ruling I5). List mode (scanning bookmark
// channels) is Phase 3b. See docs/module-porting.md and docs/upstream-sync.md.
//
// Method "hits" {"sinceSeq": n} (n a number; negative = 0) -> {"hits": [{seq, hz, dbfs, index, whenMs}, ...] oldest
// first, "firstSeq": the oldest seq kept (0 when none), "lastSeq": the newest seq (0 when none)}. Seqs start at 1 per
// instance and the ring keeps the newest 256. Gap rule: firstSeq > n + 1 means hits were dropped before you read them.
// Reset rule: lastSeq < n means the instance was created again (seqs restarted): read again with sinceSeq 0.
#define NOMINMAX
#include <module.h>
#include <config.h>
#include <core.h>
#include <signal_path/signal_path.h>
#include <utils/flog.h>
#include <windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>
#include <zeesdr/engine.h>
#include <zeesdr/fft/fft_ring.h>
#include <zeesdr/methods/method_registry.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/telemetry/signal_meter.h>
#include <zeesdr/telemetry/telemetry.h>
#include <zeesdr/tuning/tuner.h>
#include <zeesdr/view/vfo_registry.h>
#include "scan_logic.h"

SDRPP_MOD_INFO{
    /* Name:            */ "scanner",
    /* Description:     */ "Frequency scanner for SDR++",
    /* Author:          */ "Ryzerth",
    /* Version:         */ 0, 2, 0,  // ZeeSDR: 0.2 (headless)
    /* Max instances    */ 1
};

ConfigManager config;

namespace {

using zeesdr::SettingDescriptor;
using zeesdr::SettingType;
using zeesdr::Tier;
using nlohmann::json;
namespace scan = zeesdr::scan;

constexpr const char* kGroup = "Scanner";

// Plain sentences. They reach the shell through zse_last_error (refusals) and the "notice" telemetry.
constexpr const char* kNeedRadio = "Press Start first: the scanner listens through the radio, so the radio must be running.";
constexpr const char* kNeedReceiver = "Add a receiver first: the scanner tunes a receiver, and there is none.";
constexpr const char* kBadRange = "The start of the range must be below its end.";
constexpr const char* kStopFirst = "Stop the scan before changing what it scans.";
constexpr const char* kNothingToLockOut = "There is nothing to lock out: the scanner is not stopped on a frequency.";
constexpr const char* kStoppedByHand = "Scan stopped because the frequency was changed (by you or another program).";  // 3b P10
constexpr const char* kNoChannels = "Choose what to scan first: a bookmark list or a band.";
constexpr const char* kNoChannelReachable = "Scan stopped: none of the channels can be reached or all are locked out.";
constexpr const char* kStoppedRadio = "Scan stopped because the radio stopped.";
constexpr const char* kStoppedReceiver = "Scan stopped because its receiver was removed.";
constexpr const char* kBusy = "Every channel is busy \xE2\x80\x94 raise the level.";
constexpr const char* kNothingReachable = "Scan stopped: none of the range is inside what the radio receives now.";
constexpr const char* kDisabled = "The scanner is turned off. Turn it on first.";

int64_t qpcNs() {  // the FFT ring's clock (fft_ring.cpp nowNs)
    static const int64_t freq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return (int64_t)f.QuadPart; }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    const int64_t t = c.QuadPart;
    return (t / freq) * 1000000000LL + (t % freq) * 1000000000LL / freq;
}

int64_t unixMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string mhz(double hz) {
    char b[48];
    std::snprintf(b, sizeof b, "%.4f MHz", hz / 1e6);
    return b;
}

// "74.000–76.000 MHz" (a range of positions), or one frequency when both ends are the same
std::string mhzSpan(double lo, double hi) {
    char b[80];
    if (std::fabs(hi - lo) < 0.5) std::snprintf(b, sizeof b, "%.3f MHz", lo / 1e6);
    else std::snprintf(b, sizeof b, "%.3f\xE2\x80\x93%.3f MHz", lo / 1e6, hi / 1e6);
    return b;
}

std::string khz(double hz) {
    char b[48];
    std::snprintf(b, sizeof b, "%g kHz", hz / 1e3);
    return b;
}

std::vector<std::string> vfoNames() {
    std::vector<std::string> names;
    // Receivers only: a decoder's VFO (not selectable, Phase 4a ruling I3) is never offered (Phase 3c review)
    for (const auto& v : zeesdr::vfos().list())
        if (v.selectable) names.push_back(v.name);
    return names;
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

std::vector<SettingDescriptor> makeDescriptors(const std::vector<std::string>& vfos) {
    std::vector<SettingDescriptor> out;

    auto target = base("target", "What to scan", SettingType::Enum);
    target.options = { { "list", "Channels from a list", "Visits each channel of a list, such as one of your bookmark lists." },
                       { "range", "A frequency range", "Steps through every frequency between Start and End." } };
    target.defaultValue = "range";
    target.help = { "What the scanner steps through.",
                    "The scanner moves a receiver through the frequencies you choose and stops where it hears "
                    "something: either every step of a frequency range, or the channels of a list (the Scanner section "
                    "fills it from one of your bookmark lists, each channel with its own mode).",
                    "Decides which frequencies the scan visits.",
                    "Choose Channels from a list to scan your bookmarks; A frequency range to search a whole band." };
    out.push_back(target);

    auto start = base("startHz", "Start", SettingType::Frequency);
    start.unit = "Hz";
    start.min = 0;
    start.max = 1e12;
    start.defaultValue = 88e6;
    start.help = { "The lowest frequency of the range to scan.",
                   "The scan begins here, climbs in steps of Step up to End, then starts again from here.",
                   "The scan never goes below this frequency.",
                   "Set it to the bottom of the band you want to search, for example 118 MHz for airband." };
    start.related = { "stopHz", "stepHz" };
    out.push_back(start);

    auto stop = base("stopHz", "End", SettingType::Frequency);
    stop.unit = "Hz";
    stop.min = 0;
    stop.max = 1e12;
    stop.defaultValue = 108e6;
    stop.help = { "The highest frequency of the range to scan.",
                  "When the scan passes this frequency it goes back to Start and begins a new pass.",
                  "The scan never goes above this frequency.",
                  "Set it to the top of the band you want to search. It must be above Start." };
    stop.related = { "startHz", "stepHz" };
    out.push_back(stop);

    auto step = base("stepHz", "Step", SettingType::Float);
    step.unit = "Hz";
    step.min = 1;
    step.max = 1e7;
    step.defaultValue = 100000.0;
    step.help = { "How far apart the frequencies the scanner checks are.",
                  "Stations in a band sit on a grid: FM broadcast every 100 kHz (200 kHz in the Americas), airband "
                  "every 25 kHz or 8.33 kHz, marine VHF every 25 kHz. Use the band's spacing so every station is checked.",
                  "A smaller step checks more frequencies and a pass takes longer.",
                  "Match it to the channel spacing of the band you scan." };
    step.related = { "startHz", "stopHz" };
    out.push_back(step);

    auto vfo = base("vfo", "Receiver", SettingType::Enum);
    vfo.options = { { "", "The selected receiver", "Scans with whichever receiver is selected when the scan starts." } };
    for (const auto& n : vfos) vfo.options.push_back({ n, n, "" });
    vfo.defaultValue = "";
    vfo.help = { "Which receiver the scanner tunes.",
                 "The scanner moves one receiver's frequency and listens with it. With several receivers you can "
                 "keep one on a favourite station and let another scan.",
                 "That receiver follows the scan; you hear what it stops on.",
                 "Leave it on The selected receiver unless you use more than one receiver." };
    out.push_back(vfo);

    auto mode = base("levelMode", "Stop when", SettingType::Enum);
    mode.options = { { "auto", "Above the noise (automatic)", "Stops when a signal is Margin above the noise." },
                     { "squelch", "The squelch opens", "Uses the receiver's squelch level while its squelch is on." },
                     { "manual", "Above a level I set", "Stops when a signal is stronger than Level." } };
    mode.defaultValue = "auto";
    mode.help = { "How the scanner decides that a frequency has a signal on it.",
                  "Automatic measures the background noise in view and stops on anything Margin above it. The squelch "
                  "choice uses the level that mutes noise on the receiver (when its squelch is off it works like "
                  "automatic). The last choice uses a fixed signal level you set.",
                  "Changes which signals make the scan stop. Takes effect at once, also while scanning.",
                  "Leave it on automatic. If the scan stops on noise or on strong neighbouring stations, raise Margin." };
    mode.related = { "marginDb", "level" };
    out.push_back(mode);

    auto margin = base("marginDb", "Margin", SettingType::Float);
    margin.unit = "dB";
    margin.min = 3;
    margin.max = 30;
    margin.step = 1;
    margin.defaultValue = 16.0;
    margin.visibleWhen = "levelMode!='manual'";
    margin.help = { "How much stronger than the background noise a signal must be to stop the scan.",
                    "Measured in decibels (dB) above the noise floor, the level of the hiss between stations. Plain noise "
                    "has random peaks, so the level never goes below where those peaks reach plus 5 dB, whatever the margin.",
                    "A larger margin stops only on strong signals; a smaller one also on faint ones, and sometimes on noise.",
                    "Raise it when the scan stops on empty frequencies; lower it when it skips stations you can hear." };
    margin.related = { "levelMode" };
    out.push_back(margin);

    auto level = base("level", "Level", SettingType::Float);
    level.unit = "dBFS";
    level.min = -150;
    level.max = 0;
    level.step = 1;
    level.defaultValue = -50.0;
    level.visibleWhen = "levelMode=='manual'";
    level.help = { "The signal level that stops the scan, in dBFS (signal level relative to the strongest the radio can take).",
                   "0 dBFS is the loudest signal the radio can measure; real signals are far below, around -20 to -100.",
                   "Any frequency whose signal level reaches this value stops the scan.",
                   "Watch the signal level of a station you want and set Level a little below it." };
    level.related = { "levelMode" };
    out.push_back(level);

    auto dwell = base("dwellMs", "Settle time", SettingType::Int);
    dwell.unit = "ms";
    dwell.min = 50;
    dwell.max = 2000;
    dwell.step = 10;
    dwell.defaultValue = 250;
    dwell.help = { "How long the scanner waits after tuning before it measures.",
                   "After a retune the radio needs a moment before the spectrum shows the new frequencies.",
                   "Longer is slower but avoids reacting to stale measurements.",
                   "Raise it if the scan misses signals right after it jumps; otherwise leave it." };
    out.push_back(dwell);

    auto linger = base("lingerMs", "Linger time", SettingType::Int);
    linger.unit = "ms";
    linger.min = 0;
    linger.max = 10000;
    linger.step = 100;
    linger.defaultValue = 2000;
    linger.help = { "How long the scanner stays on a frequency after its signal ends.",
                    "Voice channels pause between sentences; lingering keeps you on the conversation instead of moving "
                    "on at the first pause.",
                    "The scan resumes this long after the signal falls below the level.",
                    "Raise it for slow conversations; lower it to move on faster." };
    out.push_back(linger);

    auto ratio = base("passbandRatio", "Measured width", SettingType::Float);
    ratio.unit = "%";
    ratio.min = 1;
    ratio.max = 100;
    ratio.step = 1;
    ratio.defaultValue = 10.0;
    ratio.help = { "How much of the receiver's bandwidth is checked for a signal, in percent.",
                   "The scanner looks for the strongest point in the middle part of the receiver's bandwidth. A small "
                   "share keeps a strong station next door from stopping the scan.",
                   "A larger share stops on signals that are slightly off the step; a smaller share is pickier.",
                   "Leave it at 10 % unless stations are missed because they sit between steps." };
    out.push_back(ratio);

    auto act = [&](const char* key, const char* label, std::array<const char*, 4> help) {
        auto a = base(key, label, SettingType::Action);
        a.help = { help[0], help[1], help[2], help[3] };
        out.push_back(a);
    };
    act("start", "Start scan", { "Starts scanning.", "The receiver jumps through the range and stops where it hears a signal.",
                                 "The receiver's frequency starts changing on its own.",
                                 "When the radio is running and you want to find what is on the air." });
    act("stop", "Stop scan", { "Stops scanning.", "The receiver stays on the frequency it is on.",
                               "The receiver stops changing frequency.", "When you have found what you want to hear." });
    act("skip", "Skip", { "Moves on from the frequency the scan stopped on.", "The scan continues with the next frequency.",
                          "The receiver jumps on at once.", "When the scan stopped on something you do not want to hear." });
    act("lockout", "Lock out", { "Skips this frequency until the scan stops.",
                                 "Useful for a frequency that is always busy, such as a data signal or interference. "
                                 "The frequency itself is locked out: a list channel on the same frequency with another "
                                 "mode is skipped too.",
                                 "The scan moves on and never stops here again during this scan.",
                                 "When the same unwanted frequency keeps stopping the scan." });

    auto readout = [&](const char* key, const char* label, SettingType type, const char* unit, const char* shortHelp) {
        auto r = base(key, label, type);
        r.unit = unit;
        r.readOnly = true;
        r.help.shortText = shortHelp;
        out.push_back(r);
    };
    readout("state", "Status", SettingType::String, "", "What the scanner is doing: idle, scanning or listening.");
    readout("currentHz", "Now checking", SettingType::Frequency, "Hz", "The frequency the scanner is on.");
    readout("activity", "Doing", SettingType::String, "",
            "What the scanner is doing right now, such as the frequencies it is checking for signals.");
    readout("hitSeq", "Signals found", SettingType::Int, "", "Counts up each time the scan stops on a signal.");
    readout("passes", "Passes", SettingType::Int, "", "How many times the scan has gone through the whole range.");
    readout("notice", "Message", SettingType::String, "", "Why the scan stopped, or advice such as raising the level.");
    return out;
}

struct Params {
    double startHz = 88e6, stopHz = 108e6, stepHz = 100000;
    std::string vfo;
    bool list = false;                 // target "list" (Phase 3b Task 3)
    std::vector<scan::Channel> channels;  // snapshot of setChannels at start
};

constexpr size_t kMaxChannels = 4096;
constexpr size_t kMaxLockouts = 4096;  // review M7
constexpr const char* kLockoutsFull =
    "Too many frequencies are locked out (4096). This one was skipped instead; clear the lock-outs to lock out more.";

}  // namespace

class ScannerModule : public ModuleManager::Instance {
public:
    ScannerModule(std::string instanceName) : name(std::move(instanceName)) {
        config.acquire();
        loadConfigLocked(config.conf);
        config.release(true);

        knownVfos = vfoNames();
        ownerRegistered = zeesdr::settings().registerOwner(name, makeDescriptors(knownVfos),
                                                           [this](const std::string& key, json& v) { return onSetting(key, v); });
        if (ownerRegistered) {
            pushValues();
            zeesdr::methods().registerMethod(name, "hits", [this](const json& p, json& r) { return hitsMethod(p, r); });
            zeesdr::methods().registerMethod(name, "setChannels", [this](const json& p, json& r) { return setChannelsMethod(p, r); });
            zeesdr::methods().registerMethod(name, "clearLockouts", [this](const json&, json&) {
                std::lock_guard<std::mutex> lk(mtx);
                lockouts.clear();
                return ZSE_OK;
            });
            // Test-only hook, registered only when the test harness sets ZEESDR_SCANNER_TEST_HOOKS=1 before zse_init:
            // "tuneWaitDelayMs" widens the window between tune()'s predicate check and its wait (review C1).
#ifdef ZEESDR_TESTING  // test hooks exist only in Debug builds (security review of 3b)
            char flag[4] = {};
            if (GetEnvironmentVariableA("ZEESDR_SCANNER_TEST_HOOKS", flag, sizeof flag) == 1 && flag[0] == '1') {
                zeesdr::methods().registerMethod(name, "_test", [this](const json& p, json& r) {
                    if (!p.is_object()) return ZSE_ERR_TYPE_MISMATCH;
                    if (p.contains("coverage")) {
                        // The positions examined in the last completed pass, as [first, last] ranges, and how many
                        // times that pass moved the centre
                        std::lock_guard<std::mutex> lk(mtx);
                        json ranges = json::array();
                        for (const auto& [lo, hi] : lastPassRanges) ranges.push_back(json::array({ lo, hi }));
                        r = { { "ranges", ranges }, { "centres", lastPassCentres } };
                        return ZSE_OK;
                    }
                    if (p.contains("tuneWaitDelayMs") && p["tuneWaitDelayMs"].is_number_integer())
                        tuneWaitDelayMs = std::clamp(p["tuneWaitDelayMs"].get<int>(), 0, 1000);
                    if (p.contains("noBackstop") && p["noBackstop"].is_boolean()) noBackstop = p["noBackstop"].get<bool>();
                    return ZSE_OK;
                });
            }
#endif
            publish("state", "idle", true);
            publish("notice", "", true);
            publish("hitSeq", 0, true);
            publish("passes", 0, true);
            publish("activity", "", true);
            // The receiver list follows the VFOs, and the removal of the scanned VFO is noted (a VFO removed and
            // created again in between two checks would otherwise look like a manual tune). Signal::unsubscribe does not
            // wait for a handler in flight, so the handler reaches the module only through `alive`, which the
            // destructor clears under its mutex.
            alive = std::make_shared<Alive>();
            alive->self = this;
            vfoSub = zeesdr::vfos().onChanged.subscribe([a = alive](const std::string& vfo) {
                std::lock_guard<std::mutex> lk(a->m);
                if (!a->self) return;
                if (!zeesdr::vfos().get(vfo)) a->self->noteVfoRemoved(vfo);
                a->self->refreshVfoOptions();
            });
        }
    }

    ~ScannerModule() {
        // Hard rule (engine.h): join the posting thread first, then cancel, then cancel again as a backstop
        stopWorker();
        if (alive) {
            zeesdr::vfos().onChanged.unsubscribe(vfoSub);
            std::lock_guard<std::mutex> lk(alive->m);
            alive->self = nullptr;
        }
        if (ownerRegistered) {
            zeesdr::methods().unregisterOwner(name);
            zeesdr::cancelEngineTasks(name);
            zeesdr::telemetry().clearOwner(name);
            zeesdr::settings().unregisterOwner(name);
        }
    }

    void postInit() { refreshVfoOptions(); }
    void enable() { enabled = true; }
    void disable() {
        stopWorker();
        enabled = false;
    }
    bool isEnabled() { return enabled; }

private:
    struct Alive {
        std::mutex m;
        ScannerModule* self = nullptr;
    };
    struct TuneResult {
        uint64_t ticket = 0;
        int result = 0;
        double offsetHz = 0, centerHz = 0;
        int64_t ns = 0;
        std::string warning;  // a list channel's mode or bandwidth the radio refused (review M1)
    };

    // ---- config ----
    static int levelModeFrom(const std::string& m) {
        return m == "manual" ? (int)scan::LevelMode::Manual : m == "squelch" ? (int)scan::LevelMode::Squelch : (int)scan::LevelMode::Auto;
    }
    void loadConfigLocked(json& c) {
        if (!c.is_object()) c = json::object();
        auto num = [&](const char* k, double def, double lo, double hi) {
            if (c.contains(k) && c[k].is_number()) {
                const double v = c[k].get<double>();
                if (std::isfinite(v)) return std::clamp(v, lo, hi);
            }
            return def;
        };
        params.startHz = std::round(num("startHz", 88e6, 0, 1e12));
        params.stopHz = std::round(num("stopHz", 108e6, 0, 1e12));
        params.stepHz = num("stepHz", 100000, 1, 1e7);
        params.vfo = c.contains("vfo") && c["vfo"].is_string() ? c["vfo"].get<std::string>() : "";
        params.list = c.contains("target") && c["target"].is_string() && c["target"].get<std::string>() == "list";
        levelMode = levelModeFrom(c.contains("levelMode") && c["levelMode"].is_string() ? c["levelMode"].get<std::string>() : "auto");
        marginDb = (float)num("marginDb", 16, 3, 30);
        manualDb = (float)num("level", -50, -150, 0);
        dwellMs = (int)num("dwellMs", 250, 50, 2000);
        lingerMs = (int)num("lingerMs", 2000, 0, 10000);
        passbandRatio = num("passbandRatio", 10, 1, 100);
        writeConfigLocked(c);
    }
    void writeConfigLocked(json& c) {
        c["startHz"] = params.startHz;
        c["stopHz"] = params.stopHz;
        c["stepHz"] = params.stepHz;
        c["vfo"] = params.vfo;
        c["target"] = params.list ? "list" : "range";
        c["levelMode"] = levelModeName();
        c["marginDb"] = marginDb.load();
        c["level"] = manualDb.load();
        c["dwellMs"] = dwellMs.load();
        c["lingerMs"] = lingerMs.load();
        c["passbandRatio"] = passbandRatio.load();
    }
    const char* levelModeName() const {
        switch ((scan::LevelMode)levelMode.load()) {
            case scan::LevelMode::Manual: return "manual";
            case scan::LevelMode::Squelch: return "squelch";
            default: return "auto";
        }
    }
    void saveConfig() {
        config.acquire();
        {
            std::lock_guard<std::mutex> lk(mtx);
            writeConfigLocked(config.conf);
        }
        config.release(true);
    }

    void pushValues() {
        std::vector<std::pair<const char*, json>> v;
        {
            std::lock_guard<std::mutex> lk(mtx);
            v = { { "target", params.list ? "list" : "range" }, { "startHz", params.startHz }, { "stopHz", params.stopHz }, { "stepHz", params.stepHz },
                  { "levelMode", levelModeName() }, { "marginDb", marginDb.load() }, { "level", manualDb.load() },
                  { "dwellMs", dwellMs.load() }, { "lingerMs", lingerMs.load() }, { "passbandRatio", passbandRatio.load() } };
        }
        for (auto& [k, val] : v) zeesdr::settings().setFromModule(name, k, val);
        refreshVfoOptions();
    }

    // The "vfo" options follow the VFOs (radio instances). Only a change of the name set touches the schema.
    void refreshVfoOptions() {
        if (!ownerRegistered) return;
        // One lock across reading the names and pushing the options (Phase 3c review): two refreshes on different
        // threads can never push an older name list after a newer one
        std::lock_guard<std::mutex> ol(optMtx);
        std::vector<std::string> names = vfoNames();
        if (names == knownVfos && optionsPushed) return;
        knownVfos = names;
        optionsPushed = true;
        std::string chosen;
        {
            std::lock_guard<std::mutex> lk(mtx);
            chosen = params.vfo;
        }
        // A saved receiver that does not exist (yet) shows as "" in the schema; the saved name is kept for its return
        const bool exists = chosen.empty() || std::find(names.begin(), names.end(), chosen) != names.end();
        zeesdr::settings().replaceDescriptors(name, makeDescriptors(names), { { "vfo", exists ? chosen : std::string() } });
    }

    void publish(const char* key, json v, bool now = false) {
        if (now) zeesdr::telemetry().publishNow(name, key, std::move(v));
        else zeesdr::telemetry().publish(name, key, std::move(v));
    }

    // ---- settings ----
    bool onSetting(const std::string& key, json& v) {
        if (key == "start") return startScan();
        if (key == "stop") {
            stopWorker();
            return true;
        }
        // `listening` and the request flags are read and written under wakeMtx on both sides (review S2), so a request
        // is accepted only while the worker is listening and cannot survive into the scan.
        if (key == "skip") {
            {
                std::lock_guard<std::mutex> lk(wakeMtx);
                if (!listening) return true;  // ignored while scanning (review I2): there is nothing to move on from
                skipReq = true;
            }
            wakeCv.notify_all();
            return true;
        }
        if (key == "lockout") {
            bool accepted;
            {
                std::lock_guard<std::mutex> lk(wakeMtx);
                accepted = listening;
                if (accepted) lockoutReq = true;
            }
            if (!accepted) {
                zeesdr::SettingsRegistry::rejectReason(kNothingToLockOut);
                return false;
            }
            wakeCv.notify_all();
            return true;
        }
        const bool geometry = key == "startHz" || key == "stopHz" || key == "stepHz" || key == "vfo" || key == "target";
        if (geometry && running) {
            zeesdr::SettingsRegistry::rejectReason(kStopFirst);
            return false;
        }
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (key == "startHz") params.startHz = v.get<double>();
            else if (key == "stopHz") params.stopHz = v.get<double>();
            else if (key == "stepHz") params.stepHz = v.get<double>();
            else if (key == "vfo") params.vfo = v.get<std::string>();
            else if (key == "target") params.list = v.get<std::string>() == "list";
            else if (key == "levelMode") levelMode = levelModeFrom(v.get<std::string>());
            else if (key == "marginDb") marginDb = v.get<float>();
            else if (key == "level") manualDb = v.get<float>();
            else if (key == "dwellMs") dwellMs = v.get<int>();
            else if (key == "lingerMs") lingerMs = v.get<int>();
            else if (key == "passbandRatio") passbandRatio = v.get<double>();
        }
        saveConfig();
        return true;
    }

    // Sets a wake flag under wakeMtx, then notifies (review C1: a flag set without the mutex can fall between the
    // worker's predicate check and its wait, and the wakeup is lost).
    void wake(std::atomic<bool>& flag) {
        {
            std::lock_guard<std::mutex> lk(wakeMtx);
            flag = true;
        }
        wakeCv.notify_all();
    }

    // vfos().onChanged (any thread): the scanned VFO is gone; the worker stops with "receiver removed".
    void noteVfoRemoved(const std::string& vfo) {
        std::lock_guard<std::mutex> lk(mtx);
        if (vfo == scannedVfo) vfoGone = true;
    }

    bool startScan() {
        std::lock_guard<std::mutex> wl(workerMtx);
        if (running) return true;
        if (worker.joinable()) worker.join();  // a scan that ended by itself
        if (!enabled) {
            zeesdr::SettingsRegistry::rejectReason(kDisabled);
            return false;
        }
        if (!zeesdr::Engine::isSourceRunning()) {
            zeesdr::SettingsRegistry::rejectReason(kNeedRadio);
            return false;
        }
        Params p;
        {
            std::lock_guard<std::mutex> lk(mtx);
            p = params;
        }
        if (p.list && p.channels.empty()) {
            zeesdr::SettingsRegistry::rejectReason(kNoChannels);
            return false;
        }
        if (!p.list && !(p.startHz < p.stopHz)) {
            zeesdr::SettingsRegistry::rejectReason(kBadRange);
            return false;
        }
        if (p.vfo.empty()) {
            auto sel = zeesdr::vfos().selected();
            if (!sel) {
                zeesdr::SettingsRegistry::rejectReason(kNeedReceiver);
                return false;
            }
            p.vfo = *sel;
        }
        else if (!zeesdr::vfos().get(p.vfo)) {
            zeesdr::SettingsRegistry::rejectReason("The receiver \xE2\x80\x9C" + p.vfo +
                                                   "\xE2\x80\x9D no longer exists. Pick another in the Scanner settings.");
            return false;
        }
        // A decoder's VFO is not a receiver (Phase 3c review): the scanner never moves it
        if (auto st = zeesdr::vfos().get(p.vfo); st && !st->selectable) {
            zeesdr::SettingsRegistry::rejectReason("\xE2\x80\x9C" + p.vfo +
                                                   "\xE2\x80\x9D is a decoder, not a receiver. Pick a receiver in the Scanner settings.");
            return false;
        }
        {
            std::lock_guard<std::mutex> lk(wakeMtx);
            stopReq = false;
            skipReq = false;
            lockoutReq = false;
        }
        {
            std::lock_guard<std::mutex> lk(mtx);
            lockouts.clear();  // "until the scan stops" (review I4)
            scannedVfo = p.vfo;
            vfoGone = false;
        }
        {
            std::lock_guard<std::mutex> lk(wakeMtx);
            listening = false;
        }
        running = true;
        publish("notice", "", true);
        publish("passes", 0, true);
        worker = std::thread([this, p] { run(p); });
        return true;
    }

    // Stops and joins the worker, then drops its pending tune. The caller holds the API mutex (a handler, the
    // destructor, disable), so no task of this owner is running.
    void stopWorker() {
        std::lock_guard<std::mutex> wl(workerMtx);
        wake(stopReq);
        if (worker.joinable() && worker.get_id() != std::this_thread::get_id()) worker.join();
        zeesdr::cancelEngineTasks(name);
        if (running.exchange(false)) {
            publish("state", "idle", true);
            publish("notice", "", true);
            publish("activity", "", true);  // owner bug (0.2.0-beta.6): the last sentence outlived a stop
        }
        listening = false;
    }

    // setChannels {"channels":[{"hz","bandwidthHz"?,"mode"?}]} -> {"accepted","rejected"}. The list replaces the stored
    // one; a running scan keeps the list it started with. Valid entries past kMaxChannels count as rejected.
    zse_status setChannelsMethod(const json& p, json& r) {
        if (!p.is_object() || !p.contains("channels") || !p["channels"].is_array()) return ZSE_ERR_TYPE_MISMATCH;
        std::vector<scan::Channel> list;
        int64_t rejected = 0;
        for (const json& e : p["channels"]) {
            scan::Channel ch;
            bool ok = e.is_object() && e.contains("hz") && e["hz"].is_number();
            if (ok) {
                ch.hz = e["hz"].get<double>();
                ok = std::isfinite(ch.hz) && ch.hz > 0 && ch.hz <= 1e12;
            }
            if (ok && e.contains("bandwidthHz") && !e["bandwidthHz"].is_null()) {
                const json& b = e["bandwidthHz"];
                ok = b.is_number() && std::isfinite(b.get<double>()) && b.get<double>() > 0 && b.get<double>() <= 1e9;
                if (ok) ch.bandwidthHz = b.get<double>();
            }
            if (ok && e.contains("mode") && !e["mode"].is_null()) {
                ok = e["mode"].is_string() && scan::validRadioMode(e["mode"].get<std::string>());
                if (ok) ch.mode = e["mode"].get<std::string>();
            }
            if (!ok || list.size() >= kMaxChannels) {
                rejected++;
                continue;
            }
            list.push_back(std::move(ch));
        }
        // Refused while scanning, like the other things that decide what is scanned (review M4). `running` is set and
        // cleared under the API lock by start/stop; a scan that ends by itself only clears it, which allows the call.
        if (running) {
            zeesdr::MethodRegistry::rejectReason(kStopFirst);
            return ZSE_ERR_REJECTED;
        }
        const auto accepted = (int64_t)list.size();
        {
            std::lock_guard<std::mutex> lk(mtx);
            params.channels = std::move(list);
        }
        r = { { "accepted", accepted }, { "rejected", rejected } };
        return ZSE_OK;
    }

    zse_status hitsMethod(const json& p, json& r) {
        int64_t since = 0;
        if (!p.is_null()) {
            if (!p.is_object()) return ZSE_ERR_TYPE_MISMATCH;
            if (p.contains("sinceSeq")) {
                const json& s = p["sinceSeq"];
                if (!s.is_number()) return ZSE_ERR_TYPE_MISMATCH;
                const double d = s.get<double>();
                if (!std::isfinite(d)) return ZSE_ERR_OUT_OF_RANGE;
                since = (int64_t)std::clamp(d, 0.0, 9e15);  // a negative sinceSeq means "everything" (review M4)
            }
        }
        std::vector<scan::Hit> hs;
        int64_t first, last;
        {
            std::lock_guard<std::mutex> lk(mtx);
            hs = hits.since(since);
            first = hits.firstSeq();
            last = hits.lastSeq();
        }
        json arr = json::array();
        for (const auto& h : hs)
            arr.push_back({ { "seq", h.seq }, { "hz", h.hz }, { "dbfs", h.dbfs }, { "index", h.index }, { "whenMs", h.whenMs } });
        r = { { "hits", arr }, { "firstSeq", first }, { "lastSeq", last } };
        return ZSE_OK;
    }

    // ---- worker ----
    // Sleeps up to ms. While listening it wakes early on skip and lock-out too; otherwise only on stop (review I2:
    // a flag that is not consumed outside Listen must not turn the pause into a spin).
    void pause(int ms, bool listeningNow) {
        std::unique_lock<std::mutex> lk(wakeMtx);
        wakeCv.wait_for(lk, std::chrono::milliseconds(ms), [&] {
            return stopReq.load() || (listeningNow && (skipReq.load() || lockoutReq.load()));
        });
    }

    // Runs Engine::tuneVfoExact as an engine task and waits for its result, or for a stop (then nullopt).
    // A list channel's mode and bandwidth are set on the radio in the same task, before the retune (3b Task 3). Review
    // M1: a refused mode or bandwidth is reported (TuneResult::warning; the radio keeps its own), and when the tune
    // fails the radio's previous mode and bandwidth are put back, so a channel that is not tuned changes nothing.
    std::optional<TuneResult> tune(const std::string& vfo, double hz, std::optional<std::string> mode = std::nullopt,
                                   std::optional<double> bandwidthHz = std::nullopt, std::optional<double> centreHz = std::nullopt) {
        const uint64_t ticket = ++tuneTicket;
        zeesdr::postEngineTask(name, [this, vfo, hz, ticket, mode, bandwidthHz, centreHz] {
            TuneResult r;
            r.ticket = ticket;
            const std::optional<json> oldMode = mode ? zeesdr::settings().get(vfo, "mode") : std::nullopt;
            const std::optional<json> oldBw = (mode || bandwidthHz) ? zeesdr::settings().get(vfo, "bandwidth") : std::nullopt;
            if (mode && zeesdr::settings().set(vfo, "mode", *mode) != zeesdr::SetResult::Ok)
                r.warning = "The radio can't use the mode " + *mode + " for " + mhz(hz) + "; it keeps its own.";
            if (bandwidthHz && zeesdr::settings().set(vfo, "bandwidth", *bandwidthHz) != zeesdr::SetResult::Ok) {
                auto m = zeesdr::settings().get(vfo, "mode");
                r.warning = "The radio can't use a bandwidth of " + khz(*bandwidthHz) + " in " +
                            (m && m->is_string() ? m->get<std::string>() : std::string("this mode")) + " for " + mhz(hz) +
                            "; it keeps its own.";
            }
            // A movable centre placed by the scanner first (scan::placeCentre); the VFO then lands inside the band
            if (centreHz) zeesdr::Engine::tuneVfoExact("", *centreHz);
            r.result = zeesdr::Engine::tuneVfoExact(vfo, hz);
            if (r.result != zeesdr::Engine::OK) {
                if (oldMode) zeesdr::settings().set(vfo, "mode", *oldMode);
                if (oldBw) zeesdr::settings().set(vfo, "bandwidth", *oldBw);
            }
            auto st = zeesdr::vfos().get(vfo);
            r.offsetHz = st ? st->offsetHz : NAN;
            r.centerHz = zeesdr::vfos().viewCenterHz.load();
            r.ns = qpcNs();
            {
                std::lock_guard<std::mutex> lk(wakeMtx);
                tuneDone = r;
            }
            wakeCv.notify_all();
        });
        // Every wake flag is set under wakeMtx (wake()), so no notify is lost; the 100 ms timeout is a backstop
        // (review C1). Test hooks: tuneWaitDelayMs sleeps between the predicate check and the wait WITH wakeMtx held.
        // That is the window a lost wakeup needs: a stop set without the mutex lands in it and its notify is lost, while
        // with wake() the setter blocks on wakeMtx until the wait has released it. noBackstop waits without the
        // timeout, so a lost wakeup hangs the test instead of being hidden by the 100 ms backstop.
        std::unique_lock<std::mutex> lk(wakeMtx);
        while (!(stopReq.load() || tuneDone.ticket == ticket)) {
#ifdef ZEESDR_TESTING
            if (const int d = tuneWaitDelayMs.load()) std::this_thread::sleep_for(std::chrono::milliseconds(d));
            if (noBackstop) wakeCv.wait(lk);
            else wakeCv.wait_for(lk, std::chrono::milliseconds(100));
#else
            wakeCv.wait_for(lk, std::chrono::milliseconds(100));
#endif
        }
        if (stopReq) return std::nullopt;
        return tuneDone;
    }

    // Ends the scan from the worker itself (the thread is joined by the next start, a stop or the destructor).
    void finish(const std::string& notice) {
        {
            std::lock_guard<std::mutex> lk(wakeMtx);
            listening = false;
        }
        running = false;
        // The reason first: whoever sees "idle" can read why (a reader polling state, then notice, raced between them)
        publish("notice", notice, true);
        publish("state", "idle", true);
        publish("activity", "", true);
    }

    void run(Params p) {
        const std::string vfo = p.vfo;
        publish("state", "scanning", true);
        double pos = p.startHz;
        int passes = 0;
        int64_t skipped = 0;
        // Pass accounting (review I1, M3): positions tuned, and positions examined / found quiet, in this pass
        int64_t tunedThisPass = 0, visitedThisPass = 0, quietThisPass = 0;
        // What a pass examined (test hook "_test" {"coverage"}) and how often it moved the centre
        std::vector<std::pair<double, double>> passRanges;
        int centresThisPass = 0;
        bool busyShown = false, nothingReachable = false;
        bool haveTune = false;
        double expOffset = NAN, expCenter = NAN, expBand = NAN;
        int64_t retuneNs = 0;
        enum class Phase { Tune, Search, Confirm, Listen };
        // List mode (3b Task 3): each channel is tuned and its own level measured (Confirm), with no search
        const Phase scanPhase = p.list ? Phase::Confirm : Phase::Search;
        Phase phase = Phase::Tune, afterTune = scanPhase;
        scan::ChannelCursor cursor = scan::ChannelCursor::fromList(p.channels);
        size_t chIdx = 0;
        bool pickNext = true;  // list mode: the next Tune moves to the next channel (false: tune the current one again)
        int64_t lastSeq = -1;
        uint32_t gen = 0;
        std::vector<float> buf;
        zse_fft_slot_header hdr{};
        auto lastActive = std::chrono::steady_clock::now();
        std::string lastNotice;
        auto notice = [&](const std::string& n) {
            lastNotice = n;
            publish("notice", n, true);
        };

        auto wrap = [&] {
            passes++;
            publish("passes", passes, true);
            if (tunedThisPass == 0) nothingReachable = true;  // a whole pass without one reachable position or channel
            // Busy only after a full pass in which every visited position was active; shown once, cleared once
            const bool allBusy = visitedThisPass > 0 && quietThisPass == 0;
            if (allBusy && !busyShown) {
                notice(kBusy);
                busyShown = true;
            }
            else if (!allBusy && busyShown) {
                busyShown = false;
                if (lastNotice == kBusy) notice("");
            }
            if (skipped > 0)
                notice(p.list ? "Skipped " + std::to_string(skipped) + (skipped == 1 ? " channel" : " channels") +
                                    " of the list that the radio can't reach now."
                              : "Skipped " + std::to_string(skipped) + " frequencies of the range that the radio can't reach now.");
            skipped = 0;
            tunedThisPass = visitedThisPass = quietThisPass = 0;
            {
                std::lock_guard<std::mutex> lk(mtx);
                lastPassRanges = passRanges;
                lastPassCentres = centresThisPass;
            }
            passRanges.clear();
            centresThisPass = 0;
            if (!p.list) pos = p.startHz;
        };
        auto advance = [&] {
            if (p.list) {
                pickNext = true;
                return;
            }
            bool wrapped = false;
            pos = scan::nextPosition(pos, p.startHz, p.stopHz, p.stepHz, wrapped);
            if (wrapped) wrap();
        };
        auto toScanning = [&] {
            {
                std::lock_guard<std::mutex> lk(wakeMtx);
                listening = false;  // first, under the same lock the handlers check it with (review S2)
                skipReq = false;    // review I2: no stale request survives into the scan
                lockoutReq = false;
            }
            publish("state", "scanning", true);
            afterTune = scanPhase;
            phase = Phase::Tune;
        };
        // The newest frame that passes the gate (ruling I5); false (after a short pause) when there is none yet.
        auto frame = [&](scan::Frame& f) {
            const zse_fft_ring* r = zeesdr::fftRing().header();
            const uint32_t g = std::atomic_ref<const volatile uint32_t>(r->generation).load();
            if (g != gen) {  // a reallocated ring: start over in it
                gen = g;
                lastSeq = -1;
            }
            const int64_t ws = std::atomic_ref<const volatile int64_t>(r->write_seq).load();
            if (ws >= 0 && ws != lastSeq) {
                lastSeq = ws;
                if (zeesdr::FftRing::readFrom(r, ws, buf, hdr) &&
                    scan::acceptFrame(hdr.center_hz, hdr.timestamp_ns, expCenter, retuneNs, dwellMs.load())) {
                    f = scan::Frame{ buf.data(), hdr.bins, hdr.center_hz, hdr.sample_rate };
                    return true;
                }
            }
            pause(20, phase == Phase::Listen);
            return false;
        };
        // Auto: the noise floor raised to where plain noise peaks over the measured width, plus the margin
        auto levelFor = [&](const scan::Frame& f, double widthHz) -> float {
            std::optional<float> squelch;
            const auto mode = (scan::LevelMode)levelMode.load();
            if (mode == scan::LevelMode::Squelch) {
                auto on = zeesdr::settings().get(vfo, "squelchEnabled");
                auto lvl = zeesdr::settings().get(vfo, "squelchLevel");
                if (on && on->is_boolean() && on->get<bool>() && lvl && lvl->is_number()) squelch = lvl->get<float>();
            }
            const float floorDb = scan::noiseFloor(std::span<const float>(f.bins, f.count));
            return scan::effectiveLevel(mode, scan::autoLevel(floorDb, scan::binsIn(f, widthHz), marginDb.load()), 0.0f, squelch,
                                        manualDb.load());
        };
        // The receiver's signal on a frame: meter::vfoSignalInfo over the measured width at the VFO's passband centre.
        auto strength = [&](const scan::Frame& f, double widthHz) -> double {
            auto st = zeesdr::vfos().get(vfo);
            if (!st) return -INFINITY;
            const double absCenter = zeesdr::vfos().viewCenterHz.load() + zeesdr::tuning::centerOffsetOf(*st);
            float s = 0, snr = 0;
            if (zeesdr::meter::vfoSignalInfo(f.bins, (uint32_t)f.count, f.spanHz, absCenter - f.centerHz, widthHz, s, snr)) return s;
            return scan::peakIn(f, absCenter - widthHz / 2, absCenter + widthHz / 2);
        };

        while (!stopReq) {
            if (nothingReachable) return finish(kNothingReachable);
            // Stop reasons, checked between steps (our own tunes update the expected offset and centre)
            if (!zeesdr::Engine::isSourceRunning()) return finish(kStoppedRadio);
            const auto st = zeesdr::vfos().get(vfo);
            bool gone;
            {
                std::lock_guard<std::mutex> lk(mtx);
                gone = vfoGone;
            }
            if (!st || gone) return finish(kStoppedReceiver);
            const double band = zeesdr::vfos().viewBandwidthHz.load();
            if (haveTune && band != expBand) {
                // A sample-rate change re-clamps the VFO: not a manual tune (review M1). Tune again where we were.
                haveTune = false;
                toScanning();
                continue;
            }
            if (haveTune && (std::fabs(st->offsetHz - expOffset) > 1.0 || std::fabs(zeesdr::vfos().viewCenterHz.load() - expCenter) > 1.0))
                return finish(kStoppedByHand);
            // List mode measures the receiver's own level over its whole bandwidth (a channel is tuned exactly)
            const double width = p.list ? st->bandwidthHz : st->bandwidthHz * passbandRatio.load() / 100.0;
            // Where the passband centre lies relative to the tuned frequency (review M2: USB/LSB/CW)
            const double shift = zeesdr::tuning::centerOffsetOf(*st) - st->offsetHz;

            switch (phase) {
                case Phase::Tune: {
                    if (p.list) {
                        if (pickNext) {
                            std::vector<double> locks;
                            {
                                std::lock_guard<std::mutex> lk(mtx);
                                locks = lockouts;
                            }
                            const bool fixed = zeesdr::vfos().centerFrequencyLocked.load();
                            const double c = zeesdr::vfos().viewCenterHz.load();
                            const auto curMode = zeesdr::settings().get(vfo, "mode");
                            // Review M2: the engine's own fixed-centre plan, on the channel's geometry (its mode's
                            // reference point and bandwidth): reachable when the VFO would land exactly on it
                            auto reachable = [&](const scan::Channel& ch) {
                                if (!fixed) return true;  // the engine retunes the centre
                                zeesdr::VfoState v = *st;
                                if (ch.mode && !(curMode && curMode->is_string() && curMode->get<std::string>() == *ch.mode)) {
                                    v.reference = scan::modeReference(*ch.mode);
                                    v.bandwidthHz = scan::modeDefaultBandwidth(*ch.mode);  // the radio's saved one is not known here
                                }
                                if (ch.bandwidthHz) v.bandwidthHz = *ch.bandwidthHz;
                                v.offsetHz = ch.hz - c;
                                const zeesdr::tuning::Geometry g{ c, band, 0, 0, v.offsetHz, zeesdr::tuning::centerOffsetOf(v), v.bandwidthHz };
                                const auto plan = zeesdr::tuning::planLocked(g, ch.hz);
                                return plan.has_value() && std::fabs(c + plan->vfoGeneralOffsetHz - ch.hz) <= 1.0;
                            };
                            auto locked = [&](double hz) {
                                return std::any_of(locks.begin(), locks.end(), [&](double l) { return std::fabs(l - hz) <= 1.0; });
                            };
                            const auto i = cursor.next(reachable, locked);
                            scan::ChannelCursor::Summary sum;
                            if (cursor.passCompleted(sum)) {
                                skipped = sum.unreachable;
                                wrap();
                                if (nothingReachable) return finish(kNoChannelReachable);
                            }
                            if (!i) return finish(kNoChannelReachable);
                            chIdx = *i;
                            pos = cursor.at(chIdx).hz;
                            pickNext = false;
                        }
                        const scan::Channel& ch = cursor.at(chIdx);
                        auto r = tune(vfo, ch.hz, ch.mode, ch.bandwidthHz);
                        if (!r) return;
                        if (r->result != zeesdr::Engine::OK) {
                            // Review M3: one channel the radio can't tune is skipped and counted; the scan stops only
                            // when a whole pass reaches none (wrap: tunedThisPass == 0)
                            cursor.markUnreachable();
                            pickNext = true;
                            continue;
                        }
                        if (!r->warning.empty() && r->warning != lastNotice) notice(r->warning);
                        tunedThisPass++;
                        haveTune = true;
                        expOffset = r->offsetHz;
                        expCenter = r->centerHz;
                        expBand = zeesdr::vfos().viewBandwidthHz.load();
                        retuneNs = r->ns;
                        publish("currentHz", ch.hz);
                        phase = afterTune;
                        break;
                    }
                    if (zeesdr::vfos().centerFrequencyLocked.load()) {
                        // A fixed centre (a recording): positions whose passband leaves the band are skipped and counted
                        const double c = zeesdr::vfos().viewCenterHz.load();
                        const double lo = c - band / 2 + st->bandwidthHz / 2 - shift, hi = c + band / 2 - st->bandwidthHz / 2 - shift;
                        if (lo > p.stopHz || hi < p.startHz || hi < lo) return finish(kNothingReachable);
                        if (pos < lo) {
                            const double k = std::ceil((lo - pos) / p.stepHz);
                            skipped += (int64_t)k;
                            pos += k * p.stepHz;
                        }
                        if (pos > hi || pos > p.stopHz) {
                            if (pos <= p.stopHz) skipped += (int64_t)std::floor((p.stopHz - pos) / p.stepHz) + 1;
                            wrap();
                            continue;
                        }
                    }
                    // A movable centre (a live radio): put the band where it shows as much of the range as possible
                    // (owner bug, 0.2.0-beta.3: normal tuning put each position at the far edge of the band)
                    std::optional<double> centre;
                    const double before = zeesdr::vfos().viewCenterHz.load();
                    if (!zeesdr::vfos().centerFrequencyLocked.load() && scan::needsPlacement(pos, before, band, st->bandwidthHz, shift))
                        centre = scan::placeCentre(pos, p.startHz, p.stopHz, p.stepHz, band, st->bandwidthHz, shift);
                    auto r = tune(vfo, pos, std::nullopt, std::nullopt, centre);
                    if (!r) return;
                    if (r->result == zeesdr::Engine::OK && std::fabs(r->centerHz - before) > 1.0) centresThisPass++;
                    if (r->result == zeesdr::Engine::ERR_CENTER_LOCKED) {
                        skipped++;
                        advance();
                        continue;
                    }
                    if (r->result != zeesdr::Engine::OK) {
                        // The receiver was removed while the tune was queued: say so (Phase 3c), not "couldn't tune"
                        bool gone;
                        {
                            std::lock_guard<std::mutex> lk(mtx);
                            gone = vfoGone;
                        }
                        if (gone || !zeesdr::vfos().get(vfo)) return finish(kStoppedReceiver);
                        return finish("Scan stopped: the radio couldn't tune to " + mhz(pos) + ".");
                    }
                    tunedThisPass++;
                    haveTune = true;
                    expOffset = r->offsetHz;
                    expCenter = r->centerHz;
                    expBand = zeesdr::vfos().viewBandwidthHz.load();
                    retuneNs = r->ns;
                    publish("currentHz", pos);
                    phase = afterTune;
                    break;
                }
                case Phase::Search: {
                    scan::Frame f;
                    if (!frame(f)) break;
                    const float lvl = levelFor(f, width);
                    std::vector<double> locks;
                    {
                        std::lock_guard<std::mutex> lk(mtx);
                        locks = lockouts;
                    }
                    const scan::Search s = scan::findSignalUp(f, pos, p.stopHz, p.stepHz, width, lvl, locks, shift);
                    visitedThisPass += s.quiet + (s.found ? 1 : 0);
                    if (!std::isnan(s.firstChecked)) {
                        passRanges.emplace_back(s.firstChecked, s.lastChecked);
                        publish("activity", "Checking " + mhzSpan(s.firstChecked, s.lastChecked) + " for signals\xE2\x80\xA6");
                    }
                    quietThisPass += s.quiet;
                    if (s.found) {
                        const bool here = std::fabs(*s.found - pos) < 0.5;
                        pos = *s.found;
                        afterTune = Phase::Confirm;
                        phase = here ? Phase::Confirm : Phase::Tune;
                    }
                    else if (s.reachedStop) {
                        wrap();
                        phase = Phase::Tune;
                    }
                    else {
                        // Nothing more in view: tune past it (the engine retunes the centre)
                        bool wrapped = false;
                        pos = scan::nextPosition(std::isnan(s.lastChecked) ? pos : s.lastChecked, p.startHz, p.stopHz, p.stepHz, wrapped);
                        if (wrapped) wrap();
                        phase = Phase::Tune;
                    }
                    break;
                }
                case Phase::Confirm: {
                    scan::Frame f;
                    if (!frame(f)) break;
                    publish("activity", "Checking the signal on " + mhzSpan(pos, pos) + "\xE2\x80\xA6");
                    const double sdb = strength(f, width);
                    if (p.list) visitedThisPass++;  // range mode counts its visits in the search
                    if (sdb >= levelFor(f, width)) {
                        int64_t seq;
                        {
                            std::lock_guard<std::mutex> lk(mtx);
                            const int64_t index = p.list ? (int64_t)chIdx : (int64_t)std::llround((pos - p.startHz) / p.stepHz);
                            hits.push(pos, (float)sdb, index, unixMs());
                            seq = hits.lastSeq();
                        }
                        // Skip and lock-out are accepted only while listening, so none is pending here (review M6)
                        {
                            std::lock_guard<std::mutex> lk(wakeMtx);
                            listening = true;
                        }
                        publish("state", "listening", true);
                        publish("activity", "Listening to " + mhzSpan(pos, pos) + ".", true);
                        publish("hitSeq", seq, true);
                        lastActive = std::chrono::steady_clock::now();
                        phase = Phase::Listen;
                    }
                    else {
                        quietThisPass++;  // the search's find did not hold up
                        advance();
                        toScanning();
                    }
                    break;
                }
                case Phase::Listen: {
                    if (lockoutReq.exchange(false)) {
                        // Lock-outs are matched by frequency only (within 1 Hz), whatever the mode or list they came
                        // from, and are capped (review M7): past the cap the request acts as a skip, with a notice
                        bool full;
                        {
                            std::lock_guard<std::mutex> lk(mtx);
                            full = lockouts.size() >= kMaxLockouts;
                            if (!full) lockouts.push_back(pos);
                        }
                        if (full) notice(kLockoutsFull);
                        advance();
                        toScanning();
                        break;
                    }
                    if (skipReq.exchange(false)) {
                        advance();
                        toScanning();
                        break;
                    }
                    scan::Frame f;
                    if (!frame(f)) break;
                    const auto now = std::chrono::steady_clock::now();
                    if (strength(f, width) >= levelFor(f, width)) lastActive = now;
                    else if (now - lastActive >= std::chrono::milliseconds(lingerMs.load())) {
                        advance();
                        toScanning();
                    }
                    break;
                }
            }
        }
    }

    std::string name;
    bool enabled = true;
    bool ownerRegistered = false;

    std::mutex mtx;  // guards params, lockouts and hits; never held while calling the registry or joining
    Params params;
    std::vector<double> lockouts;
    std::vector<std::pair<double, double>> lastPassRanges;  // test hook "coverage"; guarded by mtx
    int lastPassCentres = 0;
    std::string scannedVfo;  // the VFO of the running scan (mtx)
    bool vfoGone = false;    // it was removed while scanning (mtx)
    scan::HitRing hits;
    std::atomic<int> levelMode{ (int)scan::LevelMode::Auto };
    std::atomic<float> marginDb{ 16 }, manualDb{ -50 };
    std::atomic<int> dwellMs{ 250 }, lingerMs{ 2000 };
    std::atomic<double> passbandRatio{ 10 };

    std::mutex optMtx;  // guards knownVfos and optionsPushed
    std::vector<std::string> knownVfos;
    bool optionsPushed = false;
    std::shared_ptr<Alive> alive;
    uint64_t vfoSub = 0;

    std::mutex workerMtx;  // guards starting and joining `worker` (review M7)
    std::thread worker;
    std::atomic<int> tuneWaitDelayMs{ 0 };  // test hooks ("_test" method)
    std::atomic<bool> noBackstop{ false };
    std::atomic<bool> running{ false }, stopReq{ false }, skipReq{ false }, lockoutReq{ false }, listening{ false };
    std::mutex wakeMtx;  // guards tuneDone; the worker waits on wakeCv with it
    std::condition_variable wakeCv;
    std::atomic<uint64_t> tuneTicket{ 0 };
    TuneResult tuneDone;
};

MOD_EXPORT void _INIT_() {
    config.setPath(core::args["root"].s() + "/scanner_config.json");
    config.load(json::object());
    config.enableAutoSave();
}

MOD_EXPORT ModuleManager::Instance* _CREATE_INSTANCE_(std::string name) {
    return new ScannerModule(name);
}

MOD_EXPORT void _DELETE_INSTANCE_(void* instance) {
    delete (ScannerModule*)instance;
}

MOD_EXPORT void _END_() {
    config.disableAutoSave();
    config.save();
}
