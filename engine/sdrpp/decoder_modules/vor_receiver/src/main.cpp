// ZeeSDR: SDR++'s VOR receiver ported to the headless engine (Phase 4a Task 5). The ImGui text (bearing and quality)
// is replaced by readouts (owner = the instance name, "VOR Receiver"): bearingDeg (the radial, the direction from the
// beacon to you), qualityPct, and decoder protocol 1 (a compass meter view and an activity log). Upstream's DSP
// (vor_receiver.h, vor_decoder.*) is unchanged; the signal naming and sign are explained in vor_logic.h (ruling M9).
//
// CPU (Phase 4a): the constructor registers settings, methods and the output only; the VFO, the decoder and the tick
// thread exist only while enabled (upstream created and started them in the constructor). enable()/disable() are
// idempotent and decoders always start off (ruling B2); disable() joins the tick and DSP threads, cancels engine
// tasks, deletes the VFO, clears the output, then publishes state "off" (ruling I7).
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
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <zeesdr/decoders/decoder_output.h>
#include <zeesdr/engine.h>
#include <zeesdr/methods/method_registry.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/telemetry/telemetry.h>
#include <zeesdr/view/vfo_registry.h>
#include "vor_decoder.h"
#include "vor_logic.h"

SDRPP_MOD_INFO{
    /* Name:            */ "vor_receiver",
    /* Description:     */ "VOR Receiver for SDR++",
    /* Author:          */ "Ryzerth",
    /* Version:         */ 0, 2, 0,  // ZeeSDR: 0.2 (headless)
    /* Max instances    */ -1
};

ConfigManager config;

#define INPUT_SAMPLE_RATE VOR_IN_SR

namespace {

using zeesdr::SettingDescriptor;
using zeesdr::SettingType;
using zeesdr::Tier;
using nlohmann::json;
namespace dec = zeesdr::decoders;

constexpr const char* kStatusOff = "The VOR receiver is off.";
constexpr const char* kStatusWaiting = "Tune the decoder onto an airport beacon (108\xE2\x80\x93" "117.95 MHz).";
constexpr const char* kStatusOutOfBand = "The decoder's frequency is outside what the radio is receiving.";

std::vector<SettingDescriptor> makeDescriptors() {
    std::vector<SettingDescriptor> out;
    auto readout = [&](const char* key, const char* label, SettingType type, const char* unit, const char* shortHelp) {
        SettingDescriptor d;
        d.key = key;
        d.group = "Status";
        d.label = label;
        d.type = type;
        d.unit = unit;
        d.tier = Tier::Advanced;
        d.readOnly = true;
        d.help.shortText = shortHelp;
        out.push_back(d);
    };
    readout("bearingDeg", "Radial", SettingType::Float, "\xC2\xB0",
            "Your direction from the beacon (the radial), in degrees from magnetic north. VOR is an aircraft navigation beacon.");
    readout("qualityPct", "Signal quality", SettingType::Float, "%",
            "How steady the direction reading is; from 50 % it can be trusted (and is still trusted down to 40 %).");
    readout("locked", "Locked on", SettingType::Bool, "", "True while a beacon is locked and the radial can be trusted; with no lock there is no radial.");
    readout("state", "State", SettingType::String, "", "What the receiver is doing: off, waiting, receiving or outOfBand.");
    readout("status", "Status", SettingType::String, "", "What the receiver is doing, in one sentence.");
    readout("outSeq", "Updates", SettingType::Int, "", "Counts up when the receiver has something new to show.");
    return out;
}

std::vector<dec::ViewSpec> makeViews() {
    dec::ViewSpec meter;
    meter.id = "bearing";
    meter.title = "Direction";
    meter.kind = dec::ViewKind::Meter;
    meter.meterStyle = "compass";
    meter.meterKeys = { { "value", "bearingDeg" }, { "quality", "qualityPct" } };
    dec::ViewSpec activity;
    activity.id = "activity";
    activity.title = "What's happening";
    activity.kind = dec::ViewKind::Log;
    activity.maxRows = 200;
    return { meter, activity };
}

int64_t steadyMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

}  // namespace

