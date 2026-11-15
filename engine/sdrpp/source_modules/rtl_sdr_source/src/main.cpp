#define NOMINMAX
#include <utils/flog.h>
#include <module.h>
#include <signal_path/signal_path.h>
#include <core.h>
#include <config.h>
#include <rtl-sdr.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
// ZeeSDR: the ImGui/SmGui menu (gui/gui.h, gui/style.h, gui/smgui.h) is replaced by settings descriptors (owner
// "source.RTL-SDR"); see docs/module-porting.md and docs/upstream-sync.md. Device open/close and the sample worker
// are unchanged except for overload counting and detection of an unexpectedly ended read thread.
#include <zeesdr/engine.h>
#include <zeesdr/events/event_bus.h>
#include <zeesdr/settings/registry.h>
#include "overload_meter.h"

SDRPP_MOD_INFO{
    /* Name:            */ "rtl_sdr_source",
    /* Description:     */ "RTL-SDR source module for SDR++",
    /* Author:          */ "Ryzerth",
    /* Version:         */ 0, 1, 0,
    /* Max instances    */ 1
};

ConfigManager config;

const double sampleRates[] = {
    250000,
    1024000,
    1536000,
    1792000,
    1920000,
    2048000,
    2160000,
    2400000,
    2560000,
    2880000,
    3200000
};

const char* sampleRatesTxt[] = {
    "250KHz",
    "1.024MHz",
    "1.536MHz",
    "1.792MHz",
    "1.92MHz",
    "2.048MHz",
    "2.16MHz",
    "2.4MHz",
    "2.56MHz",
    "2.88MHz",
    "3.2MHz"
};

namespace {
    // ZeeSDR: settings owner and constants
    const char* const SOURCE_NAME = "RTL-SDR";
    const char* const OWNER = "source.RTL-SDR";
    const int NUM_RATES = 11;
    const int DEFAULT_RATE_ID = 7; // 2.4 MS/s, what upstream stored for a device it had not seen before
    const int MAX_DEVICES = 32;

    // Tuner gain table of the R820T/R828D in tenths of a dB: used until a device reports its own table, and when
    // there is no device, so the gain setting has a sane range (0 to 49.6 dB) at all times.
    const std::vector<int> DEFAULT_GAINS = { 0, 9, 14, 27, 37, 77, 87, 125, 144, 157, 166, 197, 207, 229, 254,
                                             280, 297, 328, 338, 364, 372, 386, 402, 421, 434, 439, 445, 480, 496 };

    thread_local bool tlSnapWorker = false; // true on the gain snap worker thread (see onSettingChanged "gain")

    struct DevInfo {
        std::string key;   // setting value: the serial number, or "index:N" when it has none
        std::string label; // for the user
    };

    // Everything the settings schema and values are built from, copied under the module mutex.
    struct Snapshot {
        std::vector<DevInfo> devs;
        std::string selectedKey;
        std::vector<int> gains;
        int srId = DEFAULT_RATE_ID, directSampling = 0, ppm = 0, gainId = 0;
        bool biasT = false, offsetTuning = false, rtlAgc = false, tunerAgc = true;
    };

    // USB strings come straight from the device: any bytes, any length. Keep printable ASCII only so they are safe
    // in JSON, in a setting key and on screen.
    std::string sanitize(const char* s) {
        std::string out;
        for (size_t i = 0; s && i < 255 && s[i]; i++) {
            unsigned char c = (unsigned char)s[i];
            out += (c >= 0x20 && c < 0x7F) ? (char)c : '?';
        }
        size_t b = out.find_first_not_of(' ');
        if (b == std::string::npos) { return ""; }
        out = out.substr(b, out.find_last_not_of(' ') - b + 1);
        if (out.size() > 64) { out.resize(64); }
        return out;
    }

    int nearestGainId(const std::vector<int>& gains, int tenths) {
        int best = 0;
        for (int i = 1; i < (int)gains.size(); i++) {
            if (std::abs(gains[i] - tenths) < std::abs(gains[best] - tenths)) { best = i; }
        }
        return best;
    }

    // Reads the tuner gain table of an open device (sorted, tenths of dB). Never empty: an unknown tuner without a
    // table gets the default one so the gain setting keeps a range.
    std::vector<int> queryGains(rtlsdr_dev_t* dev) {
        std::vector<int> gains;
        int n = rtlsdr_get_tuner_gains(dev, NULL);
        if (n > 0) {
            gains.resize(std::min(n, 256));
            int got = rtlsdr_get_tuner_gains(dev, gains.data());
            gains.resize((size_t)std::clamp(got, 0, (int)gains.size()));
        }
        std::sort(gains.begin(), gains.end());
        if (gains.empty()) { gains = DEFAULT_GAINS; }
        return gains;
    }

