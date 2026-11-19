#define NOMINMAX
#include <rtl_tcp_client.h>
#include <utils/flog.h>
#include <module.h>
#include <signal_path/signal_path.h>
#include <core.h>
#include <config.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <utility>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
// ZeeSDR: the ImGui/SmGui menu (imgui.h, gui/gui.h, gui/smgui.h, gui/style.h) is replaced by settings descriptors
// (owner "source.RTL-TCP"); see docs/module-porting.md. The connection is bounded and checked (rtl_tcp_client.*,
// bounded_tcp.h): a failed start is reported with a plain-language message (zeesdr::reportSourceStartFailed), a
// server that closes or stalls while streaming is reported as lost (zeesdr::reportSourceLost), and the overloaded
// fraction is published as telemetry "overloadFraction", as for RTL-SDR. RTL-TCP never reports itself available
// (zeesdr::reportSourceAvailability), so it is never the start-up source of a fresh config (R2).
#include <zeesdr/engine.h>
#include <zeesdr/events/event_bus.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/telemetry/telemetry.h>
#include "endpoint.h"
#include "rtl_tcp_proto.h"
#include "../../rtl_sdr_source/src/overload_meter.h"

SDRPP_MOD_INFO{
    /* Name:            */ "rtl_tcp_source",
    /* Description:     */ "RTL-TCP source module for SDR++",
    /* Author:          */ "Ryzerth",
    /* Version:         */ 1, 1, 0,
    /* Max instances    */ 1
};

ConfigManager config;

namespace {
    // ZeeSDR: settings owner and constants
    const char* const SOURCE_NAME = "RTL-TCP";
    const char* const OWNER = "source.RTL-TCP";

    // Upstream's sample rates (the same list and labels as the RTL-SDR source)
    const double sampleRates[] = { 250000, 1024000, 1536000, 1792000, 1920000, 2048000, 2160000, 2400000, 2560000, 2880000, 3200000 };
    const char* const sampleRatesTxt[] = { "250KHz", "1.024MHz", "1.536MHz", "1.792MHz", "1.92MHz", "2.048MHz", "2.16MHz", "2.4MHz", "2.56MHz", "2.88MHz", "3.2MHz" };
    const int NUM_RATES = 11;
    const int DEFAULT_RATE_ID = 1; // ZeeSDR: 1.024 MS/s (2 MB/s, kind to Wi-Fi); upstream 2.4 MS/s
    static_assert(zeesdr::maxReadBytes(3200000) <= 2 * (size_t(STREAM_BUFFER_SIZE) - 1), "one read must fit one stream buffer");

    const char* const DIRECT_VALUES[] = { "off", "I", "Q" };
    const double MAX_GAIN_DB = 49.6;
    const double DEFAULT_GAIN_DB = 29.7; // the R820T step nearest 30 dB, as RTL-SDR
    const double MAX_TUNE_HZ = 4294967295.0; // the protocol's frequency is 32-bit

    const char* const DEFAULT_HOST = "localhost";
    const char* const STOP_FIRST = "Stop the radio before changing the server.";

