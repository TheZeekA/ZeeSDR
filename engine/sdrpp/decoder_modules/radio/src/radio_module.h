#pragma once
// ZeeSDR: <imgui.h>, <gui/gui.h> and <gui/style.h> removed; the ImGui menu is replaced by settings descriptors
// (owner = instance name, e.g. "Radio"), see makeDescriptors() and onSettingChanged().
#include <module.h>
#include <signal_path/signal_path.h>
#include <config.h>
#include <dsp/chain.h>
#include <dsp/noise_reduction/noise_blanker.h>
#include <dsp/noise_reduction/fm_if.h>
#include <dsp/noise_reduction/power_squelch.h>
#include <dsp/noise_reduction/ctcss_squelch.h>
#include <dsp/multirate/rational_resampler.h>
#include <dsp/filter/deephasis.h>
#include <core.h>
#include <stdint.h>
#include <utils/optionlist.h>
#include "radio_interface.h"
#include "demod.h"
#include "squelch_probe.h"  // ZeeSDR
#include "noise_reduction_block.h"  // ZeeSDR: Reduce hiss & static
#include <algorithm>
#include <atomic>  // ZeeSDR
#include <chrono>  // ZeeSDR
#include <cmath>
#include <memory>
#include <mutex>
#include <zeesdr/settings/registry.h>
#include <zeesdr/telemetry/telemetry.h>  // ZeeSDR
#ifdef ZEESDR_TESTING
#include <zeesdr/methods/method_registry.h>  // ZeeSDR: the Debug-build "_test" hook
#endif
#include <zeesdr/view/vfo_registry.h>

ConfigManager config;

#define CONCAT(a, b) ((std::string(a) + b).c_str())

std::map<DeemphasisMode, double> deempTaus = {
    { DEEMP_MODE_22US, 22e-6 },
    { DEEMP_MODE_50US, 50e-6 },
    { DEEMP_MODE_75US, 75e-6 }
};

std::map<IFNRPreset, double> ifnrTaps = {
    { IFNR_PRESET_NOAA_APT, 9},
    { IFNR_PRESET_VOICE, 15 },
    { IFNR_PRESET_NARROW_BAND, 31 },
    { IFNR_PRESET_BROADCAST, 32 }
};

class RadioModule : public ModuleManager::Instance {
public:
    RadioModule(std::string name) {
        this->name = name;

        // Initialize option lists
        deempModes.define("None", DEEMP_MODE_NONE);
        deempModes.define("22us", DEEMP_MODE_22US);
        deempModes.define("50us", DEEMP_MODE_50US);
        deempModes.define("75us", DEEMP_MODE_75US);

        ifnrPresets.define("NOAA APT", IFNR_PRESET_NOAA_APT);
        ifnrPresets.define("Voice", IFNR_PRESET_VOICE);
        ifnrPresets.define("Narrow Band", IFNR_PRESET_NARROW_BAND);

        squelchModes.define("off", "Off", SQUELCH_MODE_OFF);
        squelchModes.define("power", "Power", SQUELCH_MODE_POWER);
        //squelchModes.define("snr", "SNR", SQUELCH_MODE_SNR);
        squelchModes.define("ctcss_mute", "CTCSS (Mute)", SQUELCH_MODE_CTCSS_MUTE);
        squelchModes.define("ctcss_decode", "CTCSS (Decode Only)", SQUELCH_MODE_CTCSS_DECODE);
        //squelchModes.define("dcs_mute", "DCS (Mute)", SQUELCH_MODE_DCS_MUTE);
        //squelchModes.define("dcs_decode", "DCS (Decode Only)", SQUELCH_MODE_DCS_DECODE);

        for (int i = 0; i < dsp::noise_reduction::_CTCSS_TONE_COUNT; i++) {
            float tone = dsp::noise_reduction::CTCSS_TONES[i];
            char buf[64];
            sprintf(buf, "%.1fHz", tone);
            ctcssTones.define((int)round(tone) * 10, buf, (dsp::noise_reduction::CTCSSTone)i);
        }
        ctcssTones.define(-1, "Any", dsp::noise_reduction::CTCSS_TONE_ANY);

        // Initialize the config if it doesn't exist
        bool created = false;
        config.acquire();
        if (!config.conf.contains(name)) {
            config.conf[name]["selectedDemodId"] = 1;
            created = true;
        }
        // ZeeSDR: configs may be old or hand-edited; a wrong-typed value would throw below and take the engine down
        created |= repairInstanceConfig(config.conf[name]);
        selectedDemodID = config.conf[name]["selectedDemodId"];
        config.release(created);

        // Initialize the VFO
        // ZeeSDR: ImGui::WaterfallVFO::REF_CENTER -> zeesdr::VfoRef::Center; the waterfall's onUserChangedBandwidth
        // event is replaced by a zeesdr::vfos() subscription (subscribeCallbacks)
        vfo = sigpath::vfoManager.createVFO(name, zeesdr::VfoRef::Center, 0, 200000, 200000, 50000, 200000, false);

        // Initialize IF DSP chain
        ifChainOutputChanged.ctx = this;
        ifChainOutputChanged.handler = ifChainOutputChangeHandler;
        ifChain.init(vfo->output);

        nb.init(NULL, 500.0 / 24000.0, 10.0);
        fmnr.init(NULL, 32);
        powerSquelch.init(NULL, MIN_SQUELCH);
        // ZeeSDR: pass-through probe right after the power squelch (always enabled): drives the telemetry tick
        squelchProbe.init(NULL);
        squelchProbe.onBlock = [this](bool open) { telemetryTick(open); };

        ifChain.addBlock(&nb, false);
        ifChain.addBlock(&powerSquelch, false);
        ifChain.addBlock(&squelchProbe, true);  // ZeeSDR
        ifChain.addBlock(&fmnr, false);

        // Initialize audio DSP chain
        afChain.init(&dummyAudioStream);

        ctcss.init(NULL, 50000.0);
        resamp.init(NULL, 250000.0, 48000.0);
        hpTaps = dsp::taps::highPass(300.0, 100.0, 48000.0);
        hpf.init(NULL, hpTaps);
        deemp.init(NULL, 50e-6, 48000.0);

        afChain.addBlock(&ctcss, false);
        afChain.addBlock(&resamp, true);
        afChain.addBlock(&hpf, false);
        afChain.addBlock(&deemp, false);
        nrBlock.init(NULL);  // ZeeSDR: Reduce hiss & static, last in the audio chain, off until asked for
        afChain.addBlock(&nrBlock, false);

        // Initialize the sink
        srChangeHandler.ctx = this;
        srChangeHandler.handler = sampleRateChangeHandler;
        stream.init(afChain.out, &srChangeHandler, audioSampleRate);
        sigpath::sinkManager.registerStream(name, &stream);

        // Select the demodulator
        selectDemodByID((DemodID)selectedDemodID);

        // Start IF chain
        ifChain.start();

        // Start AF chain
        afChain.start();

        // Start stream, the rest was started when selecting the demodulator
        stream.start();

        // Register the menu
        // ZeeSDR: gui::menu.registerEntry -> settings owner (same name as the instance)
        // Refused (logged by the registry) if another owner already has this name; the radio then runs without settings
        ownerRegistered = zeesdr::settings().registerOwner(name, makeDescriptors(),
            [this](const std::string& key, nlohmann::json& value) { return onSettingChanged(key, value); });
        publishValues();
        subscribeCallbacks();
        registerTestHook();  // ZeeSDR: Debug builds, only with ZEESDR_RADIO_TEST_HOOKS=1

        // Register the module interface
        core::modComManager.registerInterface("radio", name, moduleInterfaceHandler, this);
    }

    ~RadioModule() {
        core::modComManager.unregisterInterface(name);
        // ZeeSDR: settings owner and callbacks go first, before the state they use (replaces gui::menu.removeEntry)
        if (ownerRegistered) { zeesdr::settings().unregisterOwner(name); } // never another owner's registration
#ifdef ZEESDR_TESTING
        if (testHookRegistered) { zeesdr::methods().unregisterOwner(name); }
#endif
        unsubscribeCallbacks();
        stream.stop();
        if (enabled) {
            disable();
        }
        sigpath::sinkManager.unregisterStream(name);
        // ZeeSDR: the IF chain (and with it the telemetry tick's thread) is stopped by now: no readout of this radio
        // can be published after this clear (a disabled radio was already cleared by disable())
        zeesdr::telemetry().clearOwner(name);
    }

    void postInit() {}

    void enable() {
        std::lock_guard<std::recursive_mutex> lck(radioMtx);  // ZeeSDR
        InternalUpdate iu(this);
        enabled = true;
        if (!vfo) {
            vfo = sigpath::vfoManager.createVFO(name, zeesdr::VfoRef::Center, 0, 200000, 200000, 50000, 200000, false);
        }
        ifChain.setInput(vfo->output, [=](dsp::stream<dsp::complex_t>* out){ ifChainOutputChangeHandler(out, this); });
        // ZeeSDR: demodulator selected before the IF chain starts (the constructor's order), so the telemetry tick never
        // reports the previous, stopped demodulator's RDS values on re-enable
        selectDemodByID((DemodID)selectedDemodID);
        ifChain.start();
        afChain.start();
        publishValues();  // ZeeSDR
    }

    void disable() {
        std::lock_guard<std::recursive_mutex> lck(radioMtx);  // ZeeSDR
        InternalUpdate iu(this);
        enabled = false;
        ifChain.stop();
        if (selectedDemod) { selectedDemod->stop(); }
        afChain.stop();
        if (vfo) { sigpath::vfoManager.deleteVFO(vfo); }
        vfo = NULL;
        // ZeeSDR: after ifChain.stop() has joined the probe's thread (the telemetry tick), so no stale readout can be
        // republished after the clear. Also nulls the engine's meter keys (same owner name as the VFO).
        zeesdr::telemetry().clearOwner(name);
    }

    bool isEnabled() {
        return enabled;
    }

    std::string name;
    bool ownerRegistered = false; // ZeeSDR: registerOwner(name) succeeded

    enum DemodID {
        RADIO_DEMOD_NFM,
        RADIO_DEMOD_WFM,
        RADIO_DEMOD_AM,
        RADIO_DEMOD_DSB,
        RADIO_DEMOD_USB,
        RADIO_DEMOD_CW,
        RADIO_DEMOD_LSB,
        RADIO_DEMOD_RAW,
        _RADIO_DEMOD_COUNT,
    };

private:
    // ======================= ZeeSDR: settings (replaces menuHandler) =======================
    //
    // One stable schema for every mode: the radio's own controls plus the union of all demodulators' settings
    // (Demodulator::describe()), each gated by visibleWhen on `mode` the way the menu hid them. Changing the mode
    // never changes the schema, only the values (each mode keeps its own settings in the config, as upstream).
    // A setting the current mode does not have (hidden by its visibleWhen mode condition) is rejected.
    //
    // Threading: the settings handler, the VFO and stream callbacks and the module interface take radioMtx
    // (recursive: they call back into each other on one thread). Through the C ABI they are all serialised by its
    // API mutex anyway. Lock order: SinkManager::Stream::setSampleRate holds the stream's ctrlMtx while calling
    // sampleRateChangeHandler (-> radioMtx), and radio code under radioMtx calls stream.setInput (-> ctrlMtx), as
    // upstream; the two must not run concurrently on different threads (the API mutex guarantees it).

    // Modes in the order of the `mode` options, and the order demodulator settings are listed in visibleWhen
    static constexpr DemodID kModeOrder[] = { RADIO_DEMOD_WFM, RADIO_DEMOD_NFM, RADIO_DEMOD_AM, RADIO_DEMOD_DSB,
                                              RADIO_DEMOD_USB, RADIO_DEMOD_CW, RADIO_DEMOD_LSB, RADIO_DEMOD_RAW };
    static constexpr DemodID kDescribeOrder[] = { RADIO_DEMOD_WFM, RADIO_DEMOD_NFM, RADIO_DEMOD_AM, RADIO_DEMOD_USB,
                                                  RADIO_DEMOD_LSB, RADIO_DEMOD_DSB, RADIO_DEMOD_CW, RADIO_DEMOD_RAW };

