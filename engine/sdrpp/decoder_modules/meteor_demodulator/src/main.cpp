// ZeeSDR: SDR++'s Meteor demodulator ported to the headless engine and extended with the LRPT picture decoder
// (Phase 4b Task 3). The ImGui menu, the constellation diagram, the folder selector and the soft-symbol recorder are
// gone (the recorder returns in Task 10); the settings are descriptors (owner = the instance name, "Meteor Decoder");
// pictures leave through decoder protocol 1 (zeesdr::decoders::DecoderOutput): six gray8 image views, one per MSU-MR
// channel (APID 64-69), and an activity log that carries only counts. The shell composes the colour picture.
//
// Chain: VFO (150 kHz) -> upstream QPSK/OQPSK demodulator -> soft symbols -> lrpt::LinkDecoder (8-way phase and IQ
// search, Viterbi, derandomiser, Reed-Solomon) -> VCDU tracker -> M_PDU packets -> MSU-MR strips -> image views.
//
// CPU (decoder protocol 1): the constructor registers settings, methods and the output only; the VFO, the DSP blocks
// and the tick thread exist only while the decoder is enabled. Decoders always start off (ruling B2).
// enable()/disable() are idempotent; disable() follows ruling I7 (join, cancel engine tasks, delete the VFO) and, unlike
// the pager, leaves the pictures in place for the shell to save: the next enable() clears them.
#define NOMINMAX
#include <module.h>
#include <config.h>
#include <core.h>
#include <signal_path/signal_path.h>
#include <dsp/processor.h>
#include <dsp/sink/handler_sink.h>
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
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
#include "meteor_demod.h"
#include "lrpt/cadu.h"
#include "lrpt/msumr.h"
#include "lrpt/mpdu.h"
#include "lrpt/sync.h"

SDRPP_MOD_INFO{
    /* Name:            */ "meteor_demodulator",
    /* Description:     */ "Meteor-M LRPT picture decoder",
    /* Author:          */ "Ryzerth",
    /* Version:         */ 0, 2, 0,  // ZeeSDR: 0.2 (headless, pictures)
    /* Max instances    */ -1
};

ConfigManager config;