    std::vector<zeesdr::SettingDescriptor> makeDescriptors() {
        using zeesdr::SettingDescriptor;
        using zeesdr::SettingType;
        using zeesdr::Tier;

        SettingDescriptor host;
        host.key = "host";
        host.group = "Server";
        host.label = "Server";
        host.type = SettingType::String;
        host.defaultValue = DEFAULT_HOST;
        host.tier = Tier::Simple;
        host.help = { "The computer that shares its RTL-SDR with rtl_tcp: its name or IP address.",
                      "rtl_tcp is a small program that shares an RTL-SDR over the network. Run it on the computer the "
                      "dongle is plugged into (for example a Raspberry Pi) with: rtl_tcp -a 0.0.0.0. Then type that "
                      "computer's name (raspberrypi.local) or IP address (192.168.1.20) here. You can add the port "
                      "after a colon (192.168.1.20:1234); Port is then set too.",
                      "ZeeSDR connects to this computer the next time you press Start. It cannot be changed while "
                      "receiving: stop first.",
                      "When your RTL-SDR is plugged into another computer. Use localhost when rtl_tcp runs on this "
                      "computer." };
        host.related = { "port" };

        SettingDescriptor port;
        port.key = "port";
        port.group = "Server";
        port.label = "Port";
        port.type = SettingType::Int;
        port.min = 1;
        port.max = 65535;
        port.step = 1;
        port.defaultValue = 1234;
        port.tier = Tier::Simple;
        port.help = { "The network port rtl_tcp listens on. Usually 1234.",
                      "rtl_tcp listens on port 1234 unless it was started with -p and another number. The port here "
                      "must match it.",
                      "ZeeSDR connects to this port the next time you press Start. It cannot be changed while "
                      "receiving: stop first.",
                      "Only when rtl_tcp was started with a different port (rtl_tcp -p 5555)." };
        port.related = { "host" };

        SettingDescriptor gainMode;
        gainMode.key = "gainMode";
        gainMode.group = "Gain";
        gainMode.label = "Gain mode";
        gainMode.type = SettingType::Enum;
        gainMode.options = { { "auto", "Automatic", "The tuner adjusts its own gain." },
                             { "manual", "Manual", "You choose the gain yourself." } };
        gainMode.defaultValue = "auto";
        gainMode.tier = Tier::Simple;
        gainMode.help = { "Let the dongle choose how much to amplify the signal (automatic) or set it yourself (manual).",
                          "Gain is amplification applied before the signal is digitised. Too little and weak "
                          "stations vanish into the noise, too much and strong stations overload the receiver and "
                          "produce false signals. Automatic mode is the same as the Tuner AGC option in SDR++.",
                          "In manual mode the Gain setting appears. In automatic mode the noise floor in the "
                          "waterfall may rise and fall as the tuner adapts. Takes effect immediately.",
                          "Leave on Automatic to start with. Switch to Manual when strong signals (FM broadcast, "
                          "pagers) cause ghost signals, or when you want a steady noise floor." };
        gainMode.related = { "gain" };

        SettingDescriptor gain;
        gain.key = "gain";
        gain.group = "Gain";
        gain.label = "Gain";
        gain.unit = "dB";
        gain.type = SettingType::Float;
        gain.min = 0;
        gain.max = MAX_GAIN_DB;
        gain.step = 0.1;
        gain.defaultValue = DEFAULT_GAIN_DB;
        gain.tier = Tier::Simple;
        gain.visibleWhen = "gainMode=='manual'";
        gain.help = { "How much the dongle amplifies the signal, in decibels (dB).",
                      "The tuner can only use certain gain steps. The rtl_tcp server says which tuner the dongle has "
                      "when ZeeSDR connects, and the value you enter is sent as the nearest step that tuner supports.",
                      "Higher gain makes weak signals louder and the noise floor higher; too high and strong "
                      "signals overload the receiver (you get an overload warning and ghost signals).",
                      "Raise it until the signal you want stands clearly above the noise, and lower it if you see "
                      "overload warnings or the same signal appearing in several places." };
        gain.related = { "gainMode" };

        SettingDescriptor sampleRate;
        sampleRate.key = "sampleRate";
        sampleRate.group = "Device";
        sampleRate.label = "Sample rate";
        sampleRate.unit = "S/s";
        sampleRate.type = SettingType::Enum;
        for (int i = 0; i < NUM_RATES; i++) {
            sampleRate.options.push_back({ std::to_string((long long)sampleRates[i]), sampleRatesTxt[i], "" });
        }
        sampleRate.defaultValue = std::to_string((long long)sampleRates[DEFAULT_RATE_ID]);
        sampleRate.tier = Tier::Advanced;
        sampleRate.help = { "How many samples per second the dongle sends: this is the width of spectrum you see.",
                            "The visible bandwidth is about equal to the sample rate. Over the network every sample "
                            "costs 2 bytes, so 1.024 MHz needs about 2 MB/s and 2.4 MHz about 5 MB/s; Wi-Fi may drop "
                            "samples at the higher rates.",
                            "Changing it rescales the spectrum and waterfall. It cannot be changed while receiving.",
                            "Leave at 1.024 MHz unless you need a wider view and your network keeps up." };

        SettingDescriptor direct;
        direct.key = "directSampling";
        direct.group = "Device";
        direct.label = "Direct sampling";
        direct.type = SettingType::Enum;
        direct.options = { { "off", "Disabled", "Normal reception through the tuner." },
                           { "I", "I branch", "Bypass the tuner using the I input." },
                           { "Q", "Q branch", "Bypass the tuner using the Q input." } };
        direct.defaultValue = "off";
        direct.tier = Tier::Advanced;
        direct.help = { "Listen to the lowest frequencies (below about 24 MHz) by bypassing the tuner.",
                        "Most RTL-SDR dongles cannot tune below 24 MHz. Direct sampling feeds the signal straight "
                        "to the converter. It needs a dongle modified for it (or one made for it, such as the "
                        "RTL-SDR Blog V3 with the Q branch) and usually a good antenna for HF.",
                        "Shortwave and AM signals appear when tuned below 24 MHz; reception above that is poor. "
                        "Takes effect immediately.",
                        "Only for HF and shortwave listening with a suitable dongle. Leave Disabled otherwise." };

        SettingDescriptor ppm;
        ppm.key = "ppm";
        ppm.group = "Device";
        ppm.label = "Frequency correction";
        ppm.unit = "ppm";
        ppm.type = SettingType::Int;
        ppm.min = -1000000;
        ppm.max = 1000000;
        ppm.step = 1;
        ppm.defaultValue = 0;
        ppm.tier = Tier::Advanced;
        ppm.help = { "Corrects the dongle's clock error, in parts per million.",
                     "The cheap crystal inside a dongle runs a little fast or slow, so every signal appears slightly "
                     "away from its real frequency. The error scales with frequency: 50 ppm is 5 kHz at 100 MHz.",
                     "Shifts every signal sideways by the same proportion. Takes effect immediately.",
                     "When a signal of known frequency (a broadcast station or a time signal) appears off by a "
                     "fixed amount. Leave at 0 otherwise." };

        SettingDescriptor biasT;
        biasT.key = "biasT";
        biasT.group = "Device";
        biasT.label = "Bias T";
        biasT.type = SettingType::Bool;
        biasT.defaultValue = false;
        biasT.tier = Tier::Advanced;
        biasT.help = { "Powers an antenna amplifier through the antenna cable.",
                       "A bias tee puts 4.5 V on the antenna connector so an active antenna or low noise amplifier "
                       "(LNA) can be powered through the same cable. Only dongles with the feature, such as the "
                       "RTL-SDR Blog V3 and V4, support it, and only rtl_tcp versions that know the command.",
                       "Sends power up the antenna cable — only enable for powered antennas/LNAs. Connecting an "
                       "antenna that does not expect power (a passive antenna with a DC path to ground, or another "
                       "receiver) can damage it or the dongle. Takes effect immediately.",
                       "Only for antennas/LNAs that are designed to take power from the cable. Leave off otherwise." };

        SettingDescriptor offset;
        offset.key = "offsetTuning";
        offset.group = "Device";
        offset.label = "Offset tuning";
        offset.type = SettingType::Bool;
        offset.defaultValue = false;
        offset.tier = Tier::Advanced;
        offset.help = { "Moves the dongle's own interference spike away from the centre of the spectrum.",
                        "Many dongles show a spike in the middle of the spectrum (the DC spike). Offset tuning tunes "
                        "slightly off and corrects for it digitally. It works with R820T and R828D tuners only.",
                        "The central spike gets smaller. Takes effect immediately.",
                        "If the spike in the middle of the spectrum bothers you. Leave off otherwise." };

        SettingDescriptor rtlAgc;
        rtlAgc.key = "rtlAgc";
        rtlAgc.group = "Gain";
        rtlAgc.label = "RTL AGC";
        rtlAgc.type = SettingType::Bool;
        rtlAgc.defaultValue = false;
        rtlAgc.tier = Tier::Advanced;
        rtlAgc.help = { "Turns on the digital automatic gain control inside the dongle's RTL2832U chip.",
                        "This is a second, separate automatic gain stage after the tuner. It is crude and can make "
                        "signal levels pump up and down.",
                        "Signal levels are adjusted automatically. Takes effect immediately.",
                        "Leave off. Only turn on when experimenting, or in direct sampling mode where the tuner "
                        "gain does not apply." };
        rtlAgc.related = { "gainMode" };

        // ZeeSDR: read-only readout (schema only; the value arrives as telemetry from the reader while running)
        SettingDescriptor overloadFraction;
        overloadFraction.key = "overloadFraction";
        overloadFraction.group = "Signal level";
        overloadFraction.label = "Overload";
        overloadFraction.type = SettingType::Float;
        overloadFraction.min = 0;
        overloadFraction.max = 1;
        overloadFraction.tier = Tier::Simple;
        overloadFraction.readOnly = true;
        overloadFraction.help.shortText = "How much of the signal is clipping in the receiver. Above 0.01 means the gain is too high.";
        overloadFraction.related = { "gain", "gainMode" };

        return { host, port, gainMode, gain, sampleRate, direct, ppm, biasT, offset, rtlAgc, overloadFraction };
    }