    static const char* modeKey(int id) {
        switch (id) {
            case RADIO_DEMOD_NFM: return "NFM";
            case RADIO_DEMOD_WFM: return "WFM";
            case RADIO_DEMOD_AM:  return "AM";
            case RADIO_DEMOD_DSB: return "DSB";
            case RADIO_DEMOD_USB: return "USB";
            case RADIO_DEMOD_CW:  return "CW";
            case RADIO_DEMOD_LSB: return "LSB";
            case RADIO_DEMOD_RAW: return "RAW";
            default:              return "WFM";
        }
    }

    static int modeId(const std::string& key) {
        for (int i = 0; i < _RADIO_DEMOD_COUNT; i++) {
            if (key == modeKey(i)) { return i; }
        }
        return -1;
    }

    static const char* deempKey(DeemphasisMode m) {
        switch (m) {
            case DEEMP_MODE_22US: return "22us";
            case DEEMP_MODE_50US: return "50us";
            case DEEMP_MODE_75US: return "75us";
            default:              return "none";
        }
    }

    static const char* ifnrKey(IFNRPreset p) {
        switch (p) {
            case IFNR_PRESET_NOAA_APT:    return "noaa_apt";
            case IFNR_PRESET_NARROW_BAND: return "narrow_band";
            default:                      return "voice";
        }
    }

    // CTCSS tone option value: the tone in Hz with one decimal ("67.0"), or "any"
    std::string ctcssKey(int id) {
        if (ctcssTones.value(id) == dsp::noise_reduction::CTCSS_TONE_ANY) { return "any"; }
        std::string n = ctcssTones.name(id);
        return n.substr(0, n.size() - 2);  // strip "Hz"
    }

    int ctcssIdFromKey(const std::string& key) {
        for (int i = 0; i < ctcssTones.size(); i++) {
            if (ctcssKey(i) == key) { return i; }
        }
        return -1;
    }

    // Marks radio-initiated VFO changes so onVfoChanged ignores the echo through zeesdr::vfos()
    struct InternalUpdate {
        RadioModule* m;
        explicit InternalUpdate(RadioModule* m) : m(m) { m->internalUpdates++; }
        ~InternalUpdate() { m->internalUpdates--; }
    };

    static std::string modesExpr(const std::vector<DemodID>& ids) {
        std::string e;
        for (DemodID id : ids) {
            if (!e.empty()) { e += " || "; }
            e += std::string("mode=='") + modeKey(id) + "'";
        }
        return e;
    }

    // "(modes) && rest" with the parentheses only when needed
    static std::string andExpr(const std::vector<DemodID>& ids, const std::string& rest) {
        std::string m = modesExpr(ids);
        if (ids.size() > 1) { m = "(" + m + ")"; }
        return rest.empty() ? m : m + " && " + rest;
    }

    static demod::Demodulator* createDemod(DemodID id) {
        switch (id) {
            case DemodID::RADIO_DEMOD_NFM:  return new demod::NFM();
            case DemodID::RADIO_DEMOD_WFM:  return new demod::WFM();
            case DemodID::RADIO_DEMOD_AM:   return new demod::AM();
            case DemodID::RADIO_DEMOD_DSB:  return new demod::DSB();
            case DemodID::RADIO_DEMOD_USB:  return new demod::USB();
            case DemodID::RADIO_DEMOD_CW:   return new demod::CW();
            case DemodID::RADIO_DEMOD_LSB:  return new demod::LSB();
            case DemodID::RADIO_DEMOD_RAW:  return new demod::RAW();
            default:                        return NULL;
        }
    }

    // Fixes wrong-typed or out-of-range values in this instance's config (returns true if it changed anything).
    static bool repairInstanceConfig(json& c) {
        bool changed = false;
        if (!c.is_object()) { c = json::object(); changed = true; }
        if (!c.contains("selectedDemodId") || !c["selectedDemodId"].is_number_integer() ||
            c["selectedDemodId"].get<int64_t>() < 0 || c["selectedDemodId"].get<int64_t>() >= _RADIO_DEMOD_COUNT) {
            c["selectedDemodId"] = 1;
            changed = true;
        }
        enum Kind { NUM, INT, BOOL, STR };
        struct Field { const char* key; Kind kind; double min, max; };  // min == max: no range
        static const Field fields[] = {
            { "bandwidth", NUM, 0, 0 }, { "snapInterval", NUM, 1, 1e9 }, { "squelchLevel", NUM, 0, 0 },
            { "noiseBlankerLevel", NUM, 0, 0 }, { "agcAttack", NUM, 1, 200 }, { "agcDecay", NUM, 1, 20 },
            { "tone", INT, 250, 1250 }, { "ctcssTone", INT, 0, 0 },
            { "hissReduction", INT, 0, 100 }, { "staticBlanker", INT, 0, 100 }, { "trebleCutHz", INT, 1000, 16000 },
            { "trebleCutEnabled", BOOL }, { "autoNotch", BOOL }, { "noiseReduction", STR },
            { "squelchEnabled", BOOL }, { "highPass", BOOL }, { "FMIFNREnabled", BOOL }, { "noiseBlankerEnabled", BOOL },
            { "carrierAgc", BOOL }, { "lowPass", BOOL }, { "stereo", BOOL }, { "rds", BOOL }, { "rdsIncremental", BOOL },
            { "rdsInfo", BOOL },
            { "squelchMode", STR }, { "squelchType", STR }, { "deempMode", STR }, { "fmifnrPreset", STR }, { "rdsRegion", STR },
        };
        for (const char* demodName : { "FM", "WFM", "AM", "DSB", "USB", "CW", "LSB", "RAW" }) {
            if (!c.contains(demodName)) { continue; }
            json& d = c[demodName];
            if (!d.is_object()) { c.erase(demodName); changed = true; continue; }
            for (const Field& f : fields) {
                if (!d.contains(f.key)) { continue; }
                const json& v = d[f.key];
                bool ok = (f.kind == NUM && v.is_number()) || (f.kind == INT && v.is_number_integer()) ||
                          (f.kind == BOOL && v.is_boolean()) || (f.kind == STR && v.is_string());
                if (!ok) { d.erase(f.key); changed = true; continue; }
                if ((f.kind == NUM || f.kind == INT) && f.max > f.min) {
                    double x = v.get<double>();
                    if (x < f.min || x > f.max) {
                        x = std::clamp(x, f.min, f.max);
                        if (f.kind == INT) { d[f.key] = (int64_t)std::llround(x); }
                        else { d[f.key] = x; }
                        changed = true;
                    }
                }
            }
        }
        return changed;
    }