    std::vector<DevInfo> enumerateDevices() {
        std::vector<DevInfo> devs;
        int count = std::clamp<int>(rtlsdr_get_device_count(), 0, (int)MAX_DEVICES);
        std::set<std::string> used;
        for (int i = 0; i < count; i++) {
            char venBuf[256] = {}, prodBuf[256] = {}, snBuf[256] = {};
            const char* devName = rtlsdr_get_device_name(i);
            if (rtlsdr_get_device_usb_strings(i, venBuf, prodBuf, snBuf) != 0) {
                venBuf[0] = prodBuf[0] = snBuf[0] = 0;
            }
            venBuf[255] = prodBuf[255] = snBuf[255] = 0;

            std::string ven = sanitize(venBuf), prod = sanitize(prodBuf), serial = sanitize(snBuf);
            std::string base = (!ven.empty() && !prod.empty()) ? (ven + " " + prod) : sanitize(devName);
            if (base.empty()) { base = "RTL-SDR"; }

            std::string key = serial.empty() ? ("index:" + std::to_string(i)) : serial;
            std::string label = base + " [" + (serial.empty() ? "No Serial" : serial) + "]";
            if (!used.insert(key).second) {
                // Two dongles with the same serial (cheap dongles all ship as 00000001): tell them apart by position
                key += "#" + std::to_string(i);
                used.insert(key);
                label += " #" + std::to_string(i) + " (same serial as another dongle)";
            }
            devs.push_back({ key, label });
        }
        return devs;
    }

    std::vector<zeesdr::SettingDescriptor> makeDescriptors(const Snapshot& s) {
        using zeesdr::EnumOption;
        using zeesdr::SettingDescriptor;
        using zeesdr::SettingType;
        using zeesdr::Tier;

        SettingDescriptor device;
        device.key = "device";
        device.group = "Device";
        device.label = "RTL-SDR dongle";
        device.type = SettingType::Enum;
        for (const auto& d : s.devs) { device.options.push_back({ d.key, d.label, "" }); }
        if (device.options.empty()) {
            device.options.push_back({ "", "No RTL-SDR found. Plug one in and use Refresh devices.", "" });
        }
        device.defaultValue = device.options[0].value;
        device.tier = Tier::Simple;
        device.help = { "Which RTL-SDR USB dongle to listen with.",
                        "Each dongle is identified by its serial number, so ZeeSDR remembers the settings of every "
                        "dongle even if you move it to another USB port. A dongle without a serial number is listed "
                        "as index:N (its position in the list of connected dongles), which can change when other "
                        "dongles are plugged in or removed. Dongles that share a serial number are told apart by "
                        "adding #N.",
                        "Choosing a dongle loads that dongle's saved sample rate, gain and options and updates the "
                        "gain range to what its tuner supports. It cannot be changed while receiving: stop first.",
                        "Only when you have more than one dongle. If your dongle is not listed, plug it in and use "
                        "Refresh devices." };
        device.related = { "refresh" };

        SettingDescriptor refresh;
        refresh.key = "refresh";
        refresh.group = "Device";
        refresh.label = "Refresh devices";
        refresh.type = SettingType::Action;
        refresh.tier = Tier::Simple;
        refresh.help = { "Look for connected RTL-SDR dongles again.",
                         "ZeeSDR only scans the USB ports when it starts, when you press this and when you press "
                         "play. Use it after plugging a dongle in or out.",
                         "The list of dongles is updated, and the selection stays on the same dongle if it is still "
                         "connected. It cannot run while receiving.",
                         "After plugging in or removing a dongle. If nothing is found on Windows, the dongle may "
                         "still need the WinUSB driver (install it with Zadig)." };
        refresh.related = { "device" };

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
                          "produce false signals. Automatic mode is the same as the Tuner AGC option in the advanced "
                          "settings.",
                          "In manual mode the Gain setting appears. In automatic mode the noise floor in the "
                          "waterfall may rise and fall as the tuner adapts.",
                          "Leave on Automatic to start with. Switch to Manual when strong signals (FM broadcast, "
                          "pagers) cause ghost signals, or when you want a steady noise floor." };
        gainMode.related = { "gain", "tunerAgc" };