    int rateIdOf(double sr) {
        for (int i = 0; i < NUM_RATES; i++) {
            if (sampleRates[i] == sr) { return i; }
        }
        return -1;
    }

    double nowSeconds() {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
}

class RTLTCPSourceModule : public ModuleManager::Instance {
public:
    RTLTCPSourceModule(std::string name) {
        this->name = name;

        // Load config (ZeeSDR: every value is untrusted and validated; the repaired values are written back)
        config.acquire();
        loadConfigLocked(config.conf);
        config.release(true);

        // Update samplerate
        sampleRate = sampleRates[srId];

        // Register source
        handler.ctx = this;
        handler.selectHandler = menuSelected;
        handler.deselectHandler = menuDeselected;
        handler.menuHandler = menuHandler;
        handler.startHandler = start;
        handler.stopHandler = stop;
        handler.tuneHandler = tune;
        handler.stream = &stream;

        // ZeeSDR: settings descriptors instead of the menu. Refused (logged by the registry) only if something else
        // already registered "source.RTL-TCP".
        ownerRegistered = zeesdr::settings().registerOwner(OWNER, makeDescriptors(), [this](const std::string& key, json& value) {
            return onSettingChanged(key, value);
        });
        pushValues();

        // ZeeSDR: never zeesdr::reportSourceAvailability(SOURCE_NAME, true) (R2): a network source that reported a
        // device would be picked on every PC without a dongle, and a beginner's first Start would try localhost.
        sigpath::sourceManager.registerSource(SOURCE_NAME, &handler);
    }

