// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR-own Satellite Predictor module (Phase 4c Task 3): a thin wrapper that exposes the pure orbit library
// (engine/zeesdr/orbit: TLE parser, SGP4/SDP4, look angles, Doppler, pass finder) through zse_call.
//
// It has no VFO, no DSP block, no thread and no settings to change (two read-only status rows), so it costs nothing. The constructor registers the methods
// (like every ZeeSDR module), so they answer even while the module instance is switched off: the shell does not need to
// enable it first. The set of orbits and the observer's place live in memory only; the TLE text is not kept after parsing,
// and neither the text nor the place is ever logged (log lines carry counts only).
//
// Method contract (docs/superpowers/plans/2026-11-22-phase4c-pass-prediction.md, "Shared contracts"):
//   load {text, maxSats}   setObserver {lat, lon, altM}   passes {ids, from, hours, minElevation}
//   look {id, time, downlinkHz}   track {id, from, to, stepS}   info {}
#define NOMINMAX
#include <module.h>
#include <config.h>
#include <core.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>
#include <zeesdr/engine.h>
#include <zeesdr/methods/method_registry.h>
#include <zeesdr/orbit/frames.h>
#include <zeesdr/orbit/passes.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/telemetry/telemetry.h>

SDRPP_MOD_INFO{
    /* Name:            */ "satellite_predictor",
    /* Description:     */ "Satellite pass prediction (SGP4)",
    /* Author:          */ "ZeeSDR",
    /* Version:         */ 0, 1, 0,
    /* Max instances    */ 1
};

ConfigManager config;

namespace {

using nlohmann::json;
namespace orb = zeesdr::orbit;

constexpr size_t kMaxText = orb::kMaxTleText;  // 256 KiB
constexpr int kMaxSatsCap = 64;
constexpr size_t kMaxIdsPerCall = 32;
constexpr int kPassesBudgetMs = 5000;  // one passes call stops after this long and returns what it has
constexpr size_t kMaxTrackPoints = 720;
constexpr double kMaxTrackSeconds = 6 * 3600.0;

zse_status refuse(const std::string& sentence) {
    zeesdr::MethodRegistry::rejectReason(sentence);
    return ZSE_ERR_REJECTED;
}

// A JSON number inside [lo, hi]; false when missing (and !required), wrong type or out of range.
struct Num {
    bool present = false;
    double value = 0;
};
// returns an empty string on success, otherwise the sentence to refuse with
std::string getNumber(const json& p, const char* key, double lo, double hi, bool required, double fallback, double& out, bool integral = false) {
    out = fallback;
    if (!p.is_object() || !p.contains(key) || p[key].is_null()) {
        if (required) return std::string("Missing value: ") + key + ".";
        return {};
    }
    const json& v = p[key];
    if (!v.is_number()) return std::string("The value for ") + key + " must be a number.";
    const double d = v.get<double>();
    if (!std::isfinite(d) || d < lo || d > hi) return std::string("The value for ") + key + " is out of range.";
    if (integral && d != std::floor(d)) return std::string("The value for ") + key + " must be a whole number.";
    out = d;
    return {};
}

std::string getTime(const json& p, const char* key, int64_t& out) {
    if (!p.is_object() || !p.contains(key) || !p[key].is_string()) return std::string("Missing time: ") + key + ".";
    if (!orb::parseIsoUtc(p[key].get_ref<const std::string&>(), out)) return std::string("The time ") + key + " must look like 2026-11-22T10:30:00Z.";
    return {};
}

double round3(double v) { return std::round(v * 1000.0) / 1000.0; }

struct Entry {
    orb::Satellite sat;
    int32_t id = 0;
    int64_t epochUnix = 0;
};

// Read-only status rows only: the module has nothing to configure (the place and the data live in the shell).
std::vector<zeesdr::SettingDescriptor> makeDescriptors() {
    std::vector<zeesdr::SettingDescriptor> out;
    auto readout = [&](const char* key, const char* label, zeesdr::SettingType type, const char* shortHelp) {
        zeesdr::SettingDescriptor d;
        d.key = key;
        d.group = "Satellite predictor";
        d.label = label;
        d.type = type;
        d.tier = zeesdr::Tier::Advanced;
        d.readOnly = true;
        d.help.shortText = shortHelp;
        out.push_back(d);
    };
    readout("orbitCount", "Satellites loaded", zeesdr::SettingType::Int, "How many satellite orbits are loaded for pass prediction.");
    readout("newestEpoch", "Newest orbit data", zeesdr::SettingType::String, "The date of the newest orbit data loaded (UTC).");
    return out;
}

}  // namespace

