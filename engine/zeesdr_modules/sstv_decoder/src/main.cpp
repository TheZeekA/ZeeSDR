// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR-own analogue SSTV decoder module (Phase 4b Task 5): pictures that the International Space Station (and
// amateurs) send by radio as slow-scan television on 145.800 MHz narrow FM.
//
// Chain: VFO (15 kHz, 24 kS/s, locked) -> FM discriminator -> sink thread: low-pass and halve to 12 kS/s ->
// sstv::Decoder (VIS detection, line sync, pixel reading) -> one rgb8 image view plus an activity log. The decoder is
// plain code (sstv_dsp.h); this file only owns the engine plumbing.
//
// CPU (decoder protocol 1): the constructor registers settings, methods and the output only; the VFO, the DSP blocks
// and the tick thread exist only while the decoder is enabled. Decoders always start off (ruling B2). enable() and
// disable() are idempotent; disable() follows ruling I7 (join, cancel engine tasks, delete the VFO) and leaves the
// picture in place for the shell to save: the next enable() clears it.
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
#include "sstv_dsp.h"

SDRPP_MOD_INFO{
    /* Name:            */ "sstv_decoder",
    /* Description:     */ "Analogue SSTV picture decoder",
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
constexpr double kBandwidth = 15000;   // the VFO's width
constexpr double kVfoRate = 24000;     // discriminator audio rate; halved to 12 kS/s for the decoder
constexpr double kDeviationHz = 5000;  // discriminator scale: only the tone's frequency matters, not its level
constexpr int64_t kReceivingMs = 3000;

constexpr const char* kStatusOff = "The SSTV decoder is off.";
constexpr const char* kStatusWaiting = "Waiting for a picture. Pictures come from the space station only during announced events.";
constexpr const char* kStatusReceiving = "Receiving a picture.";
constexpr const char* kStatusOutOfBand = "The decoder's frequency is outside what the radio is receiving.";

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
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
    out.push_back(readout("mode", "Picture mode", SettingType::String, "The kind of picture being received, for example PD120. Empty between pictures."));
    out.push_back(readout("lines", "Picture lines", SettingType::Int, "How many picture lines have arrived so far."));
    out.push_back(readout("state", "State", SettingType::String, "What the decoder is doing: off, waiting, receiving or outOfBand."));
    out.push_back(readout("status", "Status", SettingType::String, "What the decoder is doing, in one sentence."));
    out.push_back(readout("outSeq", "Updates", SettingType::Int, "Counts up when the decoder has something new to show."));
    return out;
}

std::vector<dec::ViewSpec> makeViews() {
    dec::ViewSpec picture;
    picture.id = "picture";
    picture.title = "Picture";
    picture.kind = dec::ViewKind::Image;
    picture.width = sstv::kOutWidth;
    picture.format = dec::PixelFormat::Rgb8;
    picture.maxHeight = sstv::kOutMaxRows;
    dec::ViewSpec activity;
    activity.id = "activity";
    activity.title = "What's happening";
    activity.kind = dec::ViewKind::Log;
    activity.maxRows = 200;
    return { picture, activity };
}

}  // namespace

class SstvModule : public ModuleManager::Instance {
public:
    SstvModule(std::string instanceName) : name(std::move(instanceName)), output(name, "Pictures from the space station", makeViews()) {
        decoder = std::make_unique<sstv::Decoder>(makeCallbacks());
        ownerRegistered = zeesdr::settings().registerOwner(name, makeDescriptors(),
                                                           [](const std::string&, json&) { return false; });
        if (ownerRegistered) {
            output.registerMethods();
#ifdef ZEESDR_TESTING
            zeesdr::methods().registerMethod(name, "_test", [this](const json&, json& r) {
                std::lock_guard<std::mutex> lk(mtx);
                r = { { "runningBlocks", (demod ? 1 : 0) + (sink ? 1 : 0) }, { "threads", tick.joinable() ? 1 : 0 } };
                return ZSE_OK;
            });
#endif
            output.setState(dec::State::Off, kStatusOff);
        }
    }

    ~SstvModule() {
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
            output.setState(dec::State::Off, "The SSTV decoder couldn't start: another receiver already uses its name.");
            return;
        }
        output.clear();  // a new enable starts a new picture: the shell has had the old one since turn-off
        decoder->reset();
        decimator = sstv::Decimator2();
        lastRowMs = 0;
        lines = 0;
        modeIdx = -1;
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
        decoder->abort();  // a picture in progress ends here; its rows stay readable
        zeesdr::cancelEngineTasks(name);
        if (vfo) {
            sigpath::vfoManager.deleteVFO(vfo);
            vfo = nullptr;
        }
        zeesdr::telemetry().publishNow(name, "mode", std::string());
        output.setState(dec::State::Off, kStatusOff);
    }

    bool isEnabled() { return enabled; }