    ~RTLTCPSourceModule() {
        stop(this);
        sigpath::sourceManager.unregisterSource(SOURCE_NAME);
        if (ownerRegistered) { zeesdr::settings().unregisterOwner(OWNER); } // not under mtx: waits for in-flight handlers
    }

    void postInit() {}

    void enable() {
        enabled = true;
    }

    void disable() {
        enabled = false;
    }

    bool isEnabled() {
        return enabled;
    }

private:
    // ZeeSDR: upstream's config keys, read with type checks. The host goes through the endpoint parser (R34): an
    // invalid one becomes localhost with a warning, and one that carries a port sets the port and is stored without it.
    void loadConfigLocked(json& c) {
        if (!c.is_object()) { c = json::object(); }
        host = DEFAULT_HOST;
        port = 1234;
        bool portFromHost = false;
        if (c.contains("host")) {
            const auto ep = c["host"].is_string() ? zeesdr::parseRtlTcpEndpoint(c["host"].get<std::string>()) : zeesdr::RtlTcpEndpoint{};
            if (ep.ok) {
                host = ep.host;
                if (ep.port) {
                    port = *ep.port;
                    portFromHost = true;
                }
            }
            else {
                flog::warn("RTLTCPSourceModule: the server name in rtl_tcp_config.json is not valid, using localhost");
            }
        }
        if (!portFromHost && c.contains("port") && c["port"].is_number_integer()) {
            const long long p = c["port"].get<long long>();
            if (p >= 1 && p <= 65535) { port = (int)p; }
        }
        srId = DEFAULT_RATE_ID;
        if (c.contains("sampleRate") && c["sampleRate"].is_number()) {
            int id = rateIdOf(c["sampleRate"].get<double>());
            if (id >= 0) { srId = id; }
        }
        directSamplingId = 0;
        if (c.contains("directSamplingMode") && c["directSamplingMode"].is_number_integer()) {
            directSamplingId = (int)std::clamp<long long>(c["directSamplingMode"].get<long long>(), 0, 2);
        }
        ppm = 0;
        if (c.contains("ppm") && c["ppm"].is_number_integer()) {
            ppm = (int)std::clamp<long long>(c["ppm"].get<long long>(), -1000000, 1000000);
        }
        // ZeeSDR: gain in dB ("gainDb"); upstream stored a gain index ("gainIndex"), read on the R820T table
        gainDb = DEFAULT_GAIN_DB;
        if (c.contains("gainDb") && c["gainDb"].is_number() && std::isfinite(c["gainDb"].get<double>())) {
            gainDb = std::clamp(c["gainDb"].get<double>(), 0.0, MAX_GAIN_DB);
        }
        else if (c.contains("gainIndex") && c["gainIndex"].is_number_integer()) {
            const auto& table = zeesdr::tunerGainTable(5);
            gainDb = table[(size_t)std::clamp<long long>(c["gainIndex"].get<long long>(), 0, (long long)table.size() - 1)] / 10.0;
        }
        auto flag = [&](const char* k, bool def) { return c.contains(k) && c[k].is_boolean() ? c[k].get<bool>() : def; };
        biasTee = flag("biasTee", false);
        offsetTuning = flag("offsetTuning", false);
        rtlAGC = flag("rtlAGC", false);
        tunerAGC = flag("tunerAGC", true); // ZeeSDR: automatic gain by default (upstream: manual at index 0)

        c["host"] = host;
        c["port"] = port;
        c["sampleRate"] = sampleRates[srId];
        c["directSamplingMode"] = directSamplingId;
        c["ppm"] = ppm;
        c["gainDb"] = gainDb;
        c.erase("gainIndex");
        c["biasTee"] = biasTee;
        c["offsetTuning"] = offsetTuning;
        c["rtlAGC"] = rtlAGC;
        c["tunerAGC"] = tunerAGC;
    }