        SettingDescriptor gain;
        gain.key = "gain";
        gain.group = "Gain";
        gain.label = "Gain";
        gain.unit = "dB";
        gain.type = SettingType::Float;
        gain.min = s.gains.front() / 10.0;
        gain.max = s.gains.back() / 10.0;
        gain.step = 0.1;
        gain.defaultValue = s.gains[nearestGainId(s.gains, 300)] / 10.0;
        gain.tier = Tier::Simple;
        gain.visibleWhen = "gainMode=='manual'";
        gain.help = { "How much the dongle amplifies the signal, in decibels (dB).",
                      "The tuner can only use certain gain steps (listed by the dongle itself), so the value you "
                      "enter is moved to the nearest step it supports. The range shown is what your dongle's tuner "
                      "offers.",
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
                            "The visible bandwidth is about equal to the sample rate. Higher rates show more "
                            "spectrum but use more USB and CPU capacity; rates above about 2.4 MHz may drop samples "
                            "on slow computers or USB ports.",
                            "Changing it rescales the spectrum and waterfall. It cannot be changed while receiving.",
                            "Leave at 2.4 MHz unless you need a wider view, or the computer struggles to keep up." };
        sampleRate.related = { "device" };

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
        biasT.help = { "Powers an antenna amplifier through the antenna cable. Sends power up the antenna cable "
                       "- only enable for powered antennas/LNAs.",
                       "A bias tee puts 4.5 V on the antenna connector so an active antenna or low noise amplifier "
                       "(LNA) can be powered through the same cable. Only dongles with the feature, such as the "
                       "RTL-SDR Blog V3 and V4, support it.",
                       "Sends power up the antenna cable. Connecting an antenna that does not expect power (a "
                       "passive antenna with a DC path to ground, or another receiver) can damage it or the dongle. "
                       "Takes effect immediately.",
                       "Only enable for powered antennas/LNAs that are designed to take power from the cable. "
                       "Leave off otherwise." };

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
        rtlAgc.related = { "gainMode", "tunerAgc" };

        SettingDescriptor tunerAgc;
        tunerAgc.key = "tunerAgc";
        tunerAgc.group = "Gain";
        tunerAgc.label = "Tuner AGC";
        tunerAgc.type = SettingType::Bool;
        tunerAgc.defaultValue = true;
        tunerAgc.tier = Tier::Advanced;
        tunerAgc.help = { "Lets the tuner choose its own gain. The same switch as Gain mode = Automatic.",
                          "On: automatic gain, the Gain setting is ignored. Off: manual gain, set by the Gain "
                          "setting. Turning one of Gain mode and Tuner AGC on or off changes the other.",
                          "See Gain mode. Takes effect immediately.",
                          "Use Gain mode instead; this is the same switch as it appears in SDR++." };
        tunerAgc.related = { "gainMode", "gain" };

        return { device, refresh, gainMode, gain, sampleRate, direct, ppm, biasT, offset, rtlAgc, tunerAgc };
    }

    const char* const DIRECT_VALUES[] = { "off", "I", "Q" };

    double nowSeconds() {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
}

class RTLSDRSourceModule : public ModuleManager::Instance {
public:
    RTLSDRSourceModule(std::string name) {
        this->name = name;

        sampleRate = sampleRates[DEFAULT_RATE_ID];
        srId = DEFAULT_RATE_ID;
        gainList = DEFAULT_GAINS;
        gainId = nearestGainId(gainList, 300);

        handler.ctx = this;
        handler.selectHandler = menuSelected;
        handler.deselectHandler = menuDeselected;
        handler.menuHandler = menuHandler;
        handler.startHandler = start;
        handler.stopHandler = stop;
        handler.tuneHandler = tune;
        handler.stream = &stream;

        // ZeeSDR: find the devices and the one chosen last time, then publish the schema and values
        std::string want;
        config.acquire();
        if (config.conf["device"].is_string()) { want = config.conf["device"].get<std::string>(); }
        config.release();
        Snapshot snap;
        {
            std::lock_guard<std::mutex> lck(mtx);
            devs = enumerateDevices();
            selectByKeyLocked(want);
            snap = snapshotLocked();
        }
        snapThread = std::thread(&RTLSDRSourceModule::snapWorker, this);
        zeesdr::settings().registerOwner(OWNER, makeDescriptors(snap), [this](const std::string& key, const json& value) {
            return onSettingChanged(key, value);
        });
        pushValues(snap);

        sigpath::sourceManager.registerSource(SOURCE_NAME, &handler);
    }