    std::vector<zeesdr::SettingDescriptor> makeDescriptors() {
        using zeesdr::SettingDescriptor;
        using zeesdr::SettingType;
        using zeesdr::Tier;

        // What each mode offers, from the demodulators themselves (temporary instances, never started)
        std::vector<DemodID> bwModes, deempModesList, squelchModesList, nbModesList, ifnrModes, hpModes;
        double minBw = 1e12, maxBw = 0;
        std::vector<SettingDescriptor> demodDescs;
        std::vector<std::vector<DemodID>> demodDescModes;
        {
            dsp::stream<dsp::complex_t> dummyIn;
            ConfigManager scratchConfig;  // the temporary demodulators must not touch the real config
            scratchConfig.conf = json::object();
            for (DemodID id : kDescribeOrder) {
                std::unique_ptr<demod::Demodulator> d(createDemod(id));
                d->init(name, &scratchConfig, &dummyIn, d->getDefaultBandwidth(), audioSampleRate);
                if (!d->getBandwidthLocked()) {
                    bwModes.push_back(id);
                    minBw = (std::min)(minBw, d->getMinBandwidth());
                    maxBw = (std::max)(maxBw, d->getMaxBandwidth());
                }
                if (d->getDeempAllowed()) { deempModesList.push_back(id); }
                if (d->getSquelchAllowed()) { squelchModesList.push_back(id); }
                if (d->getNBAllowed()) { nbModesList.push_back(id); }
                if (d->getFMIFNRAllowed()) { ifnrModes.push_back(id); }
                if (d->getHighPassAllowed()) { hpModes.push_back(id); }
                for (auto& desc : d->describe()) {
                    auto it = std::find_if(demodDescs.begin(), demodDescs.end(), [&](const SettingDescriptor& x) { return x.key == desc.key; });
                    if (it == demodDescs.end()) {
                        demodDescs.push_back(desc);
                        demodDescModes.push_back({ id });
                    }
                    else {
                        demodDescModes[it - demodDescs.begin()].push_back(id);
                    }
                }
            }
        }

        std::vector<SettingDescriptor> descs;

        SettingDescriptor mode;
        mode.key = "mode";
        mode.group = "Radio";
        mode.label = "Mode";
        mode.type = SettingType::Enum;
        for (DemodID id : kModeOrder) {
            const char* help = "";
            switch (id) {
                case RADIO_DEMOD_WFM: help = "Wide FM: FM broadcast radio (music stations, 88-108 MHz)"; break;
                case RADIO_DEMOD_NFM: help = "Narrow FM: walkie-talkies, repeaters, most VHF/UHF voice"; break;
                case RADIO_DEMOD_AM:  help = "AM: aircraft, medium and short wave broadcast"; break;
                case RADIO_DEMOD_DSB: help = "Double sideband: AM without the carrier"; break;
                case RADIO_DEMOD_USB: help = "Upper sideband: amateur and utility voice, usually above 10 MHz"; break;
                case RADIO_DEMOD_CW:  help = "CW: Morse code"; break;
                case RADIO_DEMOD_LSB: help = "Lower sideband: amateur voice, usually below 10 MHz"; break;
                case RADIO_DEMOD_RAW: help = "Raw: the signal itself as stereo audio (I/Q), for other programs"; break;
                default: break;
            }
            mode.options.push_back({ modeKey(id), modeKey(id), help });
        }
        mode.defaultValue = "WFM";
        mode.tier = Tier::Simple;
        mode.help = { "How the radio turns the signal into sound, chosen to match the kind of station.",
                      "Stations transmit in different ways (modulations). The radio must use the same one to make "
                      "sense of the signal: WFM for FM music stations, NFM for walkie-talkies and most VHF/UHF voice, "
                      "AM for aircraft and AM broadcast, USB or LSB for shortwave and amateur voice, CW for Morse code.",
                      "Changes how the signal is decoded and the default bandwidth. The wrong mode sounds like "
                      "distorted noise or Donald Duck. Each mode remembers its own bandwidth, squelch and other settings, "
                      "and some settings only exist in some modes.",
                      "Pick the mode that matches what you are listening to; if a station sounds wrong, try another mode." };
        mode.related = { "bandwidth" };
        descs.push_back(mode);

        SettingDescriptor bw;
        bw.key = "bandwidth";
        bw.group = "Radio";
        bw.label = "Bandwidth";
        bw.unit = "Hz";
        bw.type = SettingType::Frequency;
        bw.min = minBw;
        bw.max = maxBw;
        bw.step = 1;
        bw.defaultValue = 150000;
        bw.tier = Tier::Simple;
        bw.visibleWhen = modesExpr(bwModes);
        bw.help = { "How wide a slice of spectrum around the tuned frequency is listened to.",
                    "It should match the width of the station. Each mode has its own range and remembers its own value: "
                    "WFM 50-250 kHz, NFM 1-50 kHz, AM 1-15 kHz, USB and LSB 0.5-12 kHz, DSB 1-12 kHz, CW 50-500 Hz. "
                    "RAW uses a fixed width.",
                    "Wider lets the whole signal through but also more noise and neighbouring stations; narrower cuts "
                    "noise and interference but can make voices muffled or distorted. The VFO box on the waterfall "
                    "changes width too.",
                    "Narrow it when a nearby station bleeds in or the signal is noisy; widen it if the sound is muffled. "
                    "Values outside the current mode's range are refused." };
        bw.related = { "mode", "snapInterval" };
        descs.push_back(bw);

        // ZeeSDR: "Reduce hiss & static" (docs/superpowers/noise-reduction.md). One simple choice for everyone, advanced
        // controls under it. Voice and music modes only (not CW or RAW, where a steady tone is the wanted signal).
        {
            const std::vector<DemodID> nrModes = { RADIO_DEMOD_WFM, RADIO_DEMOD_NFM, RADIO_DEMOD_AM, RADIO_DEMOD_DSB, RADIO_DEMOD_USB, RADIO_DEMOD_LSB };
            const std::vector<DemodID> notchModes = { RADIO_DEMOD_AM, RADIO_DEMOD_DSB, RADIO_DEMOD_USB, RADIO_DEMOD_LSB };
            const char* group = "Reduce hiss & static";

            SettingDescriptor nrLvl;
            nrLvl.key = "noiseReduction";
            nrLvl.group = group;
            nrLvl.label = "Reduce hiss & static";
            nrLvl.type = SettingType::Enum;
            nrLvl.options = { { "off", "Off", "The sound is left exactly as it is" },
                              { "light", "Light", "A little less hiss and crackle, with the sound kept natural" },
                              { "medium", "Medium", "Clearly less hiss and crackle; a good start for weak stations" },
                              { "strong", "Strong", "As much as possible; voices can start to sound a little processed" },
                              { "custom", "Custom", "Move the sliders below to taste; it starts from the Medium settings" } };
            nrLvl.defaultValue = "off";
            nrLvl.tier = Tier::Simple;
            nrLvl.visibleWhen = modesExpr(nrModes);
            nrLvl.help = { "Turns down the hiss and crackle you hear on weak stations.",
                           "Quiets steady background hiss between the words or notes, removes short clicks and crackle, "
                           "and (on voice modes) trims treble that carries only noise. Each mode gets settings that suit it. "
                           "It works on the sound after it has been tuned, so it never changes what is received.",
                           "Weak stations sound cleaner and are easier to follow. Too much can make voices sound thin or "
                           "watery, and it adds a very small delay (about a fiftieth of a second).",
                           "Try Light on a noisy station. Move to Medium or Strong only if you still hear hiss; "
                           "leave it Off on strong, clear stations." };
            nrLvl.related = { "hissReduction", "staticBlanker", "trebleCutEnabled", "autoNotch" };
            descs.push_back(nrLvl);

            const std::string nrOn = andExpr(nrModes, "noiseReduction!='off'");

            SettingDescriptor hiss;
            hiss.key = "hissReduction";
            hiss.group = group;
            hiss.label = "Hiss reducer";
            hiss.unit = "%";
            hiss.type = SettingType::Float;
            hiss.min = 0;
            hiss.max = 100;
            hiss.step = 5;
            hiss.defaultValue = 0;
            hiss.tier = Tier::Advanced;
            hiss.visibleWhen = nrOn;
            hiss.help = { "How strongly steady background hiss is turned down.",
                          "Learns what the noise between the words sounds like, then turns down the pitches that are only "
                          "noise. It keeps relearning as the noise changes. 0 switches it off.",
                          "Higher removes more hiss but can make voices sound thin, watery or slightly robotic.",
                          "Raise it until the hiss fades, then stop; about 30 to 50 suits most voices." };
            hiss.related = { "noiseReduction" };
            descs.push_back(hiss);

            SettingDescriptor blank;
            blank.key = "staticBlanker";
            blank.group = group;
            blank.label = "Static and crackle remover";
            blank.unit = "%";
            blank.type = SettingType::Float;
            blank.min = 0;
            blank.max = 100;
            blank.step = 5;
            blank.defaultValue = 0;
            blank.tier = Tier::Advanced;
            blank.visibleWhen = nrOn;
            blank.help = { "How eagerly short clicks, pops and crackle are removed.",
                           "Finds very short bursts far louder than the sound around them (a car ignition, an electric "
                           "fence, lightning) and fills the gap smoothly. 0 switches it off.",
                           "Higher catches smaller clicks, but may also clip sharp parts of speech.",
                           "Raise it if you hear ticking or popping; keep it low for music." };
            blank.related = { "noiseReduction" };
            descs.push_back(blank);

            SettingDescriptor cutOn;
            cutOn.key = "trebleCutEnabled";
            cutOn.group = group;
            cutOn.label = "Treble cut";
            cutOn.type = SettingType::Bool;
            cutOn.defaultValue = false;
            cutOn.tier = Tier::Advanced;
            cutOn.visibleWhen = nrOn;
            cutOn.help = { "Cuts the highest pitches, where hiss is loudest.",
                           "A gentle filter that lets everything below the cut-off pass and turns the pitches above it down.",
                           "Hissy, harsh sound gets softer; very high sounds, such as cymbals or the 's' of speech, get duller.",
                           "Turn it on for voice stations; leave it off for music." };
            cutOn.related = { "trebleCutHz" };
            descs.push_back(cutOn);

            SettingDescriptor cutHz;
            cutHz.key = "trebleCutHz";
            cutHz.group = group;
            cutHz.label = "Treble cut pitch";
            cutHz.unit = "Hz";
            cutHz.type = SettingType::Float;
            cutHz.min = zeesdr::nr::kMinTrebleCutHz;
            cutHz.max = zeesdr::nr::kMaxTrebleCutHz;
            cutHz.step = 100;
            cutHz.defaultValue = 4000;
            cutHz.tier = Tier::Advanced;
            cutHz.visibleWhen = andExpr(nrModes, "noiseReduction!='off' && trebleCutEnabled");
            cutHz.help = { "The pitch above which sound is turned down.",
                           "Speech needs about 3,000 Hz; music and FM stations reach 15,000 Hz.",
                           "Lower is quieter and duller; higher keeps more detail and more hiss.",
                           "Try 4,500 for voice and 12,000 or more for music." };
            cutHz.related = { "trebleCutEnabled" };
            descs.push_back(cutHz);

            SettingDescriptor notch;
            notch.key = "autoNotch";
            notch.group = group;
            notch.label = "Remove whistles and steady tones";
            notch.type = SettingType::Bool;
            notch.defaultValue = false;
            notch.tier = Tier::Advanced;
            notch.visibleWhen = andExpr(notchModes, "noiseReduction!='off'");
            notch.help = { "Removes a steady whistle or hum that sits on top of the voice.",
                           "Finds a narrow tone that stays put for a fraction of a second (the whistle between two "
                           "stations, a carrier, a heterodyne) and turns down just that pitch. Voices move around and are left alone.",
                           "The whistle fades away after about half a second. Holding a note for a very long time can "
                           "also be mistaken for a whistle.",
                           "Turn it on when a constant whistle is annoying on AM or voice stations." };
            descs.push_back(notch);
        }

        SettingDescriptor sqOn;
        sqOn.key = "squelchEnabled";
        sqOn.group = "Squelch";
        sqOn.label = "Squelch";
        sqOn.type = SettingType::Bool;
        sqOn.defaultValue = false;
        sqOn.tier = Tier::Simple;
        sqOn.visibleWhen = modesExpr(squelchModesList);
        sqOn.help = { "Silence the audio while no station is transmitting.",
                      "Squelch mutes the hiss you hear between transmissions. Normally it opens when the signal is "
                      "stronger than the squelch level; other kinds (CTCSS tones) are under Squelch type.",
                      "On: quiet until a station transmits, then the sound comes through. Off: you always hear the "
                      "receiver, including background noise.",
                      "Turn it on for channels with occasional transmissions (walkie-talkies, aircraft, repeaters). "
                      "Leave it off for continuous broadcasts or very weak signals that would keep it shut." };
        sqOn.related = { "squelchLevel", "squelchMode" };
        descs.push_back(sqOn);

        SettingDescriptor sqLevel;
        sqLevel.key = "squelchLevel";
        sqLevel.group = "Squelch";
        sqLevel.label = "Squelch level";
        sqLevel.unit = "dB";
        sqLevel.type = SettingType::Float;
        sqLevel.min = MIN_SQUELCH;
        sqLevel.max = MAX_SQUELCH;
        sqLevel.defaultValue = MIN_SQUELCH;
        sqLevel.tier = Tier::Simple;
        sqLevel.visibleWhen = andExpr(squelchModesList, "squelchEnabled && squelchMode=='power'");
        sqLevel.help = { "How strong a signal must be before the squelch lets the sound through.",
                         "Signal power inside the bandwidth, in decibels (dB): -100 dB lets almost anything through, "
                         "values closer to 0 need a stronger signal. Each mode remembers its own level.",
                         "Higher: only stronger stations are heard. Lower: weaker stations, and eventually noise, open "
                         "the squelch.",
                         "While nobody is transmitting, raise it slowly until the hiss just stops. If weak stations get "
                         "cut off, lower it a little." };
        sqLevel.related = { "squelchEnabled" };
        descs.push_back(sqLevel);

        SettingDescriptor vol;
        vol.key = "volume";
        vol.group = "Radio";
        vol.label = "Volume";
        vol.type = SettingType::Float;
        vol.min = 0.0;
        vol.max = 1.0;
        vol.step = 0.01;
        vol.defaultValue = 1.0;
        vol.tier = Tier::Simple;
        vol.help = { "How loud this radio plays.",
                     "The volume of this radio's audio stream; it is the same value as the stream volume in the audio "
                     "settings.",
                     "0 is silent, 1 is full level. Only the loudness changes, not what is received.",
                     "Turn it down if the sound is too loud or distorts, up if it is too quiet." };
        descs.push_back(vol);

        SettingDescriptor snap;
        snap.key = "snapInterval";
        snap.group = "Radio";
        snap.label = "Snap interval";
        snap.unit = "Hz";
        snap.type = SettingType::Int;
        snap.min = 1;
        snap.max = 1e9;
        snap.step = 1;
        snap.defaultValue = 100000;
        snap.tier = Tier::Advanced;
        snap.help = { "Step the tuning snaps to when you click or drag on the waterfall.",
                      "Stations usually sit on a channel grid (100 kHz for FM broadcast, 12.5 or 25 kHz for "
                      "walkie-talkies). Each mode remembers its own step.",
                      "Clicking near a station lands exactly on the nearest multiple of this step.",
                      "Set it to the channel spacing of the band you are exploring; 1 Hz turns snapping off." };
        snap.related = { "bandwidth" };
        descs.push_back(snap);

        SettingDescriptor deemph;
        deemph.key = "deemphasis";
        deemph.group = "Audio";
        deemph.label = "De-emphasis";
        deemph.type = SettingType::Enum;
        deemph.options = { { "none", "None", "No correction" },
                           { "22us", "22 \xC2\xB5s", "Light correction" },
                           { "50us", "50 \xC2\xB5s", "Europe and most of the world" },
                           { "75us", "75 \xC2\xB5s", "The Americas and South Korea" } };
        deemph.defaultValue = "50us";
        deemph.tier = Tier::Advanced;
        deemph.visibleWhen = modesExpr(deempModesList);
        deemph.help = { "Restore the natural tone of FM audio and reduce hiss.",
                        "FM transmitters boost the treble before sending; de-emphasis turns it back down by the same "
                        "amount. WFM defaults to 50 \xC2\xB5s, NFM to none. Each mode remembers its own value.",
                        "The wrong value makes the sound too sharp and hissy (too little) or dull (too much).",
                        "Use 75 \xC2\xB5s for FM broadcast in the Americas, 50 \xC2\xB5s elsewhere; leave NFM on none "
                        "unless voices sound harsh." };
        descs.push_back(deemph);

        SettingDescriptor sqMode;
        sqMode.key = "squelchMode";
        sqMode.group = "Squelch";
        sqMode.label = "Squelch type";
        sqMode.type = SettingType::Enum;
        sqMode.options = { { "power", "Power", "Opens when the signal is stronger than the squelch level" },
                           { "ctcss_mute", "CTCSS (mute)", "Opens only for transmissions carrying the chosen CTCSS tone" },
                           { "ctcss_decode", "CTCSS (decode only)", "Never mutes; detects which CTCSS tone is sent" } };
        sqMode.defaultValue = "power";
        sqMode.tier = Tier::Advanced;
        sqMode.visibleWhen = andExpr(squelchModesList, "squelchEnabled");
        sqMode.help = { "What opens the squelch: signal strength, or a hidden CTCSS tone.",
                        "Many walkie-talkies and repeaters send a low tone (CTCSS) you cannot hear, so receivers can "
                        "ignore other users on the same channel.",
                        "Power listens to everything above the level. CTCSS (mute) plays only transmissions with the "
                        "chosen tone. CTCSS (decode only) plays everything and only detects the tone.",
                        "Leave it on Power unless you want to follow one group on a busy shared channel." };
        sqMode.related = { "squelchEnabled", "squelchLevel", "ctcssTone" };
        descs.push_back(sqMode);

        SettingDescriptor ctcssDesc;
        ctcssDesc.key = "ctcssTone";
        ctcssDesc.group = "Squelch";
        ctcssDesc.label = "CTCSS tone";
        ctcssDesc.unit = "Hz";
        ctcssDesc.type = SettingType::Enum;
        for (int i = 0; i < ctcssTones.size(); i++) {
            std::string k = ctcssKey(i);
            ctcssDesc.options.push_back({ k, k == "any" ? "Any" : k + " Hz", k == "any" ? "Any CTCSS tone opens the squelch" : "" });
        }
        ctcssDesc.defaultValue = ctcssKey(ctcssTones.valueId(dsp::noise_reduction::CTCSS_TONE_67Hz));
        ctcssDesc.tier = Tier::Advanced;
        ctcssDesc.visibleWhen = andExpr(squelchModesList, "squelchEnabled && squelchMode=='ctcss_mute'");
        ctcssDesc.help = { "The hidden tone a transmission must carry to be heard (CTCSS mute).",
                           "CTCSS tones are standard frequencies between 67 and 254.1 Hz, sent below the voice.",
                           "Only transmissions with this tone open the squelch; 'Any' accepts every tone.",
                           "Set it to the tone your group or repeater uses (often printed in repeater lists)." };
        ctcssDesc.related = { "squelchMode" };
        descs.push_back(ctcssDesc);

        SettingDescriptor nbOn;
        nbOn.key = "noiseBlankerEnabled";
        nbOn.group = "Noise reduction";
        nbOn.label = "Noise blanker";
        nbOn.type = SettingType::Bool;
        nbOn.defaultValue = false;
        nbOn.tier = Tier::Advanced;
        nbOn.visibleWhen = modesExpr(nbModesList);
        nbOn.help = { "Remove short clicks and pops caused by electrical interference.",
                      "Blanks out very short, strong pulses (car ignitions, electric fences, switching power supplies). "
                      "Marked work in progress in SDR++.",
                      "Clicks and crackles get quieter; set too aggressively it can distort strong signals.",
                      "Turn it on if you hear regular ticking or popping; leave it off otherwise." };
        nbOn.related = { "noiseBlankerLevel" };
        descs.push_back(nbOn);

        SettingDescriptor nbLvl;
        nbLvl.key = "noiseBlankerLevel";
        nbLvl.group = "Noise reduction";
        nbLvl.label = "Noise blanker level";
        nbLvl.unit = "dB";
        nbLvl.type = SettingType::Float;
        nbLvl.min = MIN_NB;
        nbLvl.max = MAX_NB;
        nbLvl.defaultValue = MIN_NB;
        nbLvl.tier = Tier::Advanced;
        nbLvl.visibleWhen = andExpr(nbModesList, "noiseBlankerEnabled");
        nbLvl.help = { "How far a pulse must stand above the signal before the noise blanker removes it.",
                       "In decibels above the average signal level.",
                       "Lower values remove more pulses but can also cut into the wanted signal.",
                       "Start high and lower it until the clicks go away." };
        nbLvl.related = { "noiseBlankerEnabled" };
        descs.push_back(nbLvl);

        SettingDescriptor ifnr;
        ifnr.key = "ifNoiseReduction";
        ifnr.group = "Noise reduction";
        ifnr.label = "IF noise reduction";
        ifnr.type = SettingType::Bool;
        ifnr.defaultValue = false;
        ifnr.tier = Tier::Advanced;
        ifnr.visibleWhen = modesExpr(ifnrModes);
        ifnr.help = { "Reduce background noise on FM signals before they are decoded.",
                      "Removes noise around the FM signal using a spectral filter (FM IF noise reduction).",
                      "Weak FM stations sound cleaner; it uses more CPU and can add a slightly watery sound.",
                      "Try it on weak FM signals; leave it off for strong ones." };
        ifnr.related = { "ifNoiseReductionPreset" };
        descs.push_back(ifnr);

        SettingDescriptor ifnrPreset;
        ifnrPreset.key = "ifNoiseReductionPreset";
        ifnrPreset.group = "Noise reduction";
        ifnrPreset.label = "IF noise reduction preset";
        ifnrPreset.type = SettingType::Enum;
        ifnrPreset.options = { { "noaa_apt", "NOAA APT", "NOAA weather satellite pictures (APT)" },
                               { "voice", "Voice", "Speech (walkie-talkies, repeaters)" },
                               { "narrow_band", "Narrow band", "Very narrow signals" } };
        ifnrPreset.defaultValue = "voice";
        ifnrPreset.tier = Tier::Advanced;
        ifnrPreset.visibleWhen = "mode=='NFM' && ifNoiseReduction";
        ifnrPreset.help = { "What kind of narrow FM signal the IF noise reduction is tuned for.",
                            "Each preset uses a filter resolution suited to that signal.",
                            "Changes how strongly noise is removed and how much of the signal is kept.",
                            "Pick the preset that matches what you are receiving; Voice suits most NFM listening." };
        ifnrPreset.related = { "ifNoiseReduction" };
        descs.push_back(ifnrPreset);

        SettingDescriptor hp;
        hp.key = "highPass";
        hp.group = "Audio";
        hp.label = "High pass";
        hp.type = SettingType::Bool;
        hp.defaultValue = false;
        hp.tier = Tier::Advanced;
        hp.visibleWhen = modesExpr(hpModes);
        hp.help = { "Cut deep rumble and hum below about 300 Hz from the audio.",
                    "Removes low audio frequencies, including the hidden CTCSS tones some transmitters send.",
                    "Voices sound thinner but clearer; music loses its bass.",
                    "Turn it on for voice channels with a humming or buzzing background." };
        descs.push_back(hp);

        // Demodulator settings: one descriptor per key, visible in the modes that have it
        for (size_t i = 0; i < demodDescs.size(); i++) {
            SettingDescriptor d = demodDescs[i];
            std::string own = d.visibleWhen;
            d.visibleWhen = own.empty() ? modesExpr(demodDescModes[i]) : andExpr(demodDescModes[i], own);
            descs.push_back(d);
        }

        // ZeeSDR: read-only readouts (schema only; values arrive as telemetry under this owner). signalDbfs/snrDb are
        // published by the engine's meter for the VFO of the same name; the rest by telemetryTick().
        auto readout = [&](const char* key, const char* label, SettingType type, const char* unit, Tier tier,
                           const std::string& visibleWhen, const char* help) {
            SettingDescriptor r;
            r.key = key;
            r.group = "Signal";
            r.label = label;
            r.unit = unit;
            r.type = type;
            r.tier = tier;
            r.readOnly = true;
            r.visibleWhen = visibleWhen;
            r.help.shortText = help;
            descs.push_back(r);
        };
        readout("signalDbfs", "Signal level", SettingType::Float, "dBFS", Tier::Simple, "",
                "How strong the signal inside the tuned bandwidth is; 0 dBFS is the strongest the receiver can handle.");
        readout("snrDb", "Signal to noise", SettingType::Float, "dB", Tier::Simple, "",
                "How far the signal stands above the background noise; higher means clearer reception.");
        // ZeeSDR: what "Reduce hiss & static" is doing right now (null while the matching stage is off)
        {
            const std::vector<DemodID> nrModes = { RADIO_DEMOD_WFM, RADIO_DEMOD_NFM, RADIO_DEMOD_AM, RADIO_DEMOD_DSB, RADIO_DEMOD_USB, RADIO_DEMOD_LSB };
            const std::string on = andExpr(nrModes, "noiseReduction!='off'");
            auto nrReadout = [&](const char* key, const char* label, SettingType type, const char* unit, const char* help) {
                readout(key, label, type, unit, Tier::Advanced, on, help);
                descs.back().group = "Reduce hiss & static";
            };
            nrReadout("hissCutDb", "Hiss turned down by", SettingType::Float, "dB",
                      "How much quieter the background hiss is right now, on average across the pitches.");
            nrReadout("clicksPerSec", "Clicks removed", SettingType::Int, "per second",
                      "How many clicks and pops were removed in the last second.");
            nrReadout("notchedHz", "Whistle removed at", SettingType::String, "Hz",
                      "The pitch of the steady whistle that is being turned down; empty while there is none.");
        }
        readout("squelchOpen", "Squelch open", SettingType::Bool, "", Tier::Simple,
                andExpr(squelchModesList, "squelchEnabled"),
                "Whether the squelch is letting the sound through right now (a station is transmitting).");
        readout("ctcssDetected", "Detected CTCSS tone", SettingType::String, "Hz", Tier::Advanced,
                andExpr(squelchModesList, "squelchEnabled && (squelchMode=='ctcss_mute' || squelchMode=='ctcss_decode')"),
                "The hidden CTCSS tone the current transmission carries, in Hz; empty while none is detected.");
        readout("rdsPI", "RDS station code", SettingType::String, "", Tier::Advanced, "mode=='WFM' && rds",
                "The station's RDS identification code (PI), four hexadecimal digits.");
        readout("rdsPS", "RDS station name", SettingType::String, "", Tier::Advanced, "mode=='WFM' && rds",
                "The station name sent by RDS, up to 8 characters.");
        readout("rdsRT", "RDS radio text", SettingType::String, "", Tier::Advanced, "mode=='WFM' && rds",
                "The text the station sends by RDS, such as the song title or programme.");
        const char* rdsAdv = "mode=='WFM' && rds && rdsAdvanced";
        readout("rdsProgramType", "Programme type", SettingType::String, "", Tier::Advanced, rdsAdv,
                "The kind of programme the station says it is playing, such as News, Pop Music or Sports.");
        readout("rdsCoverage", "Coverage area", SettingType::String, "", Tier::Advanced, rdsAdv,
                "How far the station reaches, as it announces it: Local, Regional, National or International.");
        readout("rdsCallsign", "Call sign", SettingType::String, "", Tier::Advanced,
                std::string(rdsAdv) + " && rdsRegion=='na'",
                "The station's call sign (such as KABC), worked out from its RDS code; North America only.");
        return descs;
    }