private:
    sstv::Callbacks makeCallbacks() {
        sstv::Callbacks cb;
        cb.pictureStarted = [this](const sstv::Mode& m) {
            output.newPicture("picture");
            output.log(std::string("Heard mode ") + m.name);
            lines = 0;
            for (int i = 0; i < sstv::kModeCount; i++)
                if (sstv::kModes[i] == &m) modeIdx = i;
            lastRowMs = nowMs();
        };
        cb.rows = [this](const uint8_t* rgb, int rows) {
            if (!output.appendImageRows("picture", rgb, rows)) return;  // the view's own cap: the rest is dropped
            lines += rows;
            lastRowMs = nowMs();
        };
        cb.pictureEnded = [this](int n, bool complete) {
            output.log(complete ? "Picture finished: " + std::to_string(n) + " lines"
                                : "Picture stopped after " + std::to_string(n) + " lines");
            modeIdx = -1;
        };
        cb.unsupportedVis = [this] { output.log("Heard an unsupported mode"); };
        return cb;
    }

    // ---- DSP chain (mtx held) ----
    void buildChainLocked() {
        demod = std::make_unique<dsp::demod::Quadrature>();
        demod->init(vfo->output, kDeviationHz, kVfoRate);
        sink = std::make_unique<dsp::sink::Handler<float>>();
        sink->init(&demod->out, sinkHandler, this);
        demod->start();
        sink->start();
    }
    void destroyChainLocked() {
        if (demod) demod->stop();  // joins the demodulator thread; the sink's read then fails
        if (sink) sink->stop();    // joins the sink thread (a block in flight finishes first)
        sink.reset();
        demod.reset();
    }

    static void sinkHandler(float* data, int count, void* ctx) { static_cast<SstvModule*>(ctx)->onAudio(data, count); }

    // the sink's DSP thread; the only thread that touches the decoder while enabled
    void onAudio(const float* data, int count) {
        if (count <= 0) return;
        audio.clear();
        decimator.process(data, static_cast<size_t>(count), audio);
        if (!audio.empty()) decoder->push(audio.data(), audio.size());
    }

    // ---- state tick (only while enabled; never takes the module lock) ----
    void tickLoop() {
        std::unique_lock<std::mutex> tl(tickMtx);
        while (!tickStop) {
            tickCv.wait_for(tl, std::chrono::milliseconds(500), [this] { return tickStop; });
            if (tickStop) break;
            const int64_t now = nowMs();
            const int idx = modeIdx.load();
            const int n = lines.load();
            bool streaming = false;
            zeesdr::publishIfStreaming([&] {
                streaming = true;
                zeesdr::telemetry().publish(name, "lines", n);
                zeesdr::telemetry().publish(name, "mode", std::string(idx >= 0 ? sstv::kModes[idx]->name : ""));
            });
            const bool inBand = zeesdr::telemetry().snapshot(name).contains("signalDbfs");
            if (streaming && !inBand) {
                output.setState(dec::State::OutOfBand, kStatusOutOfBand);
            }
            else {
                const int64_t lr = lastRowMs.load();
                if (idx >= 0 || (lr > 0 && now - lr < kReceivingMs)) output.setState(dec::State::Receiving, kStatusReceiving);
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
    std::unique_ptr<dsp::demod::Quadrature> demod;
    std::unique_ptr<dsp::sink::Handler<float>> sink;

    std::unique_ptr<sstv::Decoder> decoder;
    sstv::Decimator2 decimator;
    std::vector<float> audio;
    std::atomic<int> modeIdx{ -1 }, lines{ 0 };
    std::atomic<int64_t> lastRowMs{ 0 };

    std::mutex tickMtx;
    std::condition_variable tickCv;
    bool tickStop = false;
    std::thread tick;
};

MOD_EXPORT void _INIT_() {
    config.setPath(core::args["root"].s() + "/sstv_decoder_config.json");
    config.load(json::object());
    config.enableAutoSave();
}

MOD_EXPORT ModuleManager::Instance* _CREATE_INSTANCE_(std::string name) {
    return new SstvModule(name);
}

MOD_EXPORT void _DELETE_INSTANCE_(void* instance) {
    delete (SstvModule*)instance;
}

MOD_EXPORT void _END_() {
    config.disableAutoSave();
    config.save();
}
