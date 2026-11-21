// ZeeSDR: SDR++'s pager decoder ported to the headless engine (Phase 4a Task 2). POCSAG only (FLEX is an upstream
// stub, not built). The ImGui menu is replaced by settings descriptors (owner = the instance name, "Pager Decoder"),
// upstream's flog::debug of every message by decoder protocol 1 (zeesdr::decoders::DecoderOutput): a sensitive
// "messages" table and an "activity" log that never carries content. Decoded text and addresses are private (New
// Zealand's Radiocommunications Act and Privacy Act): they are never logged, never put in telemetry or events.
//
// CPU (Phase 4a): the constructor registers settings, methods and the output only; the VFO, the DSP chains and the
// tick thread exist only while the decoder is enabled. Decoders always start off (ruling B2). enable()/disable() are
// idempotent; disable() follows ruling I7: join the tick and DSP threads, cancel engine tasks, delete the VFO, clear
// the output, then publish state "off". Settings that change the chains rebuild them synchronously in the handler,
// under the module lock, and only while enabled (I7).
#define NOMINMAX
#include <module.h>
#include <config.h>
#include <core.h>
#include <signal_path/signal_path.h>
#include <dsp/routing/splitter.h>
#include <windows.h>
#include <algorithm>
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
#include "pocsag/decoder.h"
#include "pocsag/dedupe.h"
#include "status.h"

SDRPP_MOD_INFO{
    /* Name:            */ "pager_decoder",
    /* Description:     */ "POCSAG pager decoder",  // ZeeSDR: FLEX is not built
    /* Author:          */ "Ryzerth",
    /* Version:         */ 0, 2, 0,  // ZeeSDR: 0.2 (headless)
    /* Max instances    */ -1
};

ConfigManager config;

namespace {

using zeesdr::SettingDescriptor;
using zeesdr::SettingType;
using zeesdr::Tier;
using nlohmann::json;
namespace dec = zeesdr::decoders;

constexpr const char* kGroup = "Pager decoder";
constexpr const char* kStatusGroup = "Status";
constexpr double kBandwidth = 12500;

constexpr const char* kStatusOff = "The pager decoder is off.";
constexpr const char* kStatusWaiting = "Looking for pager signals (POCSAG at 512, 1200 and 2400 baud). Tune the decoder onto a channel with short chirping bursts.";
constexpr const char* kStatusOutOfBand = "The decoder's frequency is outside what the radio is receiving.";

int64_t unixMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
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
    auto baud = base("baud", "Speed", SettingType::Enum);
    baud.options = { { "auto", "Find it automatically", "Listens for all three POCSAG speeds at once." },
                     { "512", "512", "512 bits a second (older networks)." },
                     { "1200", "1200", "1200 bits a second (the most common)." },
                     { "2400", "2400", "2400 bits a second." } };
    baud.defaultValue = "auto";
    baud.help = { "How fast the pager network sends its data.",
                  "POCSAG, the pager system most networks use, sends at 512, 1200 or 2400 bits a second. With Find it "
                  "automatically the decoder listens for all three at once.",
                  "The decoder only understands messages sent at the speed it listens for.",
                  "Leave it on Find it automatically unless you know your network's speed and want to save a little "
                  "computer power." };
    out.push_back(baud);

    auto invert = base("invert", "Swap the two tones", SettingType::Bool);
    invert.defaultValue = false;
    invert.help = { "Swaps the two tones that stand for 0 and 1.",
                    "A pager signal switches between two tones. A few networks send them the other way round.",
                    "The decoder reads the bits the other way round.",
                    "Turn it on only if a channel clearly carries pager bursts but nothing is ever decoded." };
    out.push_back(invert);

    auto tone = base("showToneOnly", "Show pages that carry no message", SettingType::Bool);
    tone.defaultValue = false;
    tone.help = { "Also lists pages that only make the pager beep.",
                  "Some pages carry no text or number: they only tell one pager to beep (a tone-only page).",
                  "Tone-only pages appear in the table with the kind Tone only.",
                  "Turn it on if you want to see every page, not only those with a message." };
    out.push_back(tone);