    // Reflects the current state into the registry (no handler call)
    // ZeeSDR: a value of this radio's settings owner (only if the registration succeeded: never another owner's)
    void publishValue(const char* key, const nlohmann::json& v) {
        if (ownerRegistered) { zeesdr::settings().setFromModule(name, key, v); }
    }

    void publishValues() {
        auto put = [&](const char* key, const nlohmann::json& v) { publishValue(key, v); };
        put("mode", modeKey(selectedDemodID));
        put("bandwidth", (int64_t)std::llround(bandwidth));
        put("snapInterval", snapInterval);
        put("deemphasis", deempKey(deempModes[deempId]));
        put("squelchEnabled", squelchModes[squelchModeId] != SQUELCH_MODE_OFF);
        put("squelchMode", squelchModes.key(squelchModes.valueId(squelchType)));
        put("squelchLevel", (double)squelchLevel);
        put("ctcssTone", ctcssKey(ctcssToneId));
        put("noiseBlankerEnabled", nbEnabled);
        put("noiseBlankerLevel", (double)nbLevel);
        put("ifNoiseReduction", FMIFNREnabled);
        put("ifNoiseReductionPreset", ifnrKey(ifnrPresets[fmIFPresetId]));
        put("highPass", highPass);
        put("noiseReduction", zeesdr::nr::levelKey(nrLevel));
        put("hissReduction", nrHiss);
        put("staticBlanker", nrBlank);
        put("trebleCutEnabled", nrCutOn);
        put("trebleCutHz", nrCutHz);
        put("autoNotch", nrNotch);
        put("volume", (double)stream.getVolume());
        if (selectedDemod) {
            const nlohmann::json values = selectedDemod->settingValues();  // keep alive: items() refers to it
            for (auto& [k, v] : values.items()) { put(k.c_str(), v); }
        }
    }