namespace {

using zeesdr::SettingDescriptor;
using zeesdr::SettingType;
using zeesdr::Tier;
using nlohmann::json;
namespace dec = zeesdr::decoders;

constexpr const char* kGroup = "Weather satellite pictures";
constexpr const char* kStatusGroup = "Status";
constexpr double kSampleRate = 150000;  // the VFO's bandwidth and output rate (as upstream)

constexpr const char* kStatusOff = "The Meteor decoder is off.";
constexpr const char* kStatusWaiting = "Waiting for a Meteor-M satellite. Turn this on a few minutes before a pass.";
constexpr const char* kStatusWaiting80k = "Waiting. The 80 000 setting is not fully supported: the newer interleaved picture layout cannot be decoded yet.";
constexpr const char* kStatusReceiving = "Receiving a picture.";
constexpr const char* kStatusOutOfBand = "The decoder's frequency is outside what the radio is receiving.";

constexpr int64_t kAutoSwitchMs = 8000;  // auto modulation: how long each guess gets
constexpr int64_t kIdleFlushMs = 3000;   // no packets for this long: write the open picture lines
constexpr int64_t kReceivingMs = 5000;   // a picture row this recent counts as "receiving"
constexpr int64_t kFramesLogMs = 30000;  // at most one "Frames: ..." line this often while locked

const char* const kChannelTitles[6] = { "Channel 1 (visible light)", "Channel 2 (near infrared)",
                                        "Channel 3 (short-wave infrared)", "Channel 4 (mid infrared)",
                                        "Channel 5 (thermal infrared)", "Channel 6 (thermal infrared)" };

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string viewId(int channel) { return "ch" + std::to_string(channel + 1); }

// 1234 -> "1 234"
std::string grouped(uint64_t n) {
    std::string s = std::to_string(n), out;
    for (size_t i = 0; i < s.size(); i++) {
        if (i > 0 && (s.size() - i) % 3 == 0) out += ' ';
        out += s[i];
    }
    return out;
}

SettingDescriptor base(const char* key, const char* label, SettingType type, const char* group = kGroup) {
    SettingDescriptor d;
    d.key = key;
    d.group = group;
    d.label = label;
    d.type = type;
    d.tier = Tier::Advanced;
    return d;
}

std::vector<SettingDescriptor> makeDescriptors() {
    std::vector<SettingDescriptor> out;
    auto mod = base("modulation", "Signal type", SettingType::Enum);
    mod.options = { { "auto", "Find it automatically", "Tries QPSK, then OQPSK, every 8 seconds until picture data is found." },
                    { "qpsk", "QPSK", "The usual signal type of Meteor-M picture data." },
                    { "oqpsk", "OQPSK", "A variant that some Meteor-M satellites use." } };
    mod.defaultValue = "auto";
    mod.help = { "How the satellite's digital signal is modulated (the way it carries the data).",
                 "Meteor-M satellites send their pictures as a digital signal called QPSK; some use a variant called "
                 "OQPSK. With Find it automatically the decoder tries one, then the other, every 8 seconds until it finds "
                 "picture data, then keeps the one that worked until you turn it off.",
                 "The wrong choice decodes nothing: no picture appears.",
                 "Leave it on Find it automatically. Change it only if a guide for your satellite names the signal type." };
    out.push_back(mod);

    auto rate = base("symbolRate", "Signal speed", SettingType::Enum);
    rate.options = { { "72000", "72 000 (usual)", "72 000 symbols a second: the standard Meteor-M picture signal." },
                     { "80000", "80 000 (not fully supported yet)",
                       "80 000 symbols a second. Some newer satellites use it with a different frame layout (interleaved) that "
                       "ZeeSDR does not decode yet." } };
    rate.defaultValue = "72000";
    rate.help = { "How many symbols a second the satellite sends.",
                  "Meteor-M picture signals use 72 000 symbols a second. Some satellites also send at 80 000 with an "
                  "interleaved layout that this version cannot decode. Satellites change modes from time to time, so check "
                  "a current listing (for example SatNOGS or an amateur satellite forum) before a pass.",
                  "A wrong speed decodes nothing: no picture appears.",
                  "Leave it at 72 000 unless a current listing for your satellite says otherwise." };
    out.push_back(rate);

    auto readout = [&](const char* key, const char* label, SettingType type, const char* shortHelp) {
        auto r = base(key, label, type, kStatusGroup);
        r.readOnly = true;
        r.help.shortText = shortHelp;
        out.push_back(r);
    };
    readout("locked", "Signal found", SettingType::Bool, "Whether the decoder is receiving picture data from a satellite.");
    readout("signalQuality", "Signal quality", SettingType::Int, "Percent of the recent data blocks that arrived intact (0 to 100).");
    readout("lines", "Picture lines", SettingType::Int, "How many rows the current picture has.");
    readout("channels", "Channels", SettingType::String, "Which picture channels are arriving, for example 1, 2, 3.");
    readout("state", "State", SettingType::String, "What the decoder is doing: off, waiting, receiving or outOfBand.");
    readout("status", "Status", SettingType::String, "What the decoder is doing, in one sentence.");
    readout("outSeq", "Updates", SettingType::Int, "Counts up when the decoder has something new to show.");
    return out;
}

std::vector<dec::ViewSpec> makeViews() {
    std::vector<dec::ViewSpec> v;
    for (int c = 0; c < lrpt::kChannels; c++) {
        dec::ViewSpec s;
        s.id = viewId(c);
        s.title = kChannelTitles[c];
        s.kind = dec::ViewKind::Image;
        s.width = lrpt::kImageWidth;
        s.format = dec::PixelFormat::Gray8;
        s.maxHeight = lrpt::kDefaultMaxRows;
        v.push_back(s);
    }
    dec::ViewSpec activity;
    activity.id = "activity";
    activity.title = "What's happening";
    activity.kind = dec::ViewKind::Log;
    activity.maxRows = 200;
    v.push_back(activity);
    return v;
}

}  // namespace