    void saveConfig(const char* key, const json& value) {
        config.acquire();
        config.conf[key] = value;
        config.release(true);
    }

    void pushValues() {
        if (!ownerRegistered) { return; }
        std::vector<std::pair<const char*, json>> values;
        {
            std::lock_guard<std::mutex> lck(mtx);
            values = { { "host", host },
                       { "port", port },
                       { "gainMode", tunerAGC ? "auto" : "manual" },
                       { "gain", gainDb },
                       { "sampleRate", std::to_string((long long)sampleRates[srId]) },
                       { "directSampling", DIRECT_VALUES[directSamplingId] },
                       { "ppm", ppm },
                       { "biasT", biasTee },
                       { "offsetTuning", offsetTuning },
                       { "rtlAgc", rtlAGC } };
        }
        // Not under mtx: the registry emits onValueChanged
        for (const auto& [key, v] : values) { zeesdr::settings().setFromModule(OWNER, key, v); }
    }

    // The server's gain index for gainDb on the tuner it reported (nearest step; R820T when unknown)
    int gainIndexLocked() const {
        return zeesdr::gainIndexForDb(tunerType, gainDb);
    }

    // Tuner gain mode and gain as upstream's menu applied them while running. Caller holds mtx.
    bool applyTunerGainLocked() {
        if (tunerAGC) { return client->setGainMode(0); }
        return client->setGainMode(1) && client->setGainIndex(gainIndexLocked());
    }

    void logSendFailure(const char* what) {
        flog::warn("RTLTCPSourceModule '{0}': could not send {1} to the rtl_tcp server", name, what);
    }

    // ---- settings handler (replaces menuHandler); runs inside SettingsRegistry::set() ----