    // Settings handler: what each menu control did. Values are type- and range-checked by the registry.
    bool onSettingChanged(const std::string& key, const nlohmann::json& value) {
        std::lock_guard<std::recursive_mutex> lck(radioMtx);
        InternalUpdate iu(this);
        // ZeeSDR: before the enabled check. Upstream's volume slider lives in the sidebar, not in the radio's menu: the
        // stream (and its volume) exists while the radio is disabled.
        if (key == "volume") {
            // Upstream's sidebar volume slider for this stream; mirrored to core setting stream.<name>.volume
            sigpath::sinkManager.setStreamVolume(name, value.get<float>());
            return true;
        }
        if (!enabled || !selectedDemod) { return false; }  // the menu was disabled while the module is

        if (key == "mode") {
            int id = modeId(value.get<std::string>());
            if (id < 0) { return false; }
            if (id != selectedDemodID) { selectDemodByID((DemodID)id); }
            publishValues();
            return true;
        }
        if (key == "bandwidth") {
            double bw = value.get<double>();
            if (bandwidthLocked || bw < minBandwidth || bw > maxBandwidth) { return false; }
            setBandwidth(bw);
            return true;
        }
        if (key == "snapInterval") {
            snapInterval = (std::max)(1, value.get<int>());
            if (vfo) { vfo->setSnapInterval(snapInterval); }
            config.acquire();
            config.conf[name][selectedDemod->getName()]["snapInterval"] = snapInterval;
            config.release(true);
            return true;
        }
        if (key == "deemphasis") {
            if (!deempAllowed) { return false; }
            const std::string k = value.get<std::string>();
            for (int i = 0; i < deempModes.size(); i++) {
                if (k != deempKey(deempModes.value(i))) { continue; }
                setDeemphasisMode(deempModes.value(i));
                return true;
            }
            return false;
        }
        if (key == "squelchEnabled") {
            if (!squelchAllowed) { return false; }
            setSquelchMode(value.get<bool>() ? squelchType : SQUELCH_MODE_OFF);
            return true;
        }
        if (key == "squelchMode") {
            if (!squelchAllowed) { return false; }
            const std::string k = value.get<std::string>();
            if (!squelchModes.keyExists(k) || k == "off") { return false; }
            squelchType = squelchModes.value(squelchModes.keyId(k));
            config.acquire();
            config.conf[name][selectedDemod->getName()]["squelchType"] = k;
            config.release(true);
            if (squelchModes[squelchModeId] != SQUELCH_MODE_OFF) { setSquelchMode(squelchType); }
            return true;
        }
        if (key == "squelchLevel") {
            if (!squelchAllowed) { return false; }
            setSquelchLevel(value.get<float>());
            return true;
        }
        if (key == "ctcssTone") {
            if (!squelchAllowed) { return false; }
            int id = ctcssIdFromKey(value.get<std::string>());
            if (id < 0) { return false; }
            // Upstream only offers the tone in CTCSS mute mode; it is remembered in the other modes too
            ctcssToneId = id;
            if (squelchModes[squelchModeId] == SQUELCH_MODE_CTCSS_MUTE) { setRequiredTone(ctcssTones[ctcssToneId]); }
            config.acquire();
            config.conf[name][selectedDemod->getName()]["ctcssTone"] = ctcssTones.key(ctcssToneId);
            config.release(true);
            return true;
        }
        if (key == "noiseBlankerEnabled") {
            if (!nbAllowed) { return false; }
            setNBEnabled(value.get<bool>());
            return true;
        }
        if (key == "noiseBlankerLevel") {
            if (!nbAllowed) { return false; }
            setNBLevel(value.get<float>());
            return true;
        }
        if (key == "ifNoiseReduction") {
            if (!FMIFNRAllowed) { return false; }
            setFMIFNREnabled(value.get<bool>());
            return true;
        }
        if (key == "ifNoiseReductionPreset") {
            if (selectedDemodID != RADIO_DEMOD_NFM) { return false; }  // the menu only offered it in NFM
            const std::string k = value.get<std::string>();
            for (int i = 0; i < ifnrPresets.size(); i++) {
                if (k != ifnrKey(ifnrPresets.value(i))) { continue; }
                setIFNRPreset(ifnrPresets.value(i));
                return true;
            }
            return false;
        }
        if (key == "highPass") {
            if (!highPassAllowed) { return false; }
            setHighPass(value.get<bool>());
            return true;
        }
        // ZeeSDR: Reduce hiss & static
        if (key == "noiseReduction") {
            zeesdr::nr::Level l;
            if (!nrAllowed || !zeesdr::nr::levelFromKey(value.get<std::string>(), l)) { return false; }
            setNoiseReductionLevel(l);
            return true;
        }
        if (key == "hissReduction" || key == "staticBlanker" || key == "trebleCutHz" || key == "trebleCutEnabled" || key == "autoNotch") {
            if (!nrAllowed || (key == "autoNotch" && nrFamily == zeesdr::nr::Family::Wfm) ||
                (key == "autoNotch" && nrFamily == zeesdr::nr::Family::Nfm)) { return false; }
            if (key == "hissReduction") { nrHiss = std::clamp((int)std::lround(value.get<double>()), 0, 100); }
            else if (key == "staticBlanker") { nrBlank = std::clamp((int)std::lround(value.get<double>()), 0, 100); }
            else if (key == "trebleCutHz") { nrCutHz = std::clamp((int)std::lround(value.get<double>()), zeesdr::nr::kMinTrebleCutHz, zeesdr::nr::kMaxTrebleCutHz); }
            else if (key == "trebleCutEnabled") { nrCutOn = value.get<bool>(); }
            else { nrNotch = value.get<bool>(); }
            // Editing one of the advanced values makes the level "Custom": the label must not say Light while it is not
            if (nrLevel != zeesdr::nr::Level::Custom && nrLevel != zeesdr::nr::Level::Off) {
                nrLevel = zeesdr::nr::Level::Custom;
                publishValue("noiseReduction", zeesdr::nr::levelKey(nrLevel));
            }
            applyNoiseReduction(false);
            return true;
        }
        // Demodulator-specific (formerly selectedDemod->showMenu()); false for other modes' settings
        return selectedDemod->applySetting(key, value);
    }

    // Replaces the waterfall's onUserChangedBandwidth: a bandwidth edit made in the UI through zeesdr::vfos()
    void onVfoChanged(const std::string& vfoName) {
        if (vfoName != name) { return; }
        std::optional<zeesdr::VfoState> st = zeesdr::vfos().get(name);
        // The offset for the telemetry tick's retune check (any change, including the radio's own)
        tickOffsetHz.store(st ? st->offsetHz : NAN);
        std::lock_guard<std::recursive_mutex> lck(radioMtx);
        if (internalUpdates > 0 || !vfo || !selectedDemod || bandwidthLocked) { return; }
        if (!st || st->bandwidthHz == (double)bandwidth) { return; }
        InternalUpdate iu(this);
        setBandwidth(st->bandwidthHz);
        publishValue("bandwidth", (int64_t)std::llround(bandwidth));
    }

    // Callbacks from zeesdr::vfos() and the registry may still be in flight after unsubscribing; the guard makes
    // a late one do nothing once the module is being destroyed.
    struct CallbackGuard {
        std::recursive_mutex mtx;
        RadioModule* self = NULL;
    };

    // Debug builds, ZEESDR_RADIO_TEST_HOOKS=1 before zse_init: "_test" {"rdsInject":{"pi":n,"ps":s}} makes the WFM
    // decoder hold a valid station name, so a test can watch a retune clear it without an RDS recording (review I1).
    void registerTestHook() {
#ifdef ZEESDR_TESTING
        char flag[4] = {};
        if (GetEnvironmentVariableA("ZEESDR_RADIO_TEST_HOOKS", flag, sizeof flag) != 1 || flag[0] != '1') { return; }
        testHookRegistered = zeesdr::methods().registerMethod(name, "_test", [this](const nlohmann::json& p, nlohmann::json&) {
            if (!p.is_object() || !p.contains("rdsInject") || !p["rdsInject"].is_object()) { return ZSE_ERR_TYPE_MISMATCH; }
            const nlohmann::json& r = p["rdsInject"];
            if (!r.contains("pi") || !r["pi"].is_number_integer() || !r.contains("ps") || !r["ps"].is_string()) {
                return ZSE_ERR_TYPE_MISMATCH;
            }
            std::lock_guard<std::recursive_mutex> lck(radioMtx);
            auto* wfm = dynamic_cast<demod::WFM*>(selectedDemod);
            if (!wfm) { return ZSE_ERR_REJECTED; }
            wfm->injectRdsForTest((uint16_t)r["pi"].get<int>(), r["ps"].get<std::string>());
            return ZSE_OK;
        });
#endif
    }

    void subscribeCallbacks() {
        // The telemetry tick's retune check needs the offset from the start: a VFO whose offset never changes (centre
        // tuning) would otherwise leave it unknown, and the first retune of a session would be missed (review I1)
        if (std::optional<zeesdr::VfoState> st = zeesdr::vfos().get(name)) { tickOffsetHz.store(st->offsetHz); }
        cbGuard = std::make_shared<CallbackGuard>();
        cbGuard->self = this;
        std::shared_ptr<CallbackGuard> g = cbGuard;
        vfoSub = zeesdr::vfos().onChanged.subscribe([g](const std::string& vfoName) {
            std::lock_guard<std::recursive_mutex> lk(g->mtx);
            if (g->self) { g->self->onVfoChanged(vfoName); }
        });
        // The stream volume can also change through core setting stream.<name>.volume: keep "volume" in step
        const std::string volKey = "stream." + name + ".volume";
        valueSub = zeesdr::settings().onValueChanged.subscribe([g, volKey](const std::pair<std::string, std::string>& ok) {
            if (ok.first != "core" || ok.second != volKey) { return; }
            std::lock_guard<std::recursive_mutex> lk(g->mtx);
            if (!g->self) { return; }
            std::optional<nlohmann::json> v = zeesdr::settings().get("core", volKey);
            if (v) { g->self->publishValue("volume", *v); }
        });
    }

    void unsubscribeCallbacks() {
        zeesdr::vfos().onChanged.unsubscribe(vfoSub);
        zeesdr::settings().onValueChanged.unsubscribe(valueSub);
        if (cbGuard) {
            std::lock_guard<std::recursive_mutex> lk(cbGuard->mtx);
            cbGuard->self = NULL;
        }
    }

    // Telemetry readouts of this radio (owner = instance name): squelchOpen, ctcssDetected and the demodulator's own
    // keys (kDemodTelemetryKeys). signalDbfs/snrDb under the same owner are the engine's VFO meter (reserved keys):
    // the radio only declares their readOnly descriptors.
    static constexpr const char* kDemodTelemetryKeys[] = { "rdsPI", "rdsPS", "rdsRT", "rdsProgramType", "rdsCoverage",
                                                           "rdsCallsign" };