class VORReceiverModule : public ModuleManager::Instance {
public:
    VORReceiverModule(std::string instanceName) : name(std::move(instanceName)), output(name, "VOR beacon", makeViews()) {
        ownerRegistered = zeesdr::settings().registerOwner(name, makeDescriptors(), [](const std::string&, json&) { return false; });
        if (ownerRegistered) {
            output.registerMethods();
#ifdef ZEESDR_TESTING
            zeesdr::methods().registerMethod(name, "_test", [this](const json&, json& r) {
                std::lock_guard<std::mutex> lk(mtx);
                r = { { "runningBlocks", decoder ? 3 : 0 }, { "threads", tick.joinable() ? 1 : 0 } };
                return ZSE_OK;
            });
#endif
            output.setState(dec::State::Off, kStatusOff);
        }
    }

    ~VORReceiverModule() {
        disable();
        if (ownerRegistered) {
            zeesdr::methods().unregisterOwner(name);
            zeesdr::cancelEngineTasks(name);
            zeesdr::telemetry().clearOwner(name);
            zeesdr::settings().unregisterOwner(name);
        }
    }

    void postInit() {}

    void enable() {
        std::lock_guard<std::mutex> lk(mtx);
        if (enabled) return;  // idempotent (ruling B2)
        vfo = sigpath::vfoManager.createVFO(name, zeesdr::VfoRef::Center, 0, INPUT_SAMPLE_RATE, INPUT_SAMPLE_RATE,
                                            INPUT_SAMPLE_RATE, INPUT_SAMPLE_RATE, true, false);  // never selectable (I3)
        if (!vfo) {
            // enable() cannot fail through the module interface: the reason goes to the status (second review M-4)
            output.setState(dec::State::Off, "The VOR receiver couldn't start: another receiver already uses its name.");
            return;
        }
        quality = 0;
        lastBearingMs = 0;
        settled = 0;
        goodRun = 0;
        lastTunedHz = std::numeric_limits<double>::quiet_NaN();
        bearingShown = false;
        resetSmooth = true;
        beaconShown = false;
        clearReadouts();  // second review M-5
        decoder = std::make_unique<vor::Decoder>(vfo->output, 1);
        decoder->onBearing.bind(&VORReceiverModule::onBearing, this);
        decoder->start();
        enabled = true;
        tickStop = false;
        tick = std::thread([this] { tickLoop(); });
        output.setState(dec::State::Waiting, kStatusWaiting);
    }

    void disable() {
        std::lock_guard<std::mutex> lk(mtx);
        if (!enabled) return;  // idempotent (ruling B2)
        enabled = false;
        {
            std::lock_guard<std::mutex> tl(tickMtx);
            tickStop = true;
        }
        tickCv.notify_all();
        if (tick.joinable()) tick.join();
        if (decoder) {
            decoder->stop();  // joins the DSP threads (an onBearing in flight finishes first)
            decoder.reset();
        }
        zeesdr::cancelEngineTasks(name);
        if (vfo) {
            sigpath::vfoManager.deleteVFO(vfo);
            vfo = nullptr;
        }
        output.clear();
        clearReadouts();  // second review M-5
        output.setState(dec::State::Off, kStatusOff);
    }

    bool isEnabled() { return enabled; }

private:
    void clearReadouts() {
        zeesdr::telemetry().publishNow(name, "bearingDeg", json());
        zeesdr::telemetry().publishNow(name, "qualityPct", json());
        zeesdr::telemetry().publishNow(name, "locked", json());
    }

    // DSP thread, once per integration time (1 s): never the module lock, never the API
    void onBearing(float radians, float q) {
        // The first two readings after a start average the chain's settling (the 2011-tap FM filter and the 30 Hz
        // channel filters): measured on the synthetic beacon, the first is off by tens of degrees and the second by up
        // to about 20 degrees at a high quality. Skip them
        if (settled.fetch_add(1) < 2) return;
        const double pct = std::clamp(q * 100.0, 0.0, 100.0);
        // Circular smoothing over the last few readings (Phase 4a beta.6: the compass swung with every 1 s reading).
        // Each reading counts by its quality squared, so a poor reading barely moves the radial
        if (resetSmooth.exchange(false)) smoothX = smoothY = 0;
        const double w = (pct / 100.0) * (pct / 100.0);
        smoothX = 0.6 * smoothX + w * std::cos(static_cast<double>(radians));
        smoothY = 0.6 * smoothY + w * std::sin(static_cast<double>(radians));
        const double deg = (smoothX == 0 && smoothY == 0) ? vor::bearingDegrees(radians) : vor::bearingDegrees(std::atan2(smoothY, smoothX));
        goodRun = pct >= 50.0 ? goodRun.load() + 1 : 0;  // readings in a row at 50 % or more (Phase 3c review)
        quality = pct;
        bearing = deg;
        lastBearingMs = steadyMs();
        zeesdr::publishIfStreaming([&] {
            zeesdr::telemetry().publish(name, "qualityPct", std::round(pct));
        });
    }