class MeteorModule : public ModuleManager::Instance {
public:
    MeteorModule(std::string instanceName)
        : name(std::move(instanceName)), output(name, "Weather satellite pictures", makeViews()), imgSink(*this), image(imgSink) {
        config.acquire();
        loadConfigLocked(config.conf[name]);
        config.release(true);
        ownerRegistered = zeesdr::settings().registerOwner(name, makeDescriptors(),
                                                           [this](const std::string& key, json& v) { return onSetting(key, v); });
        if (ownerRegistered) {
            zeesdr::settings().setFromModule(name, "modulation", modulation);
            zeesdr::settings().setFromModule(name, "symbolRate", std::to_string(symbolRate.load()));
            output.registerMethods();
#ifdef ZEESDR_TESTING
            zeesdr::methods().registerMethod(name, "_test", [this](const json& p, json& r) {
                if (p.is_object() && p.contains("maxRows") && p["maxRows"].is_number_integer()) {
                    std::lock_guard<std::mutex> il(imgMtx);
                    image.setMaxRows(std::clamp(p["maxRows"].get<int>(), 8, lrpt::kDefaultMaxRows));
                }
                std::lock_guard<std::mutex> lk(mtx);
                const int blocks = (demod ? 1 : 0) + (sink ? 1 : 0);
                json st;
                {
                    std::lock_guard<std::mutex> il(imgMtx);
                    st = { { "strips", image.stats().strips },
                           { "dropped", image.stats().dropped },
                           { "newPictures", image.stats().newPictures },
                           { "packets", assembler.packets() } };
                }
                r = { { "runningBlocks", blocks }, { "threads", tick.joinable() ? 1 : 0 }, { "oqpsk", oqpskNow.load() },
                      { "framesGood", framesGood.load() }, { "framesBad", framesBad.load() }, { "image", st } };
                return ZSE_OK;
            });
#endif
            output.setState(dec::State::Off, kStatusOff);
        }
    }

    ~MeteorModule() {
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
        vfo = sigpath::vfoManager.createVFO(name, zeesdr::VfoRef::Center, 0, kSampleRate, kSampleRate, kSampleRate, kSampleRate, true, false);
        if (!vfo) {
            output.setState(dec::State::Off, "The Meteor decoder couldn't start: another receiver already uses its name.");
            return;
        }
        // a new enable starts new pictures: the shell has had the old ones since turn-off
        output.clear();
        {
            std::lock_guard<std::mutex> il(imgMtx);
            image.reset();
            assembler.reset();
            tracker.reset();
        }
        framesGood = 0;
        framesRepaired = 0;
        framesBad = 0;
        locked = false;
        lastPacketMs = 0;
        lastRowMs = 0;
        autoLocked = false;
        lastSwitchMs = nowMs();
        oqpskNow = modulation == "oqpsk";
        {
            std::lock_guard<std::mutex> ll(linkMtx);
            link = std::make_unique<lrpt::LinkDecoder>([this](const lrpt::LinkDecoder::Frame& f) { onFrame(f); });
        }
        buildChainLocked();
        enabled = true;
        tickStop = false;
        tick = std::thread([this] { tickLoop(); });
        output.setState(dec::State::Waiting, waitingText());
        output.log("Looking for the satellite's signal.");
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
        {
            std::lock_guard<std::mutex> il(imgMtx);
            image.flush();  // the last lines of the picture reach the view before the shell saves it
        }
        {
            std::lock_guard<std::mutex> ll(linkMtx);
            link.reset();
        }
        zeesdr::cancelEngineTasks(name);
        if (vfo) {
            sigpath::vfoManager.deleteVFO(vfo);
            vfo = nullptr;
        }
        locked = false;
        zeesdr::telemetry().publishNow(name, "locked", false);
        output.setState(dec::State::Off, kStatusOff);
    }

    bool isEnabled() { return enabled; }

private:
    // ---- image sink: protocol 1 views ----
    struct ImgSink : lrpt::MsuMrImage::Sink {
        explicit ImgSink(MeteorModule& m) : m_(m) {}
        void newPicture() override {
            for (int c = 0; c < lrpt::kChannels; c++) m_.output.newPicture(viewId(c));
            m_.output.log("A new picture started.");
        }
        void rows(int channel, const uint8_t* px, int n) override {
            const std::string id = viewId(channel);
            if (!m_.output.appendImageRows(id, px, n)) {  // the view's own cap: start again
                m_.output.newPicture(id);
                m_.output.appendImageRows(id, px, n);
            }
            m_.lastRowMs = nowMs();
        }
        MeteorModule& m_;
    };

    // 80 000 symbols/s is the interleaved layout, which is not decoded (Phase 4b plan appendix): say so while waiting
    const char* waitingText() const { return symbolRate.load() == 80000 ? kStatusWaiting80k : kStatusWaiting; }

    // ---- config ----
    void loadConfigLocked(json& c) {
        if (!c.is_object()) c = json::object();
        const std::string m = c.contains("modulation") && c["modulation"].is_string() ? c["modulation"].get<std::string>() : "auto";
        modulation = (m == "qpsk" || m == "oqpsk") ? m : "auto";
        const std::string r = c.contains("symbolRate") && c["symbolRate"].is_string() ? c["symbolRate"].get<std::string>() : "72000";
        symbolRate = r == "80000" ? 80000 : 72000;
        c["modulation"] = modulation;
        c["symbolRate"] = std::to_string(symbolRate.load());
    }
    void saveConfig() {
        config.acquire();
        config.conf[name]["modulation"] = modulation;
        config.conf[name]["symbolRate"] = std::to_string(symbolRate.load());
        config.release(true);
    }