    // Runs on the squelch probe's worker thread (a DSP thread) once per IF block, publishes at most every 100 ms.
    // Never takes radioMtx (disable() holds it while ifChain.stop() joins this very thread). Locks, all try-locked so
    // the tick never waits (it is skipped and retried on the next block instead):
    //  - telemetryMtx: selectDemod holds it only while swapping the selectedDemod pointer (the old demodulator is
    //    stopped and deleted after releasing it), so the demodulator used here cannot be deleted meanwhile.
    //  - the engine's meter lock, via zeesdr::publishIfStreaming: values are published only while a source streams,
    //    and the stop path clears this owner under that lock, so a late block cannot republish after the clear.
    // Lock order: telemetryMtx -> meter lock -> Telemetry -> EventBus; neither of the first two is held while a thread
    // is joined. The squelch mode and required CTCSS tone are read from atomic mirrors, ctcss.getCurrentTone() is
    // atomic, ctcssTones is never modified after construction, and the demodulator's telemetry() reads only atomics
    // and internally locked decoder state.
    void telemetryTick(bool open) {
        const auto now = std::chrono::steady_clock::now();
        if (now - lastTick < std::chrono::milliseconds(100)) { return; }
        std::unique_lock<std::mutex> lk(telemetryMtx, std::try_to_lock);
        if (!lk.owns_lock()) { return; }
        try {  // an exception escaping a DSP thread would end the process
            if (publishTelemetry(open)) { lastTick = now; }
        }
        catch (const std::exception& e) {
            lastTick = now;
            flog::error("Radio '{0}': telemetry tick failed: {1}", name, e.what());
        }
    }

    // telemetryMtx held by telemetryTick. Returns false if nothing was published (no source streaming, or the meter lock
    // was busy).
    bool publishTelemetry(bool open) {
        using namespace dsp::noise_reduction;
        const SquelchMode mode = tickSquelchMode.load();
        if (mode == SQUELCH_MODE_CTCSS_MUTE) {
            // As CTCSSSquelch mutes (ctcss_squelch.h): open only while the required tone (or any tone) is detected
            const CTCSSTone cur = ctcss.getCurrentTone();
            const CTCSSTone req = tickRequiredTone.load();
            open = open && (cur == req || (cur != CTCSS_TONE_NONE && req == CTCSS_TONE_ANY));
        }
        nlohmann::json values = nlohmann::json::object();
        values["squelchOpen"] = (mode == SQUELCH_MODE_OFF || open);

        nlohmann::json tone;  // null: no tone detected, or not in a CTCSS squelch mode
        if (mode == SQUELCH_MODE_CTCSS_MUTE || mode == SQUELCH_MODE_CTCSS_DECODE) {
            const CTCSSTone t = ctcss.getCurrentTone();
            if (t >= 0 && t < _CTCSS_TONE_COUNT) { tone = ctcssKey(ctcssTones.valueId(t)); }
        }
        values["ctcssDetected"] = std::move(tone);

        // Reduce hiss & static: what it is doing now (atomics of the reducer only; null while that stage is off)
        {
            const zeesdr::nr::Settings ns = nrBlock.nr.settings();
            const bool nrRun = nrBlock.nr.enabled();
            const bool hissOn = nrRun && (ns.hissPercent > 0 || ns.autoNotch);
            values["hissCutDb"] = hissOn ? nlohmann::json((double)nrBlock.nr.reductionDb()) : nlohmann::json();
            const int notchHz = nrBlock.nr.notchedHz();
            values["notchedHz"] = (nrRun && ns.autoNotch && notchHz > 0) ? nlohmann::json(std::to_string(notchHz)) : nlohmann::json();
            nlohmann::json clicks;
            if (nrRun && ns.blankerPercent > 0) {
                const auto t = std::chrono::steady_clock::now();
                const uint32_t total = nrBlock.nr.clicksRemoved();
                const double dt = std::chrono::duration<double>(t - tickClicksAt).count();
                clicks = (tickClicksAt.time_since_epoch().count() != 0 && dt > 0.0 && dt < 5.0)
                    ? (int64_t)std::llround((double)(uint32_t)(total - tickClicks) / dt) : 0;
                tickClicks = total;
                tickClicksAt = t;
            }
            else {
                tickClicksAt = {};
            }
            values["clicksPerSec"] = std::move(clicks);
        }

        // A retune or a centre move (the receiver's absolute frequency changed) clears the demodulator's station data
        // before it is read, so its keys are published as null in this very tick. Atomics only: no API lock here.
        if (selectedDemod && retuneWatch.changed(zeesdr::vfos().viewCenterHz.load() + tickOffsetHz.load())) {
            selectedDemod->onRetune();
        }
        const nlohmann::json demodTm = selectedDemod ? selectedDemod->telemetry() : nlohmann::json::object();
        for (const char* key : kDemodTelemetryKeys) {
            values[key] = demodTm.contains(key) ? demodTm[key] : nlohmann::json();  // missing -> null
        }

        return zeesdr::publishIfStreaming([&] {
            for (auto& [key, v] : values.items()) { zeesdr::telemetry().publish(name, key, v); }
        });
    }

    void setRequiredTone(dsp::noise_reduction::CTCSSTone tone) {  // CTCSS squelch block + the tick's mirror
        ctcss.setRequiredTone(tone);
        tickRequiredTone.store(tone);
    }

    // ======================= end ZeeSDR =======================

    demod::Demodulator* instantiateDemod(DemodID id) {
        demod::Demodulator* demod = createDemod(id);  // ZeeSDR: switch moved to createDemod()
        if (!demod) { return NULL; }

        // Default config
        double bw = demod->getDefaultBandwidth();
        config.acquire();
        if (!config.conf[name].contains(demod->getName())) {
            config.conf[name][demod->getName()]["bandwidth"] = bw;
            config.conf[name][demod->getName()]["snapInterval"] = demod->getDefaultSnapInterval();
            config.conf[name][demod->getName()]["squelchLevel"] = MIN_SQUELCH;
            config.conf[name][demod->getName()]["squelchEnabled"] = false;
            config.release(true);
        }
        else {
            config.release();
        }
        bw = std::clamp<double>(bw, demod->getMinBandwidth(), demod->getMaxBandwidth());

        // Initialize
        demod->init(name, &config, ifChain.out, bw, stream.getSampleRate());

        return demod;
    }

    void selectDemodByID(DemodID id) {
        auto startTime = std::chrono::high_resolution_clock::now();
        demod::Demodulator* demod = instantiateDemod(id);
        if (!demod) {
            flog::error("Demodulator {0} not implemented", (int)id);
            return;
        }
        selectedDemodID = id;
        selectDemod(demod);

        // Save config
        config.acquire();
        config.conf[name]["selectedDemodId"] = id;
        config.release(true);
        auto endTime = std::chrono::high_resolution_clock::now();
        flog::warn("Demod switch took {0} us", (int64_t)((std::chrono::duration_cast<std::chrono::microseconds>(endTime - startTime)).count()));
    }

    void selectDemod(demod::Demodulator* demod) {
        // Stopcurrently selected demodulator and select new
        afChain.setInput(&dummyAudioStream, [=](dsp::stream<dsp::stereo_t>* out){ stream.setInput(out); });
        // ZeeSDR: the telemetry tick (probe thread, ifChain still running) reads selectedDemod and calls its telemetry()
        // only while holding telemetryMtx: the pointer is swapped under it, so once it is released no tick can still be
        // using the old demodulator, which is then stopped and deleted outside the lock (never join DSP threads under it)
        demod::Demodulator* oldDemod;
        {
            std::lock_guard<std::mutex> tlck(telemetryMtx);
            oldDemod = selectedDemod;
            selectedDemod = demod;
        }
        if (oldDemod) {
            oldDemod->stop();
            delete oldDemod;
        }

        // Give the demodulator the most recent audio SR
        selectedDemod->AFSampRateChanged(audioSampleRate);

        // Set the demodulator's input
        selectedDemod->setInput(ifChain.out);

        // Set AF chain's input
        afChain.setInput(selectedDemod->getOutput(), [=](dsp::stream<dsp::stereo_t>* out){ stream.setInput(out); });

        // Load config
        bandwidth = selectedDemod->getDefaultBandwidth();
        minBandwidth = selectedDemod->getMinBandwidth();
        maxBandwidth = selectedDemod->getMaxBandwidth();
        bandwidthLocked = selectedDemod->getBandwidthLocked();
        snapInterval = selectedDemod->getDefaultSnapInterval();
        deempAllowed = selectedDemod->getDeempAllowed();
        deempId = deempModes.valueId((DeemphasisMode)selectedDemod->getDefaultDeemphasisMode());
        squelchModeId = squelchModes.valueId(SQUELCH_MODE_OFF);
        squelchLevel = MIN_SQUELCH;
        ctcssToneId = ctcssTones.valueId(dsp::noise_reduction::CTCSS_TONE_67Hz);
        highPass = false;

        postProcEnabled = selectedDemod->getPostProcEnabled();
        FMIFNRAllowed = selectedDemod->getFMIFNRAllowed();
        FMIFNREnabled = false;
        fmIFPresetId = ifnrPresets.valueId(IFNR_PRESET_VOICE);
        nbAllowed = selectedDemod->getNBAllowed();
        squelchAllowed = selectedDemod->getSquelchAllowed();
        highPassAllowed = selectedDemod->getHighPassAllowed();
        nbEnabled = false;
        nbLevel = 0.0f;
        double ifSamplerate = selectedDemod->getIFSampleRate();
        config.acquire();
        if (config.conf[name][selectedDemod->getName()].contains("bandwidth")) {
            bandwidth = config.conf[name][selectedDemod->getName()]["bandwidth"];
            bandwidth = std::clamp<double>(bandwidth, minBandwidth, maxBandwidth);
        }
        if (config.conf[name][selectedDemod->getName()].contains("snapInterval")) {
            snapInterval = config.conf[name][selectedDemod->getName()]["snapInterval"];
        }

        if (config.conf[name][selectedDemod->getName()].contains("squelchMode")) {
            std::string squelchModeStr = config.conf[name][selectedDemod->getName()]["squelchMode"];
            if (squelchModes.keyExists(squelchModeStr)) {
                squelchModeId = squelchModes.keyId(squelchModeStr);
            }
        }
        // ZeeSDR: squelchEnabled + squelchMode (the kind) instead of one combo with "Off"; the kind is remembered
        // while the squelch is off ("squelchType")
        squelchType = SQUELCH_MODE_POWER;
        if (squelchModes[squelchModeId] != SQUELCH_MODE_OFF) {
            squelchType = squelchModes[squelchModeId];
        }
        else if (config.conf[name][selectedDemod->getName()].contains("squelchType")) {
            std::string typeStr = config.conf[name][selectedDemod->getName()]["squelchType"];
            if (squelchModes.keyExists(typeStr) && typeStr != "off") {
                squelchType = squelchModes.value(squelchModes.keyId(typeStr));
            }
        }
        if (config.conf[name][selectedDemod->getName()].contains("squelchLevel")) {
            squelchLevel = config.conf[name][selectedDemod->getName()]["squelchLevel"];
        }
        if (config.conf[name][selectedDemod->getName()].contains("ctcssTone")) {
            int ctcssToneX10 = config.conf[name][selectedDemod->getName()]["ctcssTone"];
            if (ctcssTones.keyExists(ctcssToneX10)) {
                ctcssToneId = ctcssTones.keyId(ctcssToneX10);
            }
        }
        if (config.conf[name][selectedDemod->getName()].contains("highPass")) {
            highPass = config.conf[name][selectedDemod->getName()]["highPass"];
        }
        if (config.conf[name][selectedDemod->getName()].contains("deempMode")) {
            if (!config.conf[name][selectedDemod->getName()]["deempMode"].is_string()) {
                config.conf[name][selectedDemod->getName()]["deempMode"] = deempModes.key(deempId);
            }

            std::string deempOpt = config.conf[name][selectedDemod->getName()]["deempMode"];
            if (deempModes.keyExists(deempOpt)) {
                deempId = deempModes.keyId(deempOpt);
            }
        }
        if (config.conf[name][selectedDemod->getName()].contains("FMIFNREnabled")) {
            FMIFNREnabled = config.conf[name][selectedDemod->getName()]["FMIFNREnabled"];
        }
        if (config.conf[name][selectedDemod->getName()].contains("fmifnrPreset")) {
            std::string presetOpt = config.conf[name][selectedDemod->getName()]["fmifnrPreset"];
            if (ifnrPresets.keyExists(presetOpt)) {
                fmIFPresetId = ifnrPresets.keyId(presetOpt);
            }
        }
        if (config.conf[name][selectedDemod->getName()].contains("noiseBlankerEnabled")) {
            nbEnabled = config.conf[name][selectedDemod->getName()]["noiseBlankerEnabled"];
        }
        if (config.conf[name][selectedDemod->getName()].contains("noiseBlankerLevel")) {
            nbLevel = config.conf[name][selectedDemod->getName()]["noiseBlankerLevel"];
        }
        // ZeeSDR: Reduce hiss & static, kept per mode like the other audio settings. Off unless the config says otherwise.
        nrAllowed = nrFamilyOf(selectedDemodID, nrFamily);
        nrLevel = zeesdr::nr::Level::Off;
        nrHiss = 0; nrBlank = 0; nrCutOn = false; nrCutHz = 4000; nrNotch = false;
        if (nrAllowed) {
            const json& c = config.conf[name][selectedDemod->getName()];
            auto num = [&](const char* k, int lo, int hi, int& dst) { if (c.contains(k) && c[k].is_number_integer()) { dst = std::clamp(c[k].get<int>(), lo, hi); } };
            auto flag = [&](const char* k, bool& dst) { if (c.contains(k) && c[k].is_boolean()) { dst = c[k].get<bool>(); } };
            num("hissReduction", 0, 100, nrHiss);
            num("staticBlanker", 0, 100, nrBlank);
            num("trebleCutHz", zeesdr::nr::kMinTrebleCutHz, zeesdr::nr::kMaxTrebleCutHz, nrCutHz);
            flag("trebleCutEnabled", nrCutOn);
            flag("autoNotch", nrNotch);
            if (nrFamily == zeesdr::nr::Family::Wfm || nrFamily == zeesdr::nr::Family::Nfm) { nrNotch = false; }
            zeesdr::nr::Level l;
            if (c.contains("noiseReduction") && c["noiseReduction"].is_string() &&
                zeesdr::nr::levelFromKey(c["noiseReduction"].get<std::string>(), l)) { nrLevel = l; }
        }
        config.release();

        // Configure VFO
        if (vfo) {
            vfo->setBandwidthLimits(minBandwidth, maxBandwidth, selectedDemod->getBandwidthLocked());
            vfo->setReference(selectedDemod->getVFOReference());
            vfo->setSnapInterval(snapInterval);
            vfo->setSampleRate(ifSamplerate, bandwidth);
        }

        // Configure bandwidth
        setBandwidth(bandwidth);

        // Configure noise blanker
        nb.setRate(500.0 / ifSamplerate);
        setNBLevel(nbLevel);
        setNBEnabled(nbAllowed && nbEnabled);

        // Configure FM IF Noise Reduction
        setIFNRPreset((selectedDemodID == RADIO_DEMOD_NFM) ? ifnrPresets[fmIFPresetId] : IFNR_PRESET_BROADCAST);
        setFMIFNREnabled(FMIFNRAllowed ? FMIFNREnabled : false);

        // Configure squelch
        setSquelchMode(squelchAllowed ? squelchModes[squelchModeId] : SQUELCH_MODE_OFF);
        setSquelchLevel(squelchLevel);
        setCTCSSTone(ctcssTones[ctcssToneId]);

        // Configure AF chain
        if (postProcEnabled) {
            // Configure resampler
            afChain.stop();
            double afsr = selectedDemod->getAFSampleRate();
            ctcss.setSamplerate(afsr);
            resamp.setInSamplerate(afsr);
            afChain.enableBlock(&resamp, [=](dsp::stream<dsp::stereo_t>* out){ stream.setInput(out); });
            setAudioSampleRate(audioSampleRate);

            // Configure the HPF
            setHighPass(highPass && highPassAllowed);

            // Configure deemphasis
            setDeemphasisMode(deempModes[deempId]);

            // ZeeSDR: Reduce hiss & static; a new mode starts the noise learning afresh
            applyNoiseReduction(true);
        }
        else {
            // Disable everything if post processing is disabled
            nrBlock.nr.setEnabled(false);
            nrInChain = false;
            afChain.disableAllBlocks([=](dsp::stream<dsp::stereo_t>* out){ stream.setInput(out); });
        }

        // Start new demodulator
        selectedDemod->start();
    }