    ~RTLSDRSourceModule() {
        stop(this);
        sigpath::sourceManager.unregisterSource(SOURCE_NAME);
        {
            std::lock_guard<std::mutex> lck(snapMtx);
            snapStop = true;
        }
        snapCv.notify_all();
        if (snapThread.joinable()) { snapThread.join(); }
        zeesdr::settings().unregisterOwner(OWNER); // not under mtx: waits for in-flight handlers, which take it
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
    // ---- device list and per-device state (caller holds mtx) ----

    Snapshot snapshotLocked() const {
        Snapshot s;
        s.devs = devs;
        s.selectedKey = selectedKey;
        s.gains = gainList;
        s.srId = srId;
        s.directSampling = directSamplingMode;
        s.ppm = ppm;
        s.gainId = gainId;
        s.biasT = biasT;
        s.offsetTuning = offsetTuning;
        s.rtlAgc = rtlAgc;
        s.tunerAgc = tunerAgc;
        return s;
    }

    // Replaces the registered schema (gain range, device list) and then the values.
    void publish(const Snapshot& s) {
        zeesdr::settings().replaceDescriptors(OWNER, makeDescriptors(s));
        pushValues(s);
    }

    void pushValues(const Snapshot& s) {
        auto& reg = zeesdr::settings();
        reg.setFromModule(OWNER, "device", s.devs.empty() ? std::string() : s.selectedKey);
        reg.setFromModule(OWNER, "sampleRate", std::to_string((long long)sampleRates[s.srId]));
        reg.setFromModule(OWNER, "directSampling", DIRECT_VALUES[s.directSampling]);
        reg.setFromModule(OWNER, "ppm", s.ppm);
        reg.setFromModule(OWNER, "gainMode", s.tunerAgc ? "auto" : "manual");
        reg.setFromModule(OWNER, "gain", s.gains[s.gainId] / 10.0);
        reg.setFromModule(OWNER, "biasT", s.biasT);
        reg.setFromModule(OWNER, "offsetTuning", s.offsetTuning);
        reg.setFromModule(OWNER, "rtlAgc", s.rtlAgc);
        reg.setFromModule(OWNER, "tunerAgc", s.tunerAgc);
    }

    // Selects the device with this key (or the first one if it is not connected, or none) and loads its settings.
    void selectByKeyLocked(const std::string& key) {
        int idx = -1;
        for (int i = 0; i < (int)devs.size(); i++) {
            if (devs[i].key == key) { idx = i; break; }
        }
        if (idx < 0 && !devs.empty()) { idx = 0; }
        if (idx < 0) {
            // Nothing connected: keep the current values and the default gain table
            selectedKey = "";
            devId = 0;
            return;
        }
        selectById(idx);
    }

    // Upstream's selectById: opens the device briefly to read its gain table, then loads its saved settings.
    // ZeeSDR: keyed by serial instead of name, and the config values are validated (untrusted).
    void selectById(int id) {
        devId = id;
        selectedKey = devs[id].key;

        rtlsdr_dev_t* dev = NULL;
        int oret = rtlsdr_open(&dev, id);
        if (oret < 0) {
            // Busy or no driver: the real error is reported by start(). Use the default table until then.
            flog::error("Could not open RTL-SDR: {0}", oret);
            gainList = DEFAULT_GAINS;
        }
        else {
            gainList = queryGains(dev);
            rtlsdr_close(dev);
        }

        config.acquire();
        if (!config.conf["devices"].is_object()) { config.conf["devices"] = json::object(); }
        json& d = config.conf["devices"][selectedKey];
        if (!d.is_object()) { d = json::object(); }

        auto num = [&](const char* k, double& out) {
            if (d.contains(k) && d[k].is_number() && std::isfinite(d[k].get<double>())) { out = d[k].get<double>(); return true; }
            return false;
        };
        auto flag = [&](const char* k, bool& out) {
            if (d.contains(k) && d[k].is_boolean()) { out = d[k].get<bool>(); return true; }
            return false;
        };

        double v;
        srId = DEFAULT_RATE_ID;
        if (num("sampleRate", v)) {
            for (int i = 0; i < NUM_RATES; i++) {
                if (sampleRates[i] == v) { srId = i; break; }
            }
        }
        sampleRate = sampleRates[srId];
        directSamplingMode = 0;
        if (num("directSampling", v)) { directSamplingMode = std::clamp((int)v, 0, 2); }
        ppm = 0;
        if (num("ppm", v)) { ppm = (int)std::clamp(v, -1000000.0, 1000000.0); }
        biasT = false;
        flag("biasT", biasT);
        offsetTuning = false;
        flag("offsetTuning", offsetTuning);
        rtlAgc = false;
        flag("rtlAgc", rtlAgc);
        tunerAgc = true; // ZeeSDR: automatic gain for a device not seen before (upstream: manual at 0 dB, which hears nothing)
        flag("tunerAgc", tunerAgc);
        gainId = nearestGainId(gainList, 300);
        if (num("gain", v)) { gainId = std::clamp((int)v, 0, (int)gainList.size() - 1); }

        d["sampleRate"] = sampleRate;
        d["directSampling"] = directSamplingMode;
        d["ppm"] = ppm;
        d["biasT"] = biasT;
        d["offsetTuning"] = offsetTuning;
        d["rtlAgc"] = rtlAgc;
        d["tunerAgc"] = tunerAgc;
        d["gain"] = gainId;
        config.release(true);
    }

    void saveDeviceConfig(const char* key, const json& value) {
        if (selectedKey.empty()) { return; }
        config.acquire();
        if (!config.conf["devices"].is_object()) { config.conf["devices"] = json::object(); }
        config.conf["devices"][selectedKey][key] = value;
        config.release(true);
    }

    // Tuner gain mode and gain as the menu applied them while running
    void applyTunerGainLocked() {
        if (tunerAgc) {
            rtlsdr_set_tuner_gain_mode(openDev, 0);
        }
        else {
            rtlsdr_set_tuner_gain_mode(openDev, 1);
            rtlsdr_set_tuner_gain(openDev, gainList[gainId]);
        }
    }

    // ---- settings handler (replaces menuHandler); runs inside SettingsRegistry::set() ----

    bool onSettingChanged(const std::string& key, const json& value) {
        if (key == "refresh") { return doRefresh(); }

        if (key == "device") {
            const std::string newKey = value.get<std::string>();
            Snapshot snap;
            bool sel;
            double sr;
            {
                std::lock_guard<std::mutex> lck(mtx);
                if (running) { return false; } // the device is open
                int idx = -1;
                for (int i = 0; i < (int)devs.size(); i++) {
                    if (devs[i].key == newKey) { idx = i; break; }
                }
                if (idx < 0) { return false; }
                selectById(idx);
                snap = snapshotLocked();
                sel = selected;
                sr = sampleRate;
            }
            config.acquire();
            config.conf["device"] = newKey;
            config.release(true);
            publish(snap); // the gain range and the values belong to this device now
            if (sel) { core::setInputSampleRate(sr); }
            return true;
        }

        if (key == "sampleRate") {
            const std::string text = value.get<std::string>();
            int id = -1;
            for (int i = 0; i < NUM_RATES; i++) {
                if (std::to_string((long long)sampleRates[i]) == text) { id = i; break; }
            }
            if (id < 0) { return false; }
            bool sel;
            {
                std::lock_guard<std::mutex> lck(mtx);
                if (running) { return false; }
                srId = id;
                sampleRate = sampleRates[id];
                saveDeviceConfig("sampleRate", sampleRate);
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
            directSamplingMode = mode;
            if (running) {
                rtlsdr_set_direct_sampling(openDev, directSamplingMode);

                // Update gains (fix for librtlsdr bug)
                if (directSamplingMode == 0) {
                    rtlsdr_set_agc_mode(openDev, rtlAgc);
                    applyTunerGainLocked();
                }
            }
            saveDeviceConfig("directSampling", directSamplingMode);
            return true;
        }

        if (key == "ppm") {
            std::lock_guard<std::mutex> lck(mtx);
            ppm = std::clamp<int>(value.get<int>(), -1000000, 1000000);
            if (running) { rtlsdr_set_freq_correction(openDev, ppm); }
            saveDeviceConfig("ppm", ppm);
            return true;
        }

        if (key == "gain") { return onGain(value.get<double>()); }

        if (key == "gainMode" || key == "tunerAgc") {
            const bool agc = (key == "gainMode") ? (value.get<std::string>() == "auto") : value.get<bool>();
            {
                std::lock_guard<std::mutex> lck(mtx);
                tunerAgc = agc;
                if (running) { applyTunerGainLocked(); }
                saveDeviceConfig("tunerAgc", tunerAgc);
            }
            // gainMode and tunerAgc are two views of one switch: keep the other one in step
            if (key == "gainMode") { zeesdr::settings().setFromModule(OWNER, "tunerAgc", agc); }
            else { zeesdr::settings().setFromModule(OWNER, "gainMode", agc ? "auto" : "manual"); }
            return true;
        }

        if (key == "biasT") {
            std::lock_guard<std::mutex> lck(mtx);
            biasT = value.get<bool>();
            if (running) { rtlsdr_set_bias_tee(openDev, biasT); }
            saveDeviceConfig("biasT", biasT);
            return true;
        }

        if (key == "offsetTuning") {
            std::lock_guard<std::mutex> lck(mtx);
            offsetTuning = value.get<bool>();
            if (running) { rtlsdr_set_offset_tuning(openDev, offsetTuning); }
            saveDeviceConfig("offsetTuning", offsetTuning);
            return true;
        }

        if (key == "rtlAgc") {
            std::lock_guard<std::mutex> lck(mtx);
            rtlAgc = value.get<bool>();
            if (running) { rtlsdr_set_agc_mode(openDev, rtlAgc); }
            saveDeviceConfig("rtlAgc", rtlAgc);
            return true;
        }

        return false;
    }

    // The tuner only has a few gain steps: apply the nearest one. The registry stores what the caller asked for once
    // this handler returns, so the snap worker corrects the stored value to the real step afterwards (from another
    // thread: set() calls on this owner are serialised, so it runs after the store).
    bool onGain(double db) {
        bool needSnap = false;
        uint64_t seq;
        double snappedDb;
        {
            std::lock_guard<std::mutex> lck(mtx);
            if (tlSnapWorker && snapTicket.load() != gainSeq) { return false; } // the user set another gain meanwhile
            if (!tlSnapWorker) { gainSeq++; }
            gainId = nearestGainId(gainList, (int)std::lround(db * 10.0));
            snappedDb = gainList[gainId] / 10.0;
            if (running && !tunerAgc) { rtlsdr_set_tuner_gain(openDev, gainList[gainId]); }
            saveDeviceConfig("gain", gainId);
            needSnap = !tlSnapWorker && std::fabs(snappedDb - db) > 1e-6;
            seq = gainSeq;
        }
        if (needSnap) {
            {
                std::lock_guard<std::mutex> lck(snapMtx);
                snapPending = true;
                snapPendingSeq = seq;
                snapPendingDb = snappedDb;
            }
            snapCv.notify_one();
        }
        return true;
    }

    void snapWorker() {
        tlSnapWorker = true;
        std::unique_lock<std::mutex> lk(snapMtx);
        while (true) {
            snapCv.wait(lk, [this] { return snapStop || snapPending; });
            if (snapStop) { return; }
            snapPending = false;
            const uint64_t seq = snapPendingSeq;
            const double db = snapPendingDb;
            lk.unlock();
            snapTicket = seq;
            zeesdr::settings().set(OWNER, "gain", db);
            lk.lock();
        }
    }

    bool doRefresh() {
        Snapshot snap;
        bool sel;
        double sr;
        {
            std::lock_guard<std::mutex> lck(mtx);
            if (running) { return false; }
            devs = enumerateDevices();
            selectByKeyLocked(selectedKey);
            snap = snapshotLocked();
            sel = selected;
            sr = sampleRate;
        }
        publish(snap);
        if (sel) { core::setInputSampleRate(sr); }
        return true;
    }

    // ---- source handlers ----

    static void menuSelected(void* ctx) {
        RTLSDRSourceModule* _this = (RTLSDRSourceModule*)ctx;
        double sr;
        {
            std::lock_guard<std::mutex> lck(_this->mtx);
            _this->selected = true;
            sr = _this->sampleRate;
        }
        core::setInputSampleRate(sr);
        flog::info("RTLSDRSourceModule '{0}': Menu Select!", _this->name);
    }

    static void menuDeselected(void* ctx) {
        RTLSDRSourceModule* _this = (RTLSDRSourceModule*)ctx;
        {
            std::lock_guard<std::mutex> lck(_this->mtx);
            _this->selected = false;
        }
        flog::info("RTLSDRSourceModule '{0}': Menu Deselect!", _this->name);
    }

    static void start(void* ctx) {
        RTLSDRSourceModule* _this = (RTLSDRSourceModule*)ctx;
        std::string error;
        Snapshot snap;
        bool republish = false, applyRate = false;
        double sr = 0;
        {
            std::lock_guard<std::mutex> lck(_this->mtx);
            if (_this->running) { return; }
            error = _this->startLocked(republish);
            if (republish) {
                snap = _this->snapshotLocked();
                applyRate = _this->selected;
                sr = _this->sampleRate;
            }
        }
        if (republish) {
            _this->publish(snap);
            if (applyRate) { core::setInputSampleRate(sr); }
        }
        if (!error.empty()) {
            // ZeeSDR: upstream logged and returned; report it so zse_start fails with a message the user can act on
            flog::error("RTLSDRSourceModule '{0}': {1}", _this->name, error);
            zeesdr::reportSourceStartFailed(SOURCE_NAME, error);
            return;
        }
        flog::info("RTLSDRSourceModule '{0}': Start!", _this->name);
    }

    // Opens and configures the device and starts the worker. Returns "" or the message for the user. Caller holds mtx.
    // `republish` is set when the device list, selection or gain table changed (the caller updates the registry).
    std::string startLocked(bool& republish) {
        // ZeeSDR: the dongle may have been plugged in, or moved to another USB index, since the last scan
        std::vector<DevInfo> found = enumerateDevices();
        auto sameList = [&] {
            if (found.size() != devs.size()) { return false; }
            for (size_t i = 0; i < found.size(); i++) {
                if (found[i].key != devs[i].key || found[i].label != devs[i].label) { return false; }
            }
            return true;
        };
        if (!sameList()) {
            devs = found;
            republish = true;
        }
        if (devs.empty()) {
            return "No RTL-SDR found. Plug it in, and if this is the first time, install the WinUSB driver (Zadig).";
        }
        if (selectedKey.empty()) {
            selectByKeyLocked("");
            republish = true;
        }
        else {
            int idx = -1;
            for (int i = 0; i < (int)devs.size(); i++) {
                if (devs[i].key == selectedKey) { idx = i; break; }
            }
            if (idx < 0) {
                return "The selected RTL-SDR (" + selectedKey + ") is not connected. Plug it back in, or choose another one in Device.";
            }
            devId = idx;
        }

        int oret = rtlsdr_open(&openDev, devId);
        if (oret < 0) {
            openDev = NULL;
            return "Could not open the RTL-SDR (error " + std::to_string(oret) + "). Close other programs that may be using it "
                   "(SDR#, SDR++, rtl_tcp), unplug and replug it, and if this is the first time, install the WinUSB driver (Zadig).";
        }

        // The device's own gain table is the truth
        std::vector<int> gains = queryGains(openDev);
        if (gains != gainList) {
            gainList = gains;
            gainId = std::clamp(gainId, 0, (int)gainList.size() - 1);
            republish = true;
        }

        flog::info("RTL-SDR Sample Rate: {0}", sampleRate);

        if (rtlsdr_set_sample_rate(openDev, sampleRate) < 0) {
            rtlsdr_close(openDev);
            openDev = NULL;
            return "The RTL-SDR did not accept the sample rate " + std::to_string((long long)sampleRate) + " S/s. Choose a lower one in Sample rate.";
        }
        rtlsdr_set_center_freq(openDev, (uint32_t)std::clamp(freq, 0.0, 4294967295.0));
        rtlsdr_set_freq_correction(openDev, ppm);
        rtlsdr_set_tuner_bandwidth(openDev, 0);
        rtlsdr_set_direct_sampling(openDev, directSamplingMode);
        rtlsdr_set_bias_tee(openDev, biasT);
        rtlsdr_set_agc_mode(openDev, rtlAgc);
        rtlsdr_set_tuner_gain(openDev, gainList[gainId]);
        if (tunerAgc) {
            rtlsdr_set_tuner_gain_mode(openDev, 0);
        }
        else {
            rtlsdr_set_tuner_gain_mode(openDev, 1);
            rtlsdr_set_tuner_gain(openDev, gainList[gainId]);
        }
        rtlsdr_set_offset_tuning(openDev, offsetTuning);

        asyncCount = (int)roundf(sampleRate / (200 * 512)) * 512;
        overload.reset(sampleRate);
        stopping = false;

        workerThread = std::thread(&RTLSDRSourceModule::worker, this);

        running = true;
        return "";
    }

    static void stop(void* ctx) {
        RTLSDRSourceModule* _this = (RTLSDRSourceModule*)ctx;
        std::lock_guard<std::mutex> lck(_this->mtx);
        if (!_this->running) { return; }
        _this->running = false;
        _this->stopping = true; // ZeeSDR: the worker ending from here on is expected
        _this->stream.stopWriter();
        rtlsdr_cancel_async(_this->openDev);
        if (_this->workerThread.joinable()) { _this->workerThread.join(); }
        _this->stream.clearWriteStop();
        rtlsdr_close(_this->openDev);
        _this->openDev = NULL;
        flog::info("RTLSDRSourceModule '{0}': Stop!", _this->name);
    }

    static void tune(double freq, void* ctx) {
        RTLSDRSourceModule* _this = (RTLSDRSourceModule*)ctx;
        std::lock_guard<std::mutex> lck(_this->mtx);
        // ZeeSDR: librtlsdr takes a 32-bit frequency; a larger or negative value would convert undefined
        const uint32_t newFreq = (uint32_t)std::clamp(std::isfinite(freq) ? freq : 0.0, 0.0, 4294967295.0);
        if (_this->running) {
            int i;
            for (i = 0; i < 10; i++) {
                rtlsdr_set_center_freq(_this->openDev, newFreq);
                if (rtlsdr_get_center_freq(_this->openDev) == newFreq) { break; }
            }
            if (i > 1) {
                flog::warn("RTL-SDR took {0} attempts to tune...", i);
            }
        }
        _this->freq = freq;
        flog::info("RTLSDRSourceModule '{0}': Tune: {1}!", _this->name, freq);
    }

    // ZeeSDR: no menu any more (SourceManager::showSelectedMenu is never called headless)
    static void menuHandler(void* ctx) {}

    void worker() {
        rtlsdr_reset_buffer(openDev);
        int ret = rtlsdr_read_async(openDev, asyncHandler, this, 0, asyncCount);

        // ZeeSDR: read_async only returns on its own when the device went away or the USB transfer failed
        if (!stopping.load()) {
            flog::error("RTLSDRSourceModule '{0}': the RTL-SDR stopped sending samples (code {1})", name, ret);
            zeesdr::events().emit(ZSE_EVT_DEVICE_LOST, SOURCE_NAME,
                                  json{ { "message", "The RTL-SDR stopped sending samples. It was probably unplugged, or the USB connection failed. "
                                                     "Check the cable, then stop and start again." },
                                        { "code", ret } });
        }
    }

    static void asyncHandler(unsigned char* buf, uint32_t len, void* ctx) {
        RTLSDRSourceModule* _this = (RTLSDRSourceModule*)ctx;
        int sampCount = std::min<uint32_t>(len / 2, STREAM_BUFFER_SIZE); // ZeeSDR: bound by the stream buffer
        for (int i = 0; i < sampCount; i++) {
            _this->stream.writeBuf[i].re = ((float)buf[i * 2] - 127.4) / 128.0f;
            _this->stream.writeBuf[i].im = ((float)buf[(i * 2) + 1] - 127.4) / 128.0f;
        }
        // ZeeSDR: count samples at full scale; emit at most once a second while overloaded, and once when it stops
        if (auto r = _this->overload.process(buf, (size_t)sampCount * 2, nowSeconds())) {
            zeesdr::events().emit(ZSE_EVT_OVERLOAD, SOURCE_NAME, json{ { "overloaded", r->overloaded }, { "fraction", r->fraction } });
        }
        if (!_this->stream.swap(sampCount)) { return; }
    }

    std::string name;
    rtlsdr_dev_t* openDev = NULL;
    bool enabled = true;
    dsp::stream<dsp::complex_t> stream;
    double sampleRate;
    SourceManager::SourceHandler handler;
    bool running = false;
    double freq = 100000000; // ZeeSDR: was uninitialised
    int devId = 0;
    int srId = 0;
    std::thread workerThread;

    int ppm = 0;

    bool biasT = false;

    int gainId = 0;
    std::vector<int> gainList;

    bool rtlAgc = false;
    bool tunerAgc = true;
    bool offsetTuning = false;

    int directSamplingMode = 0;

    // Handler stuff
    int asyncCount = 0;

    // ZeeSDR additions
    // mtx guards everything above (except what the sample worker owns), devs, selectedKey, selected and the
    // device calls made while running, between the settings handler, the source callbacks and the destructor, which
    // may run on different threads. Never held while calling core::setInputSampleRate, sourceManager.tune, the
    // registry (publish) or the event bus, and never by the sample worker.
    std::mutex mtx;
    std::vector<DevInfo> devs;
    std::string selectedKey;
    bool selected = false;
    std::atomic<bool> stopping{ false };
    zeesdr::OverloadMeter overload; // owned by the sample worker while running

    // Gain snapping (see onGain)
    uint64_t gainSeq = 0; // under mtx
    std::atomic<uint64_t> snapTicket{ 0 };
    std::thread snapThread;
    std::mutex snapMtx;
    std::condition_variable snapCv;
    bool snapStop = false, snapPending = false;
    uint64_t snapPendingSeq = 0;
    double snapPendingDb = 0;
};

MOD_EXPORT void _INIT_() {
    json def = json({});
    def["devices"] = json({});
    def["device"] = "";
    config.setPath(core::args["root"].s() + "/rtl_sdr_config.json");
    config.load(def);
    // ZeeSDR: repair missing keys and wrong types (older or hand-edited configs; upstream stored "device": 0)
    config.acquire();
    if (!config.conf.is_object()) { config.conf = def; }
    if (!config.conf["device"].is_string()) { config.conf["device"] = ""; }
    if (!config.conf["devices"].is_object()) { config.conf["devices"] = json::object(); }
    config.release(true);
    config.enableAutoSave();
}

MOD_EXPORT ModuleManager::Instance* _CREATE_INSTANCE_(std::string name) {
    return new RTLSDRSourceModule(name);
}

MOD_EXPORT void _DELETE_INSTANCE_(ModuleManager::Instance* instance) {
    delete (RTLSDRSourceModule*)instance;
}

MOD_EXPORT void _END_() {
    config.disableAutoSave();
    config.save();
}