class SatellitePredictorModule : public ModuleManager::Instance {
public:
    explicit SatellitePredictorModule(std::string instanceName) : name(std::move(instanceName)) {
        ownerRegistered = zeesdr::settings().registerOwner(name, makeDescriptors(), [](const std::string&, json&) { return false; });
        if (!ownerRegistered) return;
        zeesdr::settings().setFromModule(name, "orbitCount", 0);
        zeesdr::settings().setFromModule(name, "newestEpoch", "");
        auto& m = zeesdr::methods();
        m.registerMethod(name, "load", [this](const json& p, json& r) { return doLoad(p, r); });
        m.registerMethod(name, "setObserver", [this](const json& p, json& r) { return doSetObserver(p, r); });
        m.registerMethod(name, "passes", [this](const json& p, json& r) { return doPasses(p, r); });
        m.registerMethod(name, "look", [this](const json& p, json& r) { return doLook(p, r); });
        m.registerMethod(name, "track", [this](const json& p, json& r) { return doTrack(p, r); });
        m.registerMethod(name, "info", [this](const json& p, json& r) { return doInfo(p, r); });
#ifdef ZEESDR_TESTING
        m.registerMethod(name, "_test", [this](const json&, json& r) {
            std::lock_guard<std::mutex> lk(mtx);
            r = { { "runningBlocks", 0 }, { "threads", 0 }, { "count", sats.size() }, { "hasObserver", observer.has_value() } };
            return ZSE_OK;
        });
#endif
    }

    ~SatellitePredictorModule() {
        if (ownerRegistered) {
            zeesdr::methods().unregisterOwner(name);  // waits for a call in flight
            zeesdr::cancelEngineTasks(name);
            zeesdr::settings().unregisterOwner(name);
        }
    }

    void postInit() {}
    void enable() { enabled = true; }    // nothing to start: no thread, no VFO, no block
    void disable() { enabled = false; }
    bool isEnabled() { return enabled; }

private:
    // ---- load -------------------------------------------------------------------------------------------------------
    zse_status doLoad(const json& p, json& r) {
        if (!p.is_object() || !p.contains("text") || !p["text"].is_string()) return refuse("Missing satellite data text.");
        const std::string& text = p["text"].get_ref<const std::string&>();
        if (text.size() > kMaxText) return refuse("The satellite data is too large (the limit is 256 KiB).");
        double maxSats;
        if (auto e = getNumber(p, "maxSats", 1, kMaxSatsCap, false, kMaxSatsCap, maxSats, true); !e.empty()) return refuse(e);

        orb::TleTextResult parsed = orb::parseTleText(text, static_cast<size_t>(maxSats));
        std::vector<Entry> fresh;
        int rejected = parsed.rejected;
        for (const orb::Tle& t : parsed.records) {
            Entry e;
            if (!orb::sgp4Init(t, e.sat)) {
                rejected++;
                continue;
            }
            e.id = t.catalogNumber;
            e.epochUnix = static_cast<int64_t>(std::floor(orb::unixFromJulian(orb::JulianDate{ e.sat.jdEpochWhole, e.sat.jdEpochFrac })));
            fresh.push_back(e);
        }
        std::sort(fresh.begin(), fresh.end(), [](const Entry& a, const Entry& b) { return a.id < b.id; });
        json ids = json::array();
        std::string newest, oldest;
        if (!fresh.empty()) {
            int64_t hi = fresh[0].epochUnix, lo = fresh[0].epochUnix;
            for (const Entry& e : fresh) {
                ids.push_back(e.id);
                hi = std::max(hi, e.epochUnix);
                lo = std::min(lo, e.epochUnix);
            }
            newest = orb::formatIsoUtc(hi);
            oldest = orb::formatIsoUtc(lo);
        }
        const int accepted = static_cast<int>(fresh.size());
        if (accepted > 0) {  // a load that accepts nothing (a garbage or empty body) changes nothing: the previous set stays
            std::lock_guard<std::mutex> lk(mtx);
            sats = std::move(fresh);
            newestIso = newest;
            oldestIso = oldest;
        }
        if (accepted > 0) {
            zeesdr::settings().setFromModule(name, "orbitCount", accepted);
            zeesdr::settings().setFromModule(name, "newestEpoch", newest);
        }
        flog::info("Satellite Predictor: loaded {0} orbits, {1} rejected", accepted, rejected);  // counts only
        r = { { "accepted", accepted }, { "rejected", rejected }, { "newest", newest }, { "oldest", oldest }, { "ids", ids } };
        if (accepted == 0) r["unchanged"] = true;
        return ZSE_OK;
    }

    // ---- setObserver ------------------------------------------------------------------------------------------------
    zse_status doSetObserver(const json& p, json& r) {
        double lat, lon, alt;
        if (auto e = getNumber(p, "lat", -90, 90, true, 0, lat); !e.empty()) return refuse(e);
        if (auto e = getNumber(p, "lon", -180, 180, true, 0, lon); !e.empty()) return refuse(e);
        if (auto e = getNumber(p, "altM", -500, 9000, false, 0, alt); !e.empty()) return refuse(e);
        {
            std::lock_guard<std::mutex> lk(mtx);
            observer = orb::makeObserver(lat, lon, alt);  // memory only, never logged
        }
        r = json::object();
        return ZSE_OK;
    }