    void setBandwidth(double bw) {
        bw = std::clamp<double>(bw, minBandwidth, maxBandwidth);
        bandwidth = bw;
        if (!selectedDemod) { return; }
        vfo->setBandwidth(bandwidth);
        selectedDemod->setBandwidth(bandwidth);

        config.acquire();
        config.conf[name][selectedDemod->getName()]["bandwidth"] = bandwidth;
        config.release(true);
    }

    void setAudioSampleRate(double sr) {
        audioSampleRate = sr;
        if (!selectedDemod) { return; }
        selectedDemod->AFSampRateChanged(audioSampleRate);
        if (!postProcEnabled && vfo) {
            // If postproc is disabled, IF SR = AF SR
            minBandwidth = selectedDemod->getMinBandwidth();
            maxBandwidth = selectedDemod->getMaxBandwidth();
            bandwidth = selectedDemod->getIFSampleRate();
            vfo->setBandwidthLimits(minBandwidth, maxBandwidth, selectedDemod->getBandwidthLocked());
            vfo->setSampleRate(selectedDemod->getIFSampleRate(), bandwidth);
            return;
        }

        afChain.stop();

        // Configure resampler
        resamp.setOutSamplerate(audioSampleRate);

        // Configure the HPF sample rate
        hpTaps = dsp::taps::highPass(300.0, 100.0, audioSampleRate);
        hpf.setTaps(hpTaps);

        // Configure deemphasis sample rate
        deemp.setSamplerate(audioSampleRate);

        // ZeeSDR: the noise reducer's filter (the chain is stopped, so the block is not running)
        nrBlock.nr.setSampleRate(audioSampleRate);

        afChain.start();
    }

    // ---- ZeeSDR: Reduce hiss & static -------------------------------------------------------------------------------
    // The audio-chain block is in the chain only while the level is not Off and some control has an effect (so Off is bit for
    // bit the old sound). radioMtx is held by every caller.

    static bool nrFamilyOf(int id, zeesdr::nr::Family& f) {
        switch (id) {
            case RADIO_DEMOD_WFM: f = zeesdr::nr::Family::Wfm; return true;
            case RADIO_DEMOD_NFM: f = zeesdr::nr::Family::Nfm; return true;
            case RADIO_DEMOD_AM:  f = zeesdr::nr::Family::Am;  return true;
            case RADIO_DEMOD_DSB:
            case RADIO_DEMOD_USB:
            case RADIO_DEMOD_LSB: f = zeesdr::nr::Family::Ssb; return true;
            default:              return false;  // CW and RAW: a steady tone or the raw signal is what you want
        }
    }

    zeesdr::nr::Settings nrSettingsNow() const {
        return zeesdr::nr::Settings{ nrHiss, nrBlank, nrCutOn ? nrCutHz : 0, nrNotch };
    }

    // Picking Light, Medium or Strong writes that level's values for this mode into the advanced controls (and shows them);
    // Custom keeps what they say; Off keeps them too (for the way back to Custom) but bypasses everything.
    void setNoiseReductionLevel(zeesdr::nr::Level l) {
        nrLevel = l;
        // Custom with every control at zero would do nothing until a slider moved (the "Custom does nothing" bug): it
        // starts from the Medium settings instead. Any other state (a level's values, earlier custom values) is kept.
        const bool seed = l == zeesdr::nr::Level::Custom && !nrSettingsNow().any();
        if (seed || l == zeesdr::nr::Level::Light || l == zeesdr::nr::Level::Medium || l == zeesdr::nr::Level::Strong) {
            const zeesdr::nr::Settings p = zeesdr::nr::profile(nrFamily, seed ? zeesdr::nr::Level::Medium : l);
            nrHiss = p.hissPercent;
            nrBlank = p.blankerPercent;
            nrCutOn = p.trebleCutHz > 0;
            if (p.trebleCutHz > 0) { nrCutHz = p.trebleCutHz; }
            nrNotch = p.autoNotch;
            publishValue("hissReduction", nrHiss);
            publishValue("staticBlanker", nrBlank);
            publishValue("trebleCutEnabled", nrCutOn);
            publishValue("trebleCutHz", nrCutHz);
            publishValue("autoNotch", nrNotch);
        }
        applyNoiseReduction(false);
    }

    // `fresh`: a new mode or source of audio, so the noise learning starts again.
    void applyNoiseReduction(bool fresh) {
        if (!selectedDemod || !postProcEnabled) { return; }
        const zeesdr::nr::Settings s = nrSettingsNow();
        const bool on = nrAllowed && nrLevel != zeesdr::nr::Level::Off && s.any();
        auto setInput = [=](dsp::stream<dsp::stereo_t>* out){ stream.setInput(out); };
        if (nrInChain && (fresh || !on)) {
            // Out of the chain (which stops the block) before its state is reset
            nrBlock.nr.setEnabled(false);
            afChain.disableBlock(&nrBlock, setInput);
            nrInChain = false;
        }
        nrBlock.nr.setSettings(s);
        if (on && !nrInChain) {
            nrBlock.nr.reset();
            nrBlock.nr.setEnabled(true);
            afChain.enableBlock(&nrBlock, setInput);
            nrInChain = true;
        }

        // Save config
        config.acquire();
        json& c = config.conf[name][selectedDemod->getName()];
        c["noiseReduction"] = zeesdr::nr::levelKey(nrLevel);
        c["hissReduction"] = nrHiss;
        c["staticBlanker"] = nrBlank;
        c["trebleCutEnabled"] = nrCutOn;
        c["trebleCutHz"] = nrCutHz;
        c["autoNotch"] = nrNotch;
        config.release(true);
    }

    void setHighPass(bool enabled) {
        // Update the state
        highPass = enabled;

        // Check if post-processing is enabled and that a demodulator is selected
        if (!postProcEnabled || !selectedDemod) { return; }

        // Set the state of the HPF in the AF chain
        afChain.setBlockEnabled(&hpf, enabled, [=](dsp::stream<dsp::stereo_t>* out){ stream.setInput(out); });

        // Save config
        config.acquire();
        config.conf[name][selectedDemod->getName()]["highPass"] = enabled;
        config.release(true);
    }

    void setDeemphasisMode(DeemphasisMode mode) {
        deempId = deempModes.valueId(mode);
        if (!postProcEnabled || !selectedDemod) { return; }
        bool deempEnabled = (mode != DEEMP_MODE_NONE);
        if (deempEnabled) { deemp.setTau(deempTaus[mode]); }
        afChain.setBlockEnabled(&deemp, deempEnabled, [=](dsp::stream<dsp::stereo_t>* out){ stream.setInput(out); });

        // Save config
        config.acquire();
        config.conf[name][selectedDemod->getName()]["deempMode"] = deempModes.key(deempId);
        config.release(true);
    }

    void setNBEnabled(bool enable) {
        nbEnabled = enable;
        if (!selectedDemod) { return; }
        ifChain.setBlockEnabled(&nb, nbEnabled, [=](dsp::stream<dsp::complex_t>* out){ selectedDemod->setInput(out); });

        // Save config
        config.acquire();
        config.conf[name][selectedDemod->getName()]["noiseBlankerEnabled"] = nbEnabled;
        config.release(true);
    }

    void setNBLevel(float level) {
        nbLevel = std::clamp<float>(level, MIN_NB, MAX_NB);
        nb.setLevel(nbLevel);
        if (!selectedDemod) { return; }

        // Save config
        config.acquire();
        config.conf[name][selectedDemod->getName()]["noiseBlankerLevel"] = nbLevel;
        config.release(true);
    }