    bool onSettingChanged(const std::string& key, json& value) {
        if (key == "host") {
            const auto ep = zeesdr::parseRtlTcpEndpoint(value.get<std::string>());
            if (!ep.ok) {
                zeesdr::SettingsRegistry::rejectReason(ep.error);
                return false;
            }
            {
                std::lock_guard<std::mutex> lck(mtx);
                if (running) {
                    zeesdr::SettingsRegistry::rejectReason(STOP_FIRST);
                    return false;
                }
                host = ep.host;
                if (ep.port) { port = *ep.port; }
            }
            value = ep.host; // stored without the port
            saveConfig("host", ep.host);
            if (ep.port) {
                saveConfig("port", *ep.port);
                zeesdr::settings().setFromModule(OWNER, "port", *ep.port);
            }
            return true;
        }

        if (key == "port") {
            std::lock_guard<std::mutex> lck(mtx);
            if (running) {
                zeesdr::SettingsRegistry::rejectReason(STOP_FIRST);
                return false;
            }
            port = std::clamp(value.get<int>(), 1, 65535);
            saveConfig("port", port);
            return true;
        }

        if (key == "sampleRate") {
            const int id = rateIdOf(std::atof(value.get<std::string>().c_str()));
            if (id < 0 || std::to_string((long long)sampleRates[id]) != value.get<std::string>()) { return false; }
            bool sel;
            {
                std::lock_guard<std::mutex> lck(mtx);
                if (running) {
                    zeesdr::SettingsRegistry::rejectReason(STOP_FIRST);
                    return false;
                }
                srId = id;
                sampleRate = sampleRates[id];
                saveConfig("sampleRate", sampleRate);
                sel = selected;
            }
            if (sel) { core::setInputSampleRate(sampleRates[id]); }
            return true;
        }

        if (key == "directSampling") {
            const std::string text = value.get<std::string>();
            int mode = -1;
            for (int i = 0; i < 3; i++) {
                if (text == DIRECT_VALUES[i]) { mode = i; }
            }
            if (mode < 0) { return false; }
            std::lock_guard<std::mutex> lck(mtx);
            directSamplingId = mode;
            if (running && !(client->setDirectSampling(directSamplingId) && client->setGainIndex(gainIndexLocked()))) {
                logSendFailure("direct sampling");
            }
            saveConfig("directSamplingMode", directSamplingId);
            return true;
        }

        if (key == "ppm") {
            std::lock_guard<std::mutex> lck(mtx);
            ppm = std::clamp(value.get<int>(), -1000000, 1000000);
            if (running && !client->setPPM(ppm)) { logSendFailure("the frequency correction"); }
            saveConfig("ppm", ppm);
            return true;
        }

        if (key == "gainMode") {
            std::lock_guard<std::mutex> lck(mtx);
            tunerAGC = value.get<std::string>() == "auto";
            if (running && !applyTunerGainLocked()) { logSendFailure("the gain mode"); }
            saveConfig("tunerAGC", tunerAGC);
            return true;
        }

        if (key == "gain") {
            std::lock_guard<std::mutex> lck(mtx);
            gainDb = std::clamp(value.get<double>(), 0.0, MAX_GAIN_DB);
            if (running && !tunerAGC && !client->setGainIndex(gainIndexLocked())) { logSendFailure("the gain"); }
            saveConfig("gainDb", gainDb);
            return true;
        }

        if (key == "biasT") {
            std::lock_guard<std::mutex> lck(mtx);
            biasTee = value.get<bool>();
            if (running && !client->setBiasTee(biasTee)) { logSendFailure("bias T"); }
            saveConfig("biasTee", biasTee);
            return true;
        }

        if (key == "offsetTuning") {
            std::lock_guard<std::mutex> lck(mtx);
            offsetTuning = value.get<bool>();
            if (running && !client->setOffsetTuning(offsetTuning)) { logSendFailure("offset tuning"); }
            saveConfig("offsetTuning", offsetTuning);
            return true;
        }

        if (key == "rtlAgc") {
            std::lock_guard<std::mutex> lck(mtx);
            rtlAGC = value.get<bool>();
            if (running) {
                bool sent = client->setAGCMode(rtlAGC);
                if (!rtlAGC && !tunerAGC) { sent = sent && client->setGainIndex(gainIndexLocked()); }
                if (!sent) { logSendFailure("RTL AGC"); }
            }
            saveConfig("rtlAGC", rtlAGC);
            return true;
        }

        return false;
    }

