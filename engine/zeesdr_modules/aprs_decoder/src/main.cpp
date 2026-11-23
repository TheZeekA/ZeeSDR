// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR-own APRS decoder module (Phase 4b Task 8): the positions and short messages that amateur radio operators
// broadcast on the 2 m band (144.390 MHz in North America, 144.800 MHz in Europe, 144.575 MHz in New Zealand) as 1200 baud AFSK packets.
//
// Chain: VFO (12.5 kHz, 24 kS/s, locked) -> FM discriminator -> sink thread: AFSK demodulator -> HDLC framing and CRC
// -> AX.25 -> APRS parser -> a sensitive "messages" table plus an "activity" log. The decoding is plain code
// (afsk.h, hdlc.h, ax25.h, aprs_parse.h); this file owns the engine plumbing.
//
// Privacy: what other people send is in memory only. Nothing decoded is ever logged (no flog, no ZSE_EVT_LOG, no
// telemetry value that carries content: only counts), the table is `sensitive` (the shell offers no Copy, Save or
// Export), and turning the decoder off clears it.
//
// CPU (decoder protocol 1): the constructor registers settings, methods and the output only; the VFO, the DSP blocks
// and the tick thread exist only while the decoder is enabled. Decoders always start off (ruling B2).
#define NOMINMAX
#include <module.h>
#include <config.h>
#include <core.h>
#include <signal_path/signal_path.h>
#include <dsp/demod/quadrature.h>
#include <dsp/sink/handler_sink.h>
#include <windows.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <zeesdr/decoders/decoder_output.h>
#include <zeesdr/engine.h>
#include <zeesdr/methods/method_registry.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/telemetry/telemetry.h>
#include <zeesdr/view/vfo_registry.h>
#include "afsk.h"
#include "aprs_parse.h"
#include "ax25.h"
#include "hdlc.h"

SDRPP_MOD_INFO{
    /* Name:            */ "aprs_decoder",
    /* Description:     */ "APRS (AFSK 1200) packet decoder",
    /* Author:          */ "ZeeSDR",
    /* Version:         */ 0, 1, 0,
    /* Max instances    */ -1
};

ConfigManager config;

namespace {

using zeesdr::SettingDescriptor;
using zeesdr::SettingType;
using zeesdr::Tier;
using nlohmann::json;
namespace dec = zeesdr::decoders;

constexpr const char* kStatusGroup = "Status";
constexpr double kBandwidth = 12500;
constexpr double kVfoRate = 24000;
constexpr double kDeviationHz = 3000;  // discriminator scale; the demodulator is level independent
constexpr int64_t kReceivingMs = 10000;
constexpr int64_t kTooFastLogMs = 1000;

constexpr const char* kStatusOff = "The APRS decoder is off.";
constexpr const char* kStatusWaiting = "Waiting for packets. In a quiet area there may be none for a long time.";
constexpr const char* kStatusReceiving = "Receiving packets.";
constexpr const char* kStatusOutOfBand = "The decoder's frequency is outside what the radio is receiving.";

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
int64_t unixMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

SettingDescriptor readout(const char* key, const char* label, SettingType type, const char* shortHelp) {
    SettingDescriptor r;
    r.key = key;
    r.group = kStatusGroup;
    r.label = label;
    r.type = type;
    r.tier = Tier::Advanced;
    r.readOnly = true;
    r.help.shortText = shortHelp;
    return r;
}

std::vector<SettingDescriptor> makeDescriptors() {
    std::vector<SettingDescriptor> out;
    out.push_back(readout("packets", "Packets", SettingType::Int, "How many packets arrived since the decoder was turned on."));
    out.push_back(readout("state", "State", SettingType::String, "What the decoder is doing: off, waiting, receiving or outOfBand."));
    out.push_back(readout("status", "Status", SettingType::String, "What the decoder is doing, in one sentence."));
    out.push_back(readout("outSeq", "Updates", SettingType::Int, "Counts up when the decoder has something new to show."));
    return out;
}

std::vector<dec::ViewSpec> makeViews() {
    dec::ViewSpec messages;
    messages.id = "messages";
    messages.title = "Packets";
    messages.kind = dec::ViewKind::Table;
    messages.sensitive = true;
    messages.maxRows = 500;
    messages.columns = { { "time", "Time", dec::CellKind::Time },     { "from", "From", dec::CellKind::Text },
                         { "to", "To", dec::CellKind::Text },         { "type", "Kind", dec::CellKind::Text },
                         { "position", "Position", dec::CellKind::Text }, { "text", "Comment or message", dec::CellKind::Text } };
    dec::ViewSpec activity;
    activity.id = "activity";
    activity.title = "What's happening";
    activity.kind = dec::ViewKind::Log;
    activity.maxRows = 200;
    return { messages, activity };
}

}  // namespace