    auto readout = [&](const char* key, const char* label, SettingType type, const char* shortHelp) {
        auto r = base(key, label, type, kStatusGroup);
        r.readOnly = true;
        r.help.shortText = shortHelp;
        out.push_back(r);
    };
    readout("messages", "Messages", SettingType::Int, "How many messages arrived since the decoder was turned on.");
    readout("state", "State", SettingType::String, "What the decoder is doing: off, waiting, receiving or outOfBand.");
    readout("status", "Status", SettingType::String, "What the decoder is doing, in one sentence.");
    readout("outSeq", "Updates", SettingType::Int, "Counts up when the decoder has something new to show.");
    return out;
}

std::vector<dec::ViewSpec> makeViews() {
    dec::ViewSpec messages;
    messages.id = "messages";
    messages.title = "Messages";
    messages.kind = dec::ViewKind::Table;
    messages.sensitive = true;
    messages.maxRows = 500;
    messages.columns = { { "time", "Time", dec::CellKind::Time },        { "address", "Pager number", dec::CellKind::Number },
                         { "function", "Function", dec::CellKind::Number }, { "type", "Kind", dec::CellKind::Text },
                         { "baud", "Speed", dec::CellKind::Number },     { "text", "Message", dec::CellKind::Text } };
    dec::ViewSpec activity;
    activity.id = "activity";
    activity.title = "What's happening";
    activity.kind = dec::ViewKind::Log;
    activity.maxRows = 200;
    return { messages, activity };
}

const char* kindText(pocsag::Kind k) {
    switch (k) {
        case pocsag::Kind::Numeric: return "Numbers";
        case pocsag::Kind::ToneOnly: return "Tone only";
        default: return "Text";
    }
}

}  // namespace

class PagerDecoderModule : public ModuleManager::Instance {
public:
    PagerDecoderModule(std::string instanceName) : name(std::move(instanceName)), output(name, "Pager messages", makeViews()) {
        config.acquire();
        loadConfigLocked(config.conf[name]);
        config.release(true);
        ownerRegistered = zeesdr::settings().registerOwner(name, makeDescriptors(),
                                                           [this](const std::string& key, json& v) { return onSetting(key, v); });
        if (ownerRegistered) {
            zeesdr::settings().setFromModule(name, "baud", baud);
            zeesdr::settings().setFromModule(name, "invert", invert.load());
            zeesdr::settings().setFromModule(name, "showToneOnly", showToneOnly.load());
            output.registerMethods();
#ifdef ZEESDR_TESTING
            zeesdr::methods().registerMethod(name, "_test", [this](const json&, json& r) {
                std::lock_guard<std::mutex> lk(mtx);
                int blocks = splitterRunning ? 1 : 0;
                for (const auto& c : chains) blocks += c->runningBlocks();
                r = { { "runningBlocks", blocks }, { "threads", tick.joinable() ? 1 : 0 } };
                return ZSE_OK;
            });
#endif
            output.setState(dec::State::Off, kStatusOff);
        }
    }

    ~PagerDecoderModule() {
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
        vfo = sigpath::vfoManager.createVFO(name, zeesdr::VfoRef::Center, 0, kBandwidth, kPocsagSampleRate, kBandwidth,
                                            kBandwidth, true, false);
        if (!vfo) {
            // ModuleManager::Instance::enable() cannot fail, so the reason goes to the status (review M-f); isEnabled
            // stays false
            output.setState(dec::State::Off, "The pager decoder couldn't start: another receiver already uses its name.");
            return;
        }
        vfo->setSnapInterval(1);
        messages = 0;
        zeesdr::telemetry().publishNow(name, "messages", 0);  // review M-c
        lastMessageMs = 0;
        locks = 0; lastLockMs = 0; lastCarrierMs = 0; codewordsCorrected = 0; codewordsFailed = 0; lockBaud = 0; lockSwapped = false; loggedLock = false;
        carrier.reset();
        {
            std::lock_guard<std::mutex> ml(msgMtx);
            dedupe.clear();
        }
        buildChainsLocked();
        enabled = true;
        tickStop = false;
        tick = std::thread([this] { tickLoop(); });
        output.setState(dec::State::Waiting, kStatusWaiting);
    }

    void disable() {
        std::unique_lock<std::mutex> lk(mtx);
        if (!enabled) return;  // idempotent (ruling B2)
        enabled = false;
        // I7: join the tick and DSP threads, cancel engine tasks, delete the VFO, clear, then "off"
        {
            std::lock_guard<std::mutex> tl(tickMtx);
            tickStop = true;
        }
        tickCv.notify_all();
        if (tick.joinable()) tick.join();
        destroyChainsLocked();
        zeesdr::cancelEngineTasks(name);
        if (vfo) {
            sigpath::vfoManager.deleteVFO(vfo);
            vfo = nullptr;
        }
        output.clear();
        {
            std::lock_guard<std::mutex> ml(msgMtx);  // review M-b
            dedupe.clear();
        }
        messages = 0;
        zeesdr::telemetry().publishNow(name, "messages", 0);  // review M-c
        output.setState(dec::State::Off, kStatusOff);
    }