    // ---- source handlers ----

    static void menuSelected(void* ctx) {
        RTLTCPSourceModule* _this = (RTLTCPSourceModule*)ctx;
        double sr;
        {
            std::lock_guard<std::mutex> lck(_this->mtx);
            _this->selected = true;
            sr = _this->sampleRate;
        }
        core::setInputSampleRate(sr);
        flog::info("RTLTCPSourceModule '{0}': Menu Select!", _this->name);
    }

    static void menuDeselected(void* ctx) {
        RTLTCPSourceModule* _this = (RTLTCPSourceModule*)ctx;
        {
            std::lock_guard<std::mutex> lck(_this->mtx);
            _this->selected = false;
        }
        flog::info("RTLTCPSourceModule '{0}': Menu Deselect!", _this->name);
    }

    static void start(void* ctx) {
        RTLTCPSourceModule* _this = (RTLTCPSourceModule*)ctx;
        std::string error;
        {
            std::lock_guard<std::mutex> lck(_this->mtx);
            if (_this->running) { return; }
            error = _this->startLocked();
        }
        if (!error.empty()) {
            // ZeeSDR: upstream logged and returned; report it so zse_start fails with a message the user can act on
            flog::error("RTLTCPSourceModule '{0}': {1}", _this->name, error);
            zeesdr::reportSourceStartFailed(SOURCE_NAME, error);
            return;
        }
        flog::info("RTLTCPSourceModule '{0}': Start!", _this->name);
    }

    // Connects, checks the greeting, sends the settings and starts the reader. "" or the message for the user. Caller
    // holds mtx. Every wait is bounded (about 13 s in all; rtl_tcp_client.cpp).
    std::string startLocked() {
        auto c = std::make_unique<rtltcp::Client>(&stream);
        std::string error = c->open(host, port);
        if (!error.empty()) { return error; }
        tunerType = c->greeting().tunerType;
        flog::info("RTLTCPSourceModule '{0}': connected to {1}:{2} (tuner type {3}, {4} gain steps)", name, host, port,
                   c->greeting().tunerType, c->greeting().gainCount);
        client = std::move(c);

        // Sync settings
        bool sent = client->setFrequency(std::clamp(freq, 0.0, MAX_TUNE_HZ)) && client->setSampleRate(sampleRate) &&
                    client->setPPM(ppm) && client->setDirectSampling(directSamplingId) && client->setAGCMode(rtlAGC) &&
                    client->setBiasTee(biasTee) && client->setOffsetTuning(offsetTuning) && applyTunerGainLocked();
        if (!sent) {
            client.reset(); // closes
            return zeesdr::setupFailedText(host, port);
        }

        overload.reset(sampleRate);
        rtltcp::Client::Hooks hooks;
        hooks.onData = [this](const uint8_t* bytes, size_t n) { onData(bytes, n); };
        hooks.onEnd = [this](rtltcp::Client::End end) {
            // ZeeSDR: the engine emits DEVICE_LOST and stops the source on its own thread (stop() joins the reader)
            const char* message = end == rtltcp::Client::End::Closed ? "The rtl_tcp server closed the connection."
                                                                     : "No data from the rtl_tcp server for 10 seconds.";
            flog::error("RTLTCPSourceModule '{0}': {1}", name, message);
            zeesdr::reportSourceLost(SOURCE_NAME, message);
        };
        client->startReader(sampleRate, std::move(hooks));
        running = true;
        return "";
    }