class AprsModule : public ModuleManager::Instance {
public:
    AprsModule(std::string instanceName)
        : name(std::move(instanceName)), output(name, "APRS packets", makeViews()), demod([this](int b) { hdlc.bit(b); }) {
        hdlc.onFrame = [this](const uint8_t* f, size_t n) { onFrame(f, n); };
        ownerRegistered = zeesdr::settings().registerOwner(name, makeDescriptors(), [](const std::string&, json&) { return false; });
        if (ownerRegistered) {
            output.registerMethods();
#ifdef ZEESDR_TESTING
            zeesdr::methods().registerMethod(name, "_test", [this](const json&, json& r) {
                std::lock_guard<std::mutex> lk(mtx);
                r = { { "runningBlocks", (quad ? 1 : 0) + (sink ? 1 : 0) }, { "threads", tick.joinable() ? 1 : 0 },
                      { "framesGood", frames.load() }, { "limited", limited.load() } };
                return ZSE_OK;
            });
#endif
            output.setState(dec::State::Off, kStatusOff);
        }
    }

    ~AprsModule() {
        disable();  // hard rule: joins every thread first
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
        // A decoder VFO is never selectable (ruling I3); the engine puts it back at its saved offset
        vfo = sigpath::vfoManager.createVFO(name, zeesdr::VfoRef::Center, 0, kBandwidth, kVfoRate, kBandwidth, kBandwidth, true, false);
        if (!vfo) {
            output.setState(dec::State::Off, "The APRS decoder couldn't start: another receiver already uses its name.");
            return;
        }
        vfo->setSnapInterval(1);
        output.clear();
        demod.reset();
        hdlc.reset();
        limiter.reset();
        frames = 0;
        limited = 0;
        lastPacketMs = 0;
        lastLimitedLogMs = 0;
        zeesdr::telemetry().publishNow(name, "packets", 0);
        buildChainLocked();
        enabled = true;
        tickStop = false;
        tick = std::thread([this] { tickLoop(); });
        output.setState(dec::State::Waiting, kStatusWaiting);
    }

    void disable() {
        std::unique_lock<std::mutex> lk(mtx);
        if (!enabled) return;  // idempotent (ruling B2)
        enabled = false;
        {
            std::lock_guard<std::mutex> tl(tickMtx);
            tickStop = true;
        }
        tickCv.notify_all();
        if (tick.joinable()) tick.join();
        destroyChainLocked();
        zeesdr::cancelEngineTasks(name);
        if (vfo) {
            sigpath::vfoManager.deleteVFO(vfo);
            vfo = nullptr;
        }
        output.clear();  // what other people sent is gone the moment the decoder is turned off
        frames = 0;
        zeesdr::telemetry().publishNow(name, "packets", 0);
        output.setState(dec::State::Off, kStatusOff);
    }