    bool onSetting(const std::string& key, json& v) {
        std::lock_guard<std::mutex> lk(mtx);
        if (key == "modulation") {
            const std::string m = v.get<std::string>();
            modulation = m;
            if (enabled && demod) {
                autoLocked = false;
                lastSwitchMs = nowMs();
                if (m != "auto") {
                    oqpskNow = m == "oqpsk";
                    demod->setOQPSK(oqpskNow);
                }
            }
        }
        else if (key == "symbolRate") {
            const int r = v.get<std::string>() == "80000" ? 80000 : 72000;
            const bool changed = r != symbolRate.load();
            symbolRate = r;
            if (changed && enabled && demod) {
                demod->setSymbolrate(symbolRate.load());
                std::lock_guard<std::mutex> ll(linkMtx);
                if (link) link->reset();
            }
        }
        else {
            return false;
        }
        saveConfig();
        return true;
    }

    // ---- DSP chain (mtx held) ----
    void buildChainLocked() {
        demod = std::make_unique<dsp::demod::Meteor>();
        demod->init(vfo->output, static_cast<double>(symbolRate.load()), kSampleRate, 33, 0.6, 0.1, 0.005, false, oqpskNow.load(), 1e-6, 0.01);
        sink = std::make_unique<dsp::sink::Handler<dsp::complex_t>>();
        sink->init(&demod->out, sinkHandler, this);
        demod->start();
        sink->start();
    }
    void destroyChainLocked() {
        if (demod) demod->stop();  // joins the demodulator thread; the sink's read then fails
        if (sink) sink->stop();    // joins the sink thread (a frame in flight finishes first)
        sink.reset();
        demod.reset();
    }

    // ---- soft symbols (the sink's DSP thread; never the module lock or the API) ----
    static void sinkHandler(dsp::complex_t* data, int count, void* ctx) { static_cast<MeteorModule*>(ctx)->onSymbols(data, count); }

    void onSymbols(const dsp::complex_t* data, int count) {
        if (count <= 0) return;
        soft.resize(static_cast<size_t>(count) * 2);
        auto conv = [](float x) -> int8_t {
            if (!std::isfinite(x)) return 0;
            return static_cast<int8_t>(std::clamp(static_cast<int>(std::lround(x * 100.0f)), -127, 127));
        };
        for (int i = 0; i < count; i++) {
            soft[2 * i] = conv(data[i].re);
            soft[2 * i + 1] = conv(data[i].im);
        }
        std::lock_guard<std::mutex> ll(linkMtx);
        if (!link) return;
        link->push(soft.data(), soft.size());
        locked = link->locked();
        const auto& s = link->stats();
        framesGood = static_cast<int64_t>(s.framesGood);
        framesRepaired = static_cast<int64_t>(s.framesRepaired);
        framesBad = static_cast<int64_t>(s.framesBad);
    }

    // one good frame from the link layer, still on the sink thread with linkMtx held
    void onFrame(const lrpt::LinkDecoder::Frame& f) {
        const lrpt::VcduHeader h = lrpt::parseVcdu(f.vcdu);
        if (!h.valid || h.vcid != lrpt::kImageVcid) return;
        std::lock_guard<std::mutex> il(imgMtx);
        const uint32_t lost = tracker.onFrame(h.counter);
        assembler.push(f.vcdu, lost);
    }