    void tickLoop() {
        std::unique_lock<std::mutex> tl(tickMtx);
        while (!tickStop) {
            tickCv.wait_for(tl, std::chrono::milliseconds(500), [this] { return tickStop; });
            if (tickStop) break;
            bool streaming = false;
            zeesdr::publishIfStreaming([&] { streaming = true; });
            const bool inBand = zeesdr::telemetry().snapshot(name).contains("signalDbfs");
            // Phase 3c review: when this VFO is retuned (or the centre moves), the readings start over, settling included
            if (auto st = zeesdr::vfos().get(name)) {
                const double hz = zeesdr::vfos().viewCenterHz.load() + st->offsetHz;
                if (std::isfinite(lastTunedHz) && std::fabs(hz - lastTunedHz) >= 1.0) {
                    settled = 0;
                    resetSmooth = true;
                    goodRun = 0;
                    quality = 0;
                    lastBearingMs = 0;
                }
                lastTunedHz = hz;
            }
            const bool fresh = lastBearingMs.load() && steadyMs() - lastBearingMs.load() < 3000;
            // Hysteresis: found after 2 readings in a row at 50 % or more, lost below 40 %
            const bool receiving = streaming && inBand && fresh && vor::beaconHeard(beaconShown, quality.load(), goodRun.load());
            if (receiving != beaconShown) {  // once per change
                output.log(receiving ? "Beacon found." : "Beacon lost.");
                beaconShown = receiving;
            }
            // No lock, no radial: a bearing is only shown while a beacon is locked (it used to show noise as a random bearing)
            if (receiving) {
                zeesdr::publishIfStreaming([&] { zeesdr::telemetry().publish(name, "bearingDeg", vor::roundedBearing(bearing.load())); });
            } else if (bearingShown) {
                zeesdr::telemetry().publishNow(name, "bearingDeg", json());
            }
            bearingShown = receiving;
            zeesdr::telemetry().publish(name, "locked", receiving);
            if (streaming && !inBand) output.setState(dec::State::OutOfBand, kStatusOutOfBand);
            else if (receiving) output.setState(dec::State::Receiving, vor::receivingStatus(bearing.load()));
            else output.setState(dec::State::Waiting, kStatusWaiting);
        }
    }

    std::string name;
    dec::DecoderOutput output;
    bool ownerRegistered = false;

    std::mutex mtx;  // module lock: enabled, vfo, decoder
    std::atomic<bool> enabled{ false };  // second review M-4: isEnabled() reads it without the module lock
    VFOManager::VFO* vfo = nullptr;
    std::unique_ptr<vor::Decoder> decoder;

    std::atomic<double> bearing{ 0 }, quality{ 0 };
    std::atomic<int64_t> lastBearingMs{ 0 };
    std::atomic<int> settled{ 0 };  // readings since enable() or a retune; the first two are skipped
    std::atomic<int> goodRun{ 0 };  // readings in a row at 50 % or more
    bool bearingShown = false;  // tick thread: bearingDeg is currently published
    double smoothX = 0, smoothY = 0;  // DSP thread: smoothed reading as a weighted unit vector
    std::atomic<bool> resetSmooth{ false };
    bool beaconShown = false;  // tick thread (and enable, before it starts)
    double lastTunedHz = std::numeric_limits<double>::quiet_NaN();  // tick thread: centre + offset at the last tick

    std::mutex tickMtx;
    std::condition_variable tickCv;
    bool tickStop = false;
    std::thread tick;
};

MOD_EXPORT void _INIT_() {
    config.setPath(core::args["root"].s() + "/vor_receiver_config.json");
    config.load(json::object());
    config.enableAutoSave();
}

MOD_EXPORT ModuleManager::Instance* _CREATE_INSTANCE_(std::string name) {
    return new VORReceiverModule(name);
}

MOD_EXPORT void _DELETE_INSTANCE_(void* instance) {
    delete (VORReceiverModule*)instance;
}

MOD_EXPORT void _END_() {
    config.disableAutoSave();
    config.save();
}