    bool isEnabled() { return enabled; }

private:
    void buildChainLocked() {
        quad = std::make_unique<dsp::demod::Quadrature>();
        quad->init(vfo->output, kDeviationHz, kVfoRate);
        sink = std::make_unique<dsp::sink::Handler<float>>();
        sink->init(&quad->out, sinkHandler, this);
        quad->start();
        sink->start();
    }
    void destroyChainLocked() {
        if (quad) quad->stop();  // joins the discriminator thread; the sink's read then fails
        if (sink) sink->stop();  // joins the sink thread (a frame in flight finishes first)
        sink.reset();
        quad.reset();
    }

    static void sinkHandler(float* data, int count, void* ctx) {
        auto* self = static_cast<AprsModule*>(ctx);
        if (count > 0) self->demod.push(data, static_cast<size_t>(count));
    }

    // a frame with a good CRC, on the sink thread. Content goes to the table only: never to a log, telemetry or event.
    void onFrame(const uint8_t* f, size_t n) {
        aprs::Ax25Frame fr;
        if (!aprs::parseAx25(f, n, fr)) return;  // not an AX.25 UI frame: not APRS
        const int64_t total = ++frames;
        const int64_t t = nowMs();
        lastPacketMs = t;
        zeesdr::publishIfStreaming([&] { zeesdr::telemetry().publish(name, "packets", total); });
        if (!limiter.allow(t)) {
            limited++;
            if (t - lastLimitedLogMs.load() >= kTooFastLogMs) {
                lastLimitedLogMs = t;
                output.log("Some packets arrived too fast to show");
            }
            return;
        }
        const aprs::AprsPacket p = aprs::parseAprs(fr);
        output.addRow("messages", { unixMs(), fr.src, p.to, p.type, p.position, p.text });
        output.log("Packet received");  // never the content
    }

    void tickLoop() {
        std::unique_lock<std::mutex> tl(tickMtx);
        while (!tickStop) {
            tickCv.wait_for(tl, std::chrono::milliseconds(500), [this] { return tickStop; });
            if (tickStop) break;
            bool streaming = false;
            zeesdr::publishIfStreaming([&] { streaming = true; });
            const bool inBand = zeesdr::telemetry().snapshot(name).contains("signalDbfs");
            if (streaming && !inBand) {
                output.setState(dec::State::OutOfBand, kStatusOutOfBand);
            }
            else {
                const int64_t lp = lastPacketMs.load();
                if (lp > 0 && nowMs() - lp < kReceivingMs) output.setState(dec::State::Receiving, kStatusReceiving);
                else output.setState(dec::State::Waiting, kStatusWaiting);
            }
        }
    }

    std::string name;
    dec::DecoderOutput output;
    bool ownerRegistered = false;

    std::mutex mtx;  // module lock: enabled, vfo, chain
    std::atomic<bool> enabled{ false };
    VFOManager::VFO* vfo = nullptr;
    std::unique_ptr<dsp::demod::Quadrature> quad;
    std::unique_ptr<dsp::sink::Handler<float>> sink;

    aprs::HdlcDecoder hdlc;  // the sink thread only while enabled
    aprs::AfskDemod demod;
    aprs::RowLimiter limiter;
    std::atomic<int64_t> frames{ 0 }, limited{ 0 }, lastPacketMs{ 0 }, lastLimitedLogMs{ 0 };

    std::mutex tickMtx;
    std::condition_variable tickCv;
    bool tickStop = false;
    std::thread tick;
};

MOD_EXPORT void _INIT_() {
    config.setPath(core::args["root"].s() + "/aprs_decoder_config.json");
    config.load(json::object());
    config.enableAutoSave();
}

MOD_EXPORT ModuleManager::Instance* _CREATE_INSTANCE_(std::string name) {
    return new AprsModule(name);
}

MOD_EXPORT void _DELETE_INSTANCE_(void* instance) {
    delete (AprsModule*)instance;
}

MOD_EXPORT void _END_() {
    config.disableAutoSave();
    config.save();
}