    void setSquelchMode(SquelchMode mode) {
        squelchModeId = squelchModes.valueId(mode);
        tickSquelchMode.store(mode);  // ZeeSDR: what the telemetry tick reads
        if (!selectedDemod) { return; }

        // Disable all squelch blocks
        ifChain.disableBlock(&powerSquelch, [=](dsp::stream<dsp::complex_t>* out){ selectedDemod->setInput(out); });
        afChain.disableBlock(&ctcss, [=](dsp::stream<dsp::stereo_t>* out){ stream.setInput(out); });

        // Enable the block depending on the mode
        switch (mode) {
        case SQUELCH_MODE_OFF:
            break;

        case SQUELCH_MODE_POWER:
            // Enable the power squelch block
            ifChain.enableBlock(&powerSquelch, [=](dsp::stream<dsp::complex_t>* out){ selectedDemod->setInput(out); });
            break;

        case SQUELCH_MODE_SNR:
            // TODO
            break;

        case SQUELCH_MODE_CTCSS_MUTE:
            // Set the required tone and enable the CTCSS squelch block
            setRequiredTone(ctcssTones[ctcssToneId]);  // ZeeSDR: + tick mirror
            afChain.enableBlock(&ctcss, [=](dsp::stream<dsp::stereo_t>* out){ stream.setInput(out); });
            break;

        case SQUELCH_MODE_CTCSS_DECODE:
            // Set the required tone to none and enable the CTCSS squelch block
            setRequiredTone(dsp::noise_reduction::CTCSS_TONE_NONE);  // ZeeSDR: + tick mirror
            afChain.enableBlock(&ctcss, [=](dsp::stream<dsp::stereo_t>* out){ stream.setInput(out); });
            break;

        case SQUELCH_MODE_DCS_MUTE:
            // TODO
            break;

        case SQUELCH_MODE_DCS_DECODE:
            // TODO
            break;
        }

        // Save config
        config.acquire();
        config.conf[name][selectedDemod->getName()]["squelchMode"] = squelchModes.key(squelchModeId);
        config.release(true);
    }

    void setSquelchLevel(float level) {
        squelchLevel = std::clamp<float>(level, MIN_SQUELCH, MAX_SQUELCH);
        powerSquelch.setLevel(squelchLevel);
        if (!selectedDemod) { return; }

        // Save config
        config.acquire();
        config.conf[name][selectedDemod->getName()]["squelchLevel"] = squelchLevel;
        config.release(true);
    }

    void setCTCSSTone(dsp::noise_reduction::CTCSSTone tone) {
        // Check for an invalid value
        if (tone == dsp::noise_reduction::CTCSS_TONE_NONE) { return; }

        // If not in CTCSS mute mode, do nothing
        if (squelchModes[squelchModeId] != SQUELCH_MODE_CTCSS_MUTE) { return; }

        // Set the tone
        ctcssToneId = ctcssTones.valueId(tone);
        setRequiredTone(tone);  // ZeeSDR: + tick mirror
        if (!selectedDemod) { return; }

        // Save config
        config.acquire();
        config.conf[name][selectedDemod->getName()]["ctcssTone"] = ctcssTones.key(ctcssToneId);
        config.release(true);
    }

    void setFMIFNREnabled(bool enabled) {
        FMIFNREnabled = enabled;
        if (!selectedDemod) { return; }
        ifChain.setBlockEnabled(&fmnr, FMIFNREnabled, [=](dsp::stream<dsp::complex_t>* out){ selectedDemod->setInput(out); });

        // Save config
        config.acquire();
        config.conf[name][selectedDemod->getName()]["FMIFNREnabled"] = FMIFNREnabled;
        config.release(true);
    }

    void setIFNRPreset(IFNRPreset preset) {
        // Don't save if in broadcast mode
        if (preset == IFNR_PRESET_BROADCAST) {
            if (!selectedDemod) { return; }
            fmnr.setBins(ifnrTaps[preset]);
            return;
        }

        fmIFPresetId = ifnrPresets.valueId(preset);
        if (!selectedDemod) { return; }
        fmnr.setBins(ifnrTaps[preset]);

        // Save config
        config.acquire();
        config.conf[name][selectedDemod->getName()]["fmifnrPreset"] = ifnrPresets.key(fmIFPresetId);
        config.release(true);
    }

    static void sampleRateChangeHandler(float sampleRate, void* ctx) {
        RadioModule* _this = (RadioModule*)ctx;
        std::lock_guard<std::recursive_mutex> lck(_this->radioMtx);  // ZeeSDR
        InternalUpdate iu(_this);
        _this->setAudioSampleRate(sampleRate);
        // ZeeSDR: RAW's bandwidth follows the audio sample rate
        _this->publishValue("bandwidth", (int64_t)std::llround(_this->bandwidth));
    }

    static void ifChainOutputChangeHandler(dsp::stream<dsp::complex_t>* output, void* ctx) {
        RadioModule* _this = (RadioModule*)ctx;
        if (!_this->selectedDemod) { return; }
        _this->selectedDemod->setInput(output);
    }

    static void moduleInterfaceHandler(int code, void* in, void* out, void* ctx) {
        RadioModule* _this = (RadioModule*)ctx;
        std::lock_guard<std::recursive_mutex> lck(_this->radioMtx);  // ZeeSDR
        InternalUpdate iu(_this);

        // If no demod is selected, reject the command
        if (!_this->selectedDemod) { return; }

        // Execute commands
        if (code == RADIO_IFACE_CMD_GET_MODE && out) {
            int* _out = (int*)out;
            *_out = _this->selectedDemodID;
        }
        else if (code == RADIO_IFACE_CMD_SET_MODE && in && _this->enabled) {
            int* _in = (int*)in;
            _this->selectDemodByID((DemodID)*_in);
        }
        else if (code == RADIO_IFACE_CMD_GET_BANDWIDTH && out) {
            float* _out = (float*)out;
            *_out = _this->bandwidth;
        }
        else if (code == RADIO_IFACE_CMD_SET_BANDWIDTH && in && _this->enabled) {
            float* _in = (float*)in;
            if (_this->bandwidthLocked) { return; }
            _this->setBandwidth(*_in);
        }
        else if (code == RADIO_IFACE_CMD_GET_SQUELCH_MODE && out) {
            SquelchMode* _out = (SquelchMode*)out;
            *_out = _this->squelchModes[_this->squelchModeId];
        }
        else if (code == RADIO_IFACE_CMD_SET_SQUELCH_MODE && in && _this->enabled) {
            SquelchMode* _in = (SquelchMode*)in;
            _this->setSquelchMode(*_in);
            if (*_in != SQUELCH_MODE_OFF) { _this->squelchType = *_in; }  // ZeeSDR
        }
        else if (code == RADIO_IFACE_CMD_GET_SQUELCH_LEVEL && out) {
            float* _out = (float*)out;
            *_out = _this->squelchLevel;
        }
        else if (code == RADIO_IFACE_CMD_SET_SQUELCH_LEVEL && in && _this->enabled) {
            float* _in = (float*)in;
            _this->setSquelchLevel(*_in);
        }
        else if (code == RADIO_IFACE_CMD_GET_CTCSS_TONE && out) {
            dsp::noise_reduction::CTCSSTone* _out = (dsp::noise_reduction::CTCSSTone*)out;
            *_out = _this->ctcssTones[_this->ctcssToneId];
        }
        else if (code == RADIO_IFACE_CMD_SET_CTCSS_TONE && in && _this->enabled) {
            dsp::noise_reduction::CTCSSTone* _in = (dsp::noise_reduction::CTCSSTone*)in;
            _this->setCTCSSTone(*_in);
        }
        else if (code == RADIO_IFACE_CMD_GET_HIGHPASS && out) {
            bool* _out = (bool*)out;
            *_out = _this->highPass;
        }
        else if (code == RADIO_IFACE_CMD_SET_HIGHPASS && in && _this->enabled) {
            bool* _in = (bool*)in;
            _this->setHighPass(*_in);
        }
        else {
            return;
        }

        // ZeeSDR: other modules (scanner, frequency manager, rigctl) change settings through this interface
        _this->publishValues();

        // Success
        return;
    }

    // Handlers
    // ZeeSDR: onUserChangedBandwidthHandler (waterfall event) replaced by the zeesdr::vfos() subscription
    EventHandler<float> srChangeHandler;
    EventHandler<dsp::stream<dsp::complex_t>*> ifChainOutputChanged;
    EventHandler<dsp::stream<dsp::stereo_t>*> afChainOutputChanged;

    VFOManager::VFO* vfo = NULL;

    // IF chain
    dsp::chain<dsp::complex_t> ifChain;
    dsp::noise_reduction::NoiseBlanker nb;
    dsp::noise_reduction::FMIF fmnr;
    dsp::noise_reduction::PowerSquelch powerSquelch;

    // Audio chain
    dsp::stream<dsp::stereo_t> dummyAudioStream;
    dsp::chain<dsp::stereo_t> afChain;
    dsp::noise_reduction::CTCSSSquelch ctcss;
    dsp::multirate::RationalResampler<dsp::stereo_t> resamp;
    dsp::tap<float> hpTaps;
    dsp::filter::FIR<dsp::stereo_t, float> hpf;
    dsp::filter::Deemphasis<dsp::stereo_t> deemp;
    NoiseReductionBlock nrBlock;  // ZeeSDR: Reduce hiss & static

    SinkManager::Stream stream;

    // ZeeSDR: Reduce hiss & static (radioMtx)
    bool nrAllowed = false;     // the current mode has it (not CW or RAW)
    bool nrInChain = false;     // the block is in the audio chain
    zeesdr::nr::Family nrFamily = zeesdr::nr::Family::Wfm;
    zeesdr::nr::Level nrLevel = zeesdr::nr::Level::Off;
    int nrHiss = 0, nrBlank = 0, nrCutHz = 4000;
    bool nrCutOn = false, nrNotch = false;
    uint32_t tickClicks = 0;    // telemetry tick only: the removed-clicks counter at the last tick
    std::chrono::steady_clock::time_point tickClicksAt{};

    demod::Demodulator* selectedDemod = NULL;

    OptionList<std::string, DeemphasisMode> deempModes;
    OptionList<std::string, IFNRPreset> ifnrPresets;
    OptionList<std::string, SquelchMode> squelchModes;
    OptionList<int, dsp::noise_reduction::CTCSSTone> ctcssTones;

    double audioSampleRate = 48000.0;
    float minBandwidth;
    float maxBandwidth;
    float bandwidth;
    bool bandwidthLocked;
    int snapInterval;
    int selectedDemodID = 1;
    bool postProcEnabled;

    int squelchModeId = 0;
    float squelchLevel;
    int ctcssToneId = 0;
    bool squelchAllowed = false;
    SquelchMode squelchType = SQUELCH_MODE_POWER;  // ZeeSDR: kind of squelch used when squelchEnabled

    bool highPass = false;
    bool highPassAllowed = false;

    int deempId = 0;
    bool deempAllowed;

    bool FMIFNRAllowed;
    bool FMIFNREnabled = false;
    int fmIFPresetId;

    bool notchEnabled = false;
    float notchPos = 0;
    float notchWidth = 500;

    bool nbAllowed;
    bool nbEnabled = false;
    float nbLevel = 10.0f;

    const double MIN_NB = 1.0;
    const double MAX_NB = 10.0;
    const double MIN_SQUELCH = -100.0;
    const double MAX_SQUELCH = 0.0;

    bool enabled = true;

    // ZeeSDR
    std::recursive_mutex radioMtx;
    int internalUpdates = 0;  // > 0 while radio code itself changes the VFO (guarded by radioMtx)
    std::shared_ptr<CallbackGuard> cbGuard;
    uint64_t vfoSub = 0, valueSub = 0;
    // Telemetry tick (see telemetryTick): the probe, the lock it try-locks, and the state it reads
    SquelchProbe squelchProbe;
    std::mutex telemetryMtx;  // guards the selectedDemod pointer swap against the tick (never radioMtx)
    std::atomic<SquelchMode> tickSquelchMode{ SQUELCH_MODE_OFF };  // mirrors squelchModes[squelchModeId]
    std::atomic<dsp::noise_reduction::CTCSSTone> tickRequiredTone{ dsp::noise_reduction::CTCSS_TONE_ANY };  // = ctcss.rtone
    std::atomic<double> tickOffsetHz{ NAN };  // the VFO's offset, cached by onVfoChanged for the retune check
    rds::RetuneWatch retuneWatch;             // used by publishTelemetry only (telemetryMtx)
    bool testHookRegistered = false;          // the Debug-build "_test" method (registerTestHook)
    std::chrono::steady_clock::time_point lastTick{};               // probe thread only
};