    bool isEnabled() { return enabled; }

private:
    // ---- config ----
    void loadConfigLocked(json& c) {
        if (!c.is_object()) c = json::object();
        const std::string b = c.contains("baud") && c["baud"].is_string() ? c["baud"].get<std::string>() : "auto";
        baud = (b == "512" || b == "1200" || b == "2400") ? b : "auto";
        invert = c.contains("invert") && c["invert"].is_boolean() && c["invert"].get<bool>();
        showToneOnly = c.contains("showToneOnly") && c["showToneOnly"].is_boolean() && c["showToneOnly"].get<bool>();
        c["baud"] = baud;
        c["invert"] = invert.load();
        c["showToneOnly"] = showToneOnly.load();
    }
    void saveConfig() {
        config.acquire();
        config.conf[name]["baud"] = baud;
        config.conf[name]["invert"] = invert.load();
        config.conf[name]["showToneOnly"] = showToneOnly.load();
        config.release(true);
    }

    bool onSetting(const std::string& key, json& v) {
        std::lock_guard<std::mutex> lk(mtx);
        bool rebuild = false;
        if (key == "baud") {
            const std::string b = v.get<std::string>();
            rebuild = b != baud;
            baud = b;
        }
        else if (key == "invert") {
            rebuild = v.get<bool>() != invert.load();
            invert = v.get<bool>();
        }
        else if (key == "showToneOnly") {
            showToneOnly = v.get<bool>();
        }
        else {
            return false;
        }
        saveConfig();
        // I7: rebuilt synchronously, under the module lock, only while enabled
        if (rebuild && enabled) {
            destroyChainsLocked();
            buildChainsLocked();
        }
        return true;
    }

    // ---- DSP chains (mtx held) ----
    void buildChainsLocked() {
        std::vector<int> bauds;
        if (baud == "auto") bauds = { 512, 1200, 2400 };
        else bauds = { std::stoi(baud) };
        splitter = std::make_unique<dsp::routing::Splitter<dsp::complex_t>>(vfo->output);
        for (int b : bauds) {
            auto chain = std::make_unique<PocsagChain>(b, invert.load(), [this](const pocsag::Message& m, int rate, bool) { onMessage(m, rate); });
            chain->onDiag = [this](int rate, bool swapped, int64_t syncs, int64_t corrected, int64_t failed) { onDiag(rate, swapped, syncs, corrected, failed); };
            splitter->bindStream(&chain->in);
            chains.push_back(std::move(chain));
        }
        for (auto& c : chains) c->start();
        splitter->start();
        splitterRunning = true;
    }
    void destroyChainsLocked() {
        if (splitter) splitter->stop();  // joins the splitter thread
        splitterRunning = false;
        for (auto& c : chains) c->stop();  // joins the chain threads (a message handler in flight finishes first)
        if (splitter)
            for (auto& c : chains) splitter->unbindStream(&c->in);
        chains.clear();
        splitter.reset();
    }

    // ---- messages (chain DSP threads; never the module lock, never the API) ----
    void onMessage(const pocsag::Message& m, int rate) {
        if (m.kind == pocsag::Kind::ToneOnly && !showToneOnly.load()) return;
        {
            std::lock_guard<std::mutex> ml(msgMtx);
            if (!dedupe.accept(m.address, m.function, m.text)) return;  // the same page on another speed's chain
        }
        const int64_t now = unixMs();
        output.addRow("messages", { now, m.address, m.function, kindText(m.kind), rate, m.text });
        output.log("Message received (" + std::to_string(rate) + " baud)");  // never the text or the address
        lastMessageMs = now;
        const int64_t n = ++messages;
        zeesdr::publishIfStreaming([&] { zeesdr::telemetry().publish(name, "messages", n); });
    }