    // ---- state tick (only while enabled; it never takes the module lock: disable() joins it while holding it) ----
    void tickLoop() {
        std::unique_lock<std::mutex> tl(tickMtx);
        std::deque<std::pair<int64_t, int64_t>> window;  // (good, bad) every tick, 10 s
        bool wasLocked = false;
        int64_t lastFramesLog = nowMs();
        while (!tickStop) {
            tickCv.wait_for(tl, std::chrono::milliseconds(500), [this] { return tickStop; });
            if (tickStop) break;
            const int64_t now = nowMs();
            const bool isLocked = locked.load();
            // auto modulation: alternate until frames sync, then keep the winner for the rest of this enable
            if (isLocked) autoLocked = true;
            if (modulation == "auto" && !autoLocked && now - lastSwitchMs >= kAutoSwitchMs) {
                lastSwitchMs = now;
                oqpskNow = !oqpskNow.load();
                if (demod) demod->setOQPSK(oqpskNow.load());  // demod is only destroyed after this thread is joined
            }
            if (isLocked && !wasLocked) output.log("Locked on the satellite signal");
            if (!isLocked && wasLocked) output.log("Lost the signal");
            wasLocked = isLocked;
            if (isLocked && now - lastFramesLog >= kFramesLogMs) {
                lastFramesLog = now;
                output.log("Frames: " + grouped(static_cast<uint64_t>(framesGood.load())) + " good, " +
                           grouped(static_cast<uint64_t>(framesRepaired.load())) + " repaired");
            }
            // picture rows left open when the packets stop
            int lines = 0;
            uint32_t mask = 0;
            {
                std::lock_guard<std::mutex> il(imgMtx);
                if (lastPacketMs.load() > 0 && now - lastPacketMs.load() >= kIdleFlushMs) image.flush();
                lines = image.maxRowsSeen();
                mask = image.channelMask();
            }
            window.emplace_back(framesGood.load(), framesBad.load());
            if (window.size() > 21) window.pop_front();
            int quality = 0;
            {
                const int64_t good = window.back().first - window.front().first, bad = window.back().second - window.front().second;
                if (good + bad > 0) quality = static_cast<int>(100 * good / (good + bad));
            }
            std::string channels;
            for (int c = 0; c < lrpt::kChannels; c++)
                if (mask & (1u << c)) channels += (channels.empty() ? "" : ", ") + std::to_string(c + 1);

            bool streaming = false;
            zeesdr::publishIfStreaming([&] {
                streaming = true;
                zeesdr::telemetry().publish(name, "locked", isLocked);
                zeesdr::telemetry().publish(name, "signalQuality", quality);
                zeesdr::telemetry().publish(name, "lines", lines);
                zeesdr::telemetry().publish(name, "channels", channels);
            });
            const bool inBand = zeesdr::telemetry().snapshot(name).contains("signalDbfs");
            if (streaming && !inBand) {
                output.setState(dec::State::OutOfBand, kStatusOutOfBand);
            }
            else {
                const int64_t lr = lastRowMs.load();
                if (lr > 0 && now - lr < kReceivingMs) output.setState(dec::State::Receiving, kStatusReceiving);
                else output.setState(dec::State::Waiting, waitingText());
            }
        }
    }

    std::string name;
    dec::DecoderOutput output;
    bool ownerRegistered = false;

    std::mutex mtx;  // module lock: enabled, vfo, chain, settings changes
    std::atomic<bool> enabled{ false };
    std::string modulation = "auto";
    std::atomic<int> symbolRate{ 72000 };
    VFOManager::VFO* vfo = nullptr;
    std::unique_ptr<dsp::demod::Meteor> demod;
    std::unique_ptr<dsp::sink::Handler<dsp::complex_t>> sink;

    // the link and image path (the sink thread; the tick thread reads under the locks). Lock order: linkMtx, then imgMtx.
    std::mutex linkMtx;
    std::unique_ptr<lrpt::LinkDecoder> link;
    std::vector<int8_t> soft;
    std::mutex imgMtx;
    ImgSink imgSink;
    lrpt::MsuMrImage image;
    lrpt::VcduTracker tracker;
    lrpt::PacketAssembler assembler{ [this](const lrpt::Packet& p) {
        lastPacketMs = nowMs();
        image.onPacket(p);
    } };

    std::atomic<bool> locked{ false }, autoLocked{ false }, oqpskNow{ false };
    std::atomic<int64_t> framesGood{ 0 }, framesRepaired{ 0 }, framesBad{ 0 };
    std::atomic<int64_t> lastPacketMs{ 0 }, lastRowMs{ 0 }, lastSwitchMs{ 0 };

    std::mutex tickMtx;
    std::condition_variable tickCv;
    bool tickStop = false;
    std::thread tick;
};

MOD_EXPORT void _INIT_() {
    config.setPath(core::args["root"].s() + "/meteor_demodulator_config.json");
    config.load(json::object());
    config.enableAutoSave();
}

MOD_EXPORT ModuleManager::Instance* _CREATE_INSTANCE_(std::string name) {
    return new MeteorModule(name);
}

MOD_EXPORT void _DELETE_INSTANCE_(void* instance) {
    delete (MeteorModule*)instance;
}

MOD_EXPORT void _END_() {
    config.disableAutoSave();
    config.save();
}