    // ZeeSDR: on the reader thread: overload events and telemetry, as the RTL-SDR source's asyncHandler
    void onData(const uint8_t* bytes, size_t n) {
        if (auto r = overload.process(bytes, n, nowSeconds())) {
            zeesdr::events().emit(ZSE_EVT_OVERLOAD, SOURCE_NAME, json{ { "overloaded", r->overloaded }, { "fraction", r->fraction } });
        }
        if (auto f = overload.takeWindowFraction()) {
            const double fraction = std::round(*f * 1000.0) / 1000.0; // 0.001 steps, so repeats dedupe in Telemetry
            zeesdr::publishIfStreaming([fraction] { zeesdr::telemetry().publish(OWNER, "overloadFraction", fraction); });
        }
    }

    static void stop(void* ctx) {
        RTLTCPSourceModule* _this = (RTLTCPSourceModule*)ctx;
        {
            std::lock_guard<std::mutex> lck(_this->mtx);
            if (!_this->running) { return; }
            _this->running = false;
            // ZeeSDR: cancel, join the reader, then close the socket (R11)
            _this->client->close();
            _this->client.reset();
        }
        // ZeeSDR: the reader has returned, so nothing publishes after this: drop the overload readout
        zeesdr::telemetry().clearOwner(OWNER);
        flog::info("RTLTCPSourceModule '{0}': Stop!", _this->name);
    }

    static void tune(double freq, void* ctx) {
        RTLTCPSourceModule* _this = (RTLTCPSourceModule*)ctx;
        std::lock_guard<std::mutex> lck(_this->mtx);
        // ZeeSDR: the protocol's frequency is 32-bit; clamp instead of wrapping
        double f = std::isfinite(freq) ? freq : 0.0;
        if (f > MAX_TUNE_HZ) {
            flog::warn("RTLTCPSourceModule '{0}': {1} Hz is above what rtl_tcp can tune, using {2} Hz", _this->name, freq, MAX_TUNE_HZ);
        }
        f = std::clamp(f, 0.0, MAX_TUNE_HZ);
        if (_this->running && !_this->client->setFrequency(f)) { _this->logSendFailure("the frequency"); }
        _this->freq = freq;
        flog::info("RTLTCPSourceModule '{0}': Tune: {1}!", _this->name, freq);
    }

    // ZeeSDR: no menu any more (SourceManager::showSelectedMenu is never called headless)
    static void menuHandler(void* ctx) {}

    std::string name;
    bool enabled = true;
    dsp::stream<dsp::complex_t> stream;
    double sampleRate;
    SourceManager::SourceHandler handler;
    std::unique_ptr<rtltcp::Client> client;
    bool running = false;
    double freq = 100000000; // ZeeSDR: was uninitialised

    std::string host = DEFAULT_HOST; // ZeeSDR: was char ip[1024]; stored without a port
    int port = 1234;
    int srId = DEFAULT_RATE_ID;
    int directSamplingId = 0;
    int ppm = 0;
    double gainDb = DEFAULT_GAIN_DB; // ZeeSDR: dB, mapped to the server's gain index (was int gain, an index)
    bool biasTee = false;
    bool offsetTuning = false;
    bool rtlAGC = false;
    bool tunerAGC = true;

    // ZeeSDR additions
    // mtx guards everything above (except the stream and what the reader owns) and every command sent, between the
    // settings handler, the source callbacks and the destructor. Never held while calling core::setInputSampleRate or
    // the registry's set(), and never by the reader thread (stop() joins it with mtx held).
    std::mutex mtx;
    bool ownerRegistered = false;
    bool selected = false;
    uint32_t tunerType = 0;          // from the server's greeting (0 unknown: the R820T table)
    zeesdr::OverloadMeter overload;  // owned by the reader while running
};

MOD_EXPORT void _INIT_() {
    config.setPath(core::args["root"].s() + "/rtl_tcp_config.json");
    config.load(json({}));
    config.enableAutoSave();
}

MOD_EXPORT ModuleManager::Instance* _CREATE_INSTANCE_(std::string name) {
    return new RTLTCPSourceModule(name);
}

MOD_EXPORT void _DELETE_INSTANCE_(ModuleManager::Instance* instance) {
    delete (RTLTCPSourceModule*)instance;
}

MOD_EXPORT void _END_() {
    config.disableAutoSave();
    config.save();
}