    // ---- shared lookups ---------------------------------------------------------------------------------------------
    bool findSat(int32_t id, Entry& out) {  // under no lock held by the caller
        std::lock_guard<std::mutex> lk(mtx);
        for (const Entry& e : sats)
            if (e.id == id) {
                out = e;
                return true;
            }
        return false;
    }
    std::optional<orb::Observer> getObserver() {
        std::lock_guard<std::mutex> lk(mtx);
        return observer;
    }

    // ---- passes -----------------------------------------------------------------------------------------------------
    zse_status doPasses(const json& p, json& r) {
        if (!p.is_object() || !p.contains("ids") || !p["ids"].is_array()) return refuse("Missing the list of satellites.");
        const json& idsJ = p["ids"];
        if (idsJ.size() > kMaxIdsPerCall) return refuse("Too many satellites at once (the limit is 32).");
        int64_t from;
        if (auto e = getTime(p, "from", from); !e.empty()) return refuse(e);
        double hours, minEl;
        if (auto e = getNumber(p, "hours", 1, 72, true, 24, hours); !e.empty()) return refuse(e);
        if (auto e = getNumber(p, "minElevation", 0, 60, false, 10, minEl); !e.empty()) return refuse(e);
        const auto obs = getObserver();
        if (!obs) return refuse("Set your location first, then ask for passes.");
        std::vector<Entry> chosen;
        for (const json& j : idsJ) {
            if (!j.is_number_integer()) return refuse("Satellite numbers must be whole numbers.");
            Entry e;
            const int64_t id = j.get<int64_t>();
            if (id < 0 || id > 999999999 || !findSat(static_cast<int32_t>(id), e)) return refuse("One of the satellites is not loaded.");
            if (std::any_of(chosen.begin(), chosen.end(), [&](const Entry& c) { return c.id == e.id; })) continue;  // the same satellite twice: once
            chosen.push_back(e);
        }

        struct Item {
            int32_t id;
            orb::Pass pass;
        };
        std::vector<Item> items;
        bool failed = false, stopped = false;
        std::string oldNote;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kPassesBudgetMs);
        for (const Entry& e : chosen) {
            if (std::chrono::steady_clock::now() >= deadline) {
                stopped = true;
                break;
            }
            orb::PassQuery q;
            q.fromUnix = static_cast<double>(from);
            q.hours = hours;
            q.minElevationDeg = minEl;
            q.shouldStop = [deadline] { return std::chrono::steady_clock::now() >= deadline; };
            const orb::PassResult res = orb::findPasses(e.sat, *obs, q);
            if (res.tooOld) oldNote += " Satellite " + std::to_string(e.id) + ": orbit data too old for this satellite.";
            else failed = failed || res.propagationFailed;
            stopped = stopped || res.stopped;
            for (const orb::Pass& pa : res.passes) items.push_back({ e.id, pa });
        }
        std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.pass.aosUnix < b.pass.aosUnix; });
        const bool capped = items.size() > orb::kMaxPassesPerCall;
        if (capped) items.resize(orb::kMaxPassesPerCall);
        json arr = json::array();
        for (const Item& it : items) {
            const orb::Pass& pa = it.pass;
            // a pass in progress starts exactly at `from`; others round to the nearest second
            const int64_t aos = pa.inProgress ? from : static_cast<int64_t>(std::llround(pa.aosUnix));
            const int64_t los = static_cast<int64_t>(std::llround(pa.losUnix));
            arr.push_back({ { "id", it.id },
                            { "aos", orb::formatIsoUtc(aos) },
                            { "los", orb::formatIsoUtc(los) },
                            { "tca", orb::formatIsoUtc(static_cast<int64_t>(std::llround(pa.tcaUnix))) },
                            { "maxEl", round3(pa.maxElDeg) },
                            { "aosAz", round3(pa.aosAzDeg) },
                            { "losAz", round3(pa.losAzDeg) },
                            { "tcaAz", round3(pa.tcaAzDeg) },
                            { "durationS", los - aos },
                            { "inProgress", pa.inProgress },
                            { "daylight", pa.daylight } });
            if (pa.endsAtScanEnd) arr.back()["truncated"] = true;  // `los` is where the scan ended, not a real set (a satellite that never sets)
        }
        r = { { "passes", arr } };
        std::string note = oldNote;
        if (failed) note += " Some times could not be calculated for at least one satellite.";
        if (capped) {
            r["capped"] = true;
            note += " Only the first 200 passes are shown: ask for a shorter time or fewer satellites to see the rest.";
        }
        if (stopped) note += " Stopped early: the calculation took too long, so some passes may be missing.";
        if (!note.empty()) r["note"] = note.substr(1);
        return ZSE_OK;
    }

    // ---- look -------------------------------------------------------------------------------------------------------
    zse_status doLook(const json& p, json& r) {
        double idD, hz;
        if (auto e = getNumber(p, "id", 0, 999999999, true, 0, idD, true); !e.empty()) return refuse(e);
        int64_t t;
        if (auto e = getTime(p, "time", t); !e.empty()) return refuse(e);
        if (auto e = getNumber(p, "downlinkHz", 0, 1.0e11, false, 0, hz); !e.empty()) return refuse(e);
        const auto obs = getObserver();
        if (!obs) return refuse("Set your location first.");
        Entry e;
        if (!findSat(static_cast<int32_t>(idD), e)) return refuse("That satellite is not loaded.");
        const orb::JulianDate jd = orb::julianFromUnix(static_cast<double>(t));
        orb::LookAngles l;
        const orb::SgpStatus st = orb::lookAt(e.sat, *obs, jd, l);
        if (st != orb::SgpStatus::Ok) return refuse(std::string("The satellite's position cannot be worked out for that time: ") + orb::sgpStatusText(st) + ".");
        const double sunEl = orb::sunElevationDeg(*obs, jd);
        r = { { "az", round3(l.azDeg) },
              { "el", round3(l.elDeg) },
              { "rangeKm", round3(l.rangeKm) },
              { "rangeRateKmS", std::round(l.rangeRateKmS * 1e6) / 1e6 },
              { "dopplerHz", std::round(orb::dopplerShiftHz(hz, l.rangeRateKmS) * 1000.0) / 1000.0 },
              { "sunlit", sunEl > 0.0 },  // the Sun is above the observer's horizon (daylight where you are)
              { "sunElDeg", round3(sunEl) } };
        return ZSE_OK;
    }

    // ---- track ------------------------------------------------------------------------------------------------------
    zse_status doTrack(const json& p, json& r) {
        double idD, step;
        if (auto e = getNumber(p, "id", 0, 999999999, true, 0, idD, true); !e.empty()) return refuse(e);
        int64_t from, to;
        if (auto e = getTime(p, "from", from); !e.empty()) return refuse(e);
        if (auto e = getTime(p, "to", to); !e.empty()) return refuse(e);
        if (auto e = getNumber(p, "stepS", 5, 60, true, 10, step, true); !e.empty()) return refuse(e);
        if (to < from) return refuse("The end time is before the start time.");
        if (static_cast<double>(to - from) > kMaxTrackSeconds) return refuse("That time span is too long for a track.");
        if (static_cast<size_t>(static_cast<double>(to - from) / step) + 1 > kMaxTrackPoints) return refuse("That would be more than 720 points: use a longer step or a shorter span.");
        const auto obs = getObserver();
        if (!obs) return refuse("Set your location first.");
        Entry e;
        if (!findSat(static_cast<int32_t>(idD), e)) return refuse("That satellite is not loaded.");
        const auto pts = orb::sampleTrack(e.sat, *obs, static_cast<double>(from), static_cast<double>(to), step, kMaxTrackPoints);
        json arr = json::array();
        for (const auto& pt : pts) arr.push_back(json::array({ static_cast<int64_t>(pt.offsetS), round3(pt.azDeg), round3(pt.elDeg) }));
        r = { { "points", arr } };
        return ZSE_OK;
    }

    // ---- info -------------------------------------------------------------------------------------------------------
    zse_status doInfo(const json&, json& r) {
        std::lock_guard<std::mutex> lk(mtx);
        r = { { "count", sats.size() }, { "newest", newestIso }, { "oldest", oldestIso }, { "algorithm", "SGP4" } };
        return ZSE_OK;
    }

    std::string name;
    bool ownerRegistered = false;
    std::atomic<bool> enabled{ false };
    std::mutex mtx;  // guards sats, observer and the two epoch strings; never held while computing
    std::vector<Entry> sats;
    std::string newestIso, oldestIso;
    std::optional<orb::Observer> observer;
};

MOD_EXPORT void _INIT_() {
    config.setPath(core::args["root"].s() + "/satellite_predictor_config.json");
    config.load(json::object());
    config.enableAutoSave();
}

MOD_EXPORT ModuleManager::Instance* _CREATE_INSTANCE_(std::string name) {
    return new SatellitePredictorModule(name);
}

MOD_EXPORT void _DELETE_INSTANCE_(void* instance) {
    delete (SatellitePredictorModule*)instance;
}

MOD_EXPORT void _END_() {
    config.disableAutoSave();
    config.save();
}