    // ---- diagnostics (chain DSP threads): counts only, never content ----
    void onDiag(int rate, bool swapped, int64_t syncs, int64_t corrected, int64_t failed) {
        codewordsCorrected += corrected;
        codewordsFailed += failed;
        if (syncs > 0) {
            const int64_t now = unixMs();
            locks += syncs;
            lockBaud = rate;
            lockSwapped = swapped;
            lastLockMs = now;
            if (!loggedLock.exchange(true))
                output.log(std::string("Heard POCSAG at ") + std::to_string(rate) + " baud" + (swapped ? " (tones the other way round)" : ""));
        }
    }

    // ---- state tick (only while enabled) ----
    // Out of band is judged from telemetry only (ruling M8): while the engine meters VFOs (publishIfStreaming runs),
    // a VFO outside the band has no signalDbfs value.
    void tickLoop() {
        std::unique_lock<std::mutex> tl(tickMtx);
        while (!tickStop) {
            tickCv.wait_for(tl, std::chrono::milliseconds(500), [this] { return tickStop; });
            if (tickStop) break;
            bool streaming = false;
            zeesdr::publishIfStreaming([&] { streaming = true; });
            const bool inBand = zeesdr::telemetry().snapshot(name).contains("signalDbfs");
            if (streaming && !inBand) output.setState(dec::State::OutOfBand, kStatusOutOfBand);
            else {
                const int64_t now = unixMs();
                pagerstatus::Snapshot s;
                s.messages = messages.load();
                s.locks = locks.load();
                s.codewordsCorrected = codewordsCorrected.load();
                s.codewordsFailed = codewordsFailed.load();
                s.lockBaud = lockBaud.load();
                s.lockSwapped = lockSwapped.load();
                s.toneOnlyHidden = !showToneOnly.load();
                const int64_t lm = lastMessageMs.load(), ll = lastLockMs.load();
                s.msSinceMessage = lm ? now - lm : -1;
                s.msSinceLock = ll ? now - ll : -1;
                // a carrier is judged from the VFO's own level, only while the engine meters VFOs
                const auto snap = zeesdr::telemetry().snapshot(name);
                if (streaming && snap.contains("signalDbfs") && snap["signalDbfs"].is_number() &&
                    carrier.update(snap["signalDbfs"].get<double>()))
                    lastCarrierMs = now;
                const int64_t lc = lastCarrierMs.load();
                s.msSinceCarrier = lc ? now - lc : -1;
                output.setState(s.msSinceMessage >= 0 && s.msSinceMessage < pagerstatus::kReceivingMs ? dec::State::Receiving : dec::State::Waiting,
                                pagerstatus::describe(s));
            }
        }
    }

    std::string name;
    dec::DecoderOutput output;
    bool ownerRegistered = false;

    std::mutex mtx;  // module lock: enabled, vfo, chains, settings changes
    std::atomic<bool> enabled{ false };  // review M-e: isEnabled() reads it without the module lock
    std::string baud = "auto";
    std::atomic<bool> invert{ false }, showToneOnly{ false };
    VFOManager::VFO* vfo = nullptr;
    std::unique_ptr<dsp::routing::Splitter<dsp::complex_t>> splitter;
    bool splitterRunning = false;
    std::vector<std::unique_ptr<PocsagChain>> chains;

    std::mutex msgMtx;  // dedupe (chains' DSP threads)
    pocsag::Dedupe dedupe;
    std::atomic<int64_t> messages{ 0 }, lastMessageMs{ 0 };
    std::atomic<int64_t> locks{ 0 }, lastLockMs{ 0 }, lastCarrierMs{ 0 }, codewordsCorrected{ 0 }, codewordsFailed{ 0 };
    std::atomic<int> lockBaud{ 0 };
    std::atomic<bool> lockSwapped{ false }, loggedLock{ false };
    pagerstatus::CarrierTracker carrier;  // tick thread only

    std::mutex tickMtx;
    std::condition_variable tickCv;
    bool tickStop = false;
    std::thread tick;
};

MOD_EXPORT void _INIT_() {
    config.setPath(core::args["root"].s() + "/pager_decoder_config.json");
    config.load(json::object());
    config.enableAutoSave();
}

MOD_EXPORT ModuleManager::Instance* _CREATE_INSTANCE_(std::string name) {
    return new PagerDecoderModule(name);
}

MOD_EXPORT void _DELETE_INSTANCE_(void* instance) {
    delete (PagerDecoderModule*)instance;
}

MOD_EXPORT void _END_() {
    config.disableAutoSave();
    config.save();
}
