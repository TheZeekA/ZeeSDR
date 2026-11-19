// SPDX-License-Identifier: GPL-3.0-or-later
#include <zeesdr/core_settings.h>

#include <algorithm>
#include <atomic>
#include <iterator>
#include <map>
#include <mutex>
#include <vector>
#include <core.h>
#include <zeesdr/engine.h>
#include <zeesdr/settings/registry.h>

namespace zeesdr::core_settings {

namespace {

const std::string kPrefix = "stream.";
const std::string kVolume = ".volume";
const std::string kMuted = ".muted";
const std::string kSink = ".sink";

struct State {
    std::recursive_mutex mtx;         // guards streams; taken by onSet
    std::recursive_mutex publishMtx;  // serialises registry publications; guards registered
    std::map<std::string, StreamApply> streams;
    std::vector<std::string> providers{"None"};  // sink providers, registration order
    bool registered = false;
};

State& state() {
    static State s;
    return s;
}

bool endsWith(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// ---- Spectrum (FFT) settings ----
const char* const kFftSize = "fft.size";
const char* const kFftRate = "fft.rate";
const char* const kFftWindow = "fft.window";
const char* const kWindowNames[] = {"rectangular", "blackman", "nuttall"};  // index = config "fftWindow"

void appendFftDescriptors(std::vector<SettingDescriptor>& descs) {
    SettingDescriptor size;
    size.key = kFftSize;
    size.group = "Spectrum";
    size.label = "FFT size";
    size.unit = "bins";
    size.type = SettingType::Enum;
    for (int s = 1024; s <= 524288; s *= 2) {
        std::string v = std::to_string(s);
        size.options.push_back({v, v, ""});
    }
    size.options.front().help = "Coarse detail, lightest on the computer";
    size.options.back().help = "Finest detail, heaviest on the computer";
    size.defaultValue = "65536";
    size.tier = Tier::Advanced;
    size.help = {"How finely the spectrum and waterfall are divided into frequency slices",
                 "The spectrum is computed with an FFT that splits the received bandwidth into this many slices "
                 "(bins). Each bin is the sample rate divided by the FFT size wide.",
                 "Larger sizes show narrower signals as separate lines but update more slowly and use more CPU; "
                 "smaller sizes are smoother and lighter but blur close signals together.",
                 "Raise it to pick out narrow signals close together; lower it if the display stutters or the "
                 "computer struggles."};
    size.related = {kFftRate, kFftWindow};
    descs.push_back(std::move(size));

    SettingDescriptor rate;
    rate.key = kFftRate;
    rate.group = "Spectrum";
    rate.label = "Spectrum update rate";
    rate.unit = "fps";
    rate.type = SettingType::Float;
    rate.min = 1;
    rate.max = 200;
    rate.step = 1;
    rate.defaultValue = 20.0;
    rate.tier = Tier::Advanced;
    rate.help = {"How many times per second the spectrum and waterfall refresh",
                 "Each refresh computes one new spectrum line from the incoming signal.",
                 "Higher rates make the waterfall scroll faster and react quicker, at the cost of more CPU.",
                 "Lower it on a slow computer or to make the waterfall scroll slower; raise it to catch short bursts."};
    rate.related = {kFftSize};
    descs.push_back(std::move(rate));

    SettingDescriptor window;
    window.key = kFftWindow;
    window.group = "Spectrum";
    window.label = "FFT window";
    window.type = SettingType::Enum;
    window.options = {{"rectangular", "Rectangular", "Sharpest peaks, but strong signals leak into their neighbours"},
                      {"blackman", "Blackman", "Good balance between sharpness and leakage"},
                      {"nuttall", "Nuttall", "Least leakage around strong signals (default)"}};
    window.defaultValue = "nuttall";
    window.tier = Tier::Advanced;
    window.help = {"Shaping applied to the signal before the spectrum is computed",
                   "A window function reduces 'leakage', where a strong signal smears into nearby frequencies "
                   "on the display.",
                   "It changes how sharp peaks look and how much a strong signal hides weak ones next to it; it does "
                   "not change what you hear.",
                   "Leave it on Nuttall unless you have a specific reason; try Rectangular to see peaks as narrow as "
                   "possible."};
    window.related = {kFftSize};
    descs.push_back(std::move(window));
}

// ---- IQ front end (SDR++'s source menu) ----
const char* const kIqDcBlock = "iq.dcBlock";
const char* const kIqInvert = "iq.invert";
const char* const kIqDecimation = "iq.decimation";
const int kDecimations[] = {1, 2, 4, 8, 16, 32, 64};  // upstream sourcemenu's list

void appendIqDescriptors(std::vector<SettingDescriptor>& descs) {
    SettingDescriptor dc;
    dc.key = kIqDcBlock;
    dc.group = "Source";
    dc.label = "Remove the centre spike";
    dc.type = SettingType::Bool;
    dc.defaultValue = false;
    dc.tier = Tier::Advanced;
    dc.help = {"Hide the steady spike many receivers show in the middle of the band",
               "Many receivers, RTL-SDR sticks among them, add a small constant offset to the signal. It shows up as "
               "a sharp line exactly in the middle of the spectrum that is not a real station. This setting filters "
               "that offset out. It is the setting SDR++ calls \"IQ correction\".",
               "When on, the spike in the middle of the spectrum disappears. A real signal sitting exactly on the "
               "centre frequency is weakened too.",
               "Turn it on if a line in the very middle of the waterfall gets in the way. Leave it off for recordings "
               "or if you listen to a signal right at the centre."};
    descs.push_back(std::move(dc));

    SettingDescriptor inv;
    inv.key = kIqInvert;
    inv.group = "Source";
    inv.label = "Swap I and Q (mirror the spectrum)";
    inv.type = SettingType::Bool;
    inv.defaultValue = false;
    inv.tier = Tier::Advanced;
    inv.help = {"Flip the spectrum left to right",
                "The receiver delivers the signal as two parts, called I and Q. If a device or recording has them "
                "the wrong way round, every station appears on the mirror side of the centre frequency.",
                "When on, the spectrum is mirrored around its centre: a station shown above the centre moves the "
                "same distance below it, and upper and lower sideband swap.",
                "Turn it on only if stations show up at the wrong frequencies, mirrored around the centre (for "
                "example a recording made with I and Q swapped). Leave it off otherwise."};
    descs.push_back(std::move(inv));

    SettingDescriptor dec;
    dec.key = kIqDecimation;
    dec.group = "Source";
    dec.label = "Decimation";
    dec.type = SettingType::Enum;
    for (int d : kDecimations) {
        const std::string v = std::to_string(d);
        if (d == 1) {
            dec.options.push_back({v, "Off", "The full width the source delivers, the most CPU load (default)"});
        }
        else {
            dec.options.push_back({v, v + "×", "Shows 1/" + v + " of the full width. Each step halves the visible "
                                                 "width and lowers the CPU load"});
        }
    }
    dec.defaultValue = "1";
    dec.tier = Tier::Advanced;
    dec.help = {"Narrow the band you see, to lower the CPU load and see more detail",
                "Decimation keeps only the middle part of the band the source delivers and lowers the sample rate to "
                "match. 2× keeps half of it, 4× a quarter, and so on.",
                "Each step halves the visible width and lowers the CPU load. The spectrum shows finer detail with "
                "the same FFT size. Markers that fall outside the narrower band are moved back inside it.",
                "Use it when the computer struggles with a high sample rate, or to look closely at a narrow part of "
                "the band. Leave it Off to see everything the source receives."};
    dec.related = {kFftSize};
    descs.push_back(std::move(dec));
}

// ---- Tuning mode ----
const char* const kTuningMode = "tuning.mode";
std::atomic<TuningMode> currentTuningMode{TuningMode::Normal};

const char* tuningModeName(TuningMode m) { return m == TuningMode::Center ? "center" : "normal"; }

void appendTuningDescriptors(std::vector<SettingDescriptor>& descs) {
    SettingDescriptor mode;
    mode.key = kTuningMode;
    mode.group = "Tuning";
    mode.label = "Tuning mode";
    mode.type = SettingType::Enum;
    mode.options = {{"normal", "Normal", "The marker moves across the band; the band follows only at its edges (default)"},
                    {"center", "Center", "The band is recentred on every frequency you tune to"}};
    mode.defaultValue = "normal";
    mode.tier = Tier::Advanced;
    mode.help = {"What moves when you click or type a frequency: the tuning marker, or the whole band",
                 "The receiver shows a band of frequencies around a centre. Tuning puts the selected marker (VFO) on "
                 "the frequency you chose.",
                 "Normal moves only the marker while the frequency is inside the band, and retunes the centre when it "
                 "is not. Center always retunes so the chosen frequency sits in the middle of the band.",
                 "Leave it on Normal. Choose Center if you prefer the waterfall to stay centred on what you listen to. "
                 "Recordings cannot be retuned: there the marker always moves."};
    descs.push_back(std::move(mode));
}

// ---- UI tier ----
const char* const kUiTier = "ui.tier";

void appendUiDescriptors(std::vector<SettingDescriptor>& descs) {
    SettingDescriptor tier;
    tier.key = kUiTier;
    tier.group = "Interface";
    tier.label = "Settings shown";
    tier.type = SettingType::Enum;
    tier.options = {{"simple", "Simple", "Only the settings most people need (default)"},
                    {"advanced", "Advanced", "Every setting, including the ones for experienced users"}};
    tier.defaultValue = "simple";
    tier.tier = Tier::Simple;
    tier.help = {"Show only the essential settings, or all of them",
                 "Every setting is marked as simple or advanced. Simple covers what you need to listen to a station: "
                 "the source, frequency, mode, volume and a few more. Advanced adds the fine-tuning controls of the "
                 "receiver, the display and the decoders.",
                 "Advanced shows more settings and more choices in each panel. Nothing about reception changes: "
                 "hidden settings keep their values either way.",
                 "Stay on Simple while you are getting started. Switch to Advanced when you want to adjust something "
                 "Simple does not show; you can switch back at any time."};
    descs.push_back(std::move(tier));
}

void persist(const char* configKey, const nlohmann::json& v) {
    ::core::configManager.acquire();
    ::core::configManager.conf[configKey] = v;
    ::core::configManager.release(true);
}

// Handler for the fft.* keys (values are already validated against the descriptors).
bool onFftSet(const std::string& key, const nlohmann::json& value) {
    if (key == kFftSize) {
        int size = std::stoi(value.get<std::string>());
        if (Engine::setFFTSize(size) != Engine::OK) return false;
        persist("fftSize", size);
        return true;
    }
    if (key == kFftRate) {
        double rate = value.get<double>();
        if (Engine::setFFTRate(rate) != Engine::OK) return false;
        persist("fftRate", rate);
        return true;
    }
    if (key == kFftWindow) {
        const std::string name = value.get<std::string>();
        for (int i = 0; i < 3; i++) {
            if (name != kWindowNames[i]) continue;
            if (Engine::setFFTWindow(i) != Engine::OK) return false;
            persist("fftWindow", i);
            return true;
        }
    }
    return false;
}

// Handler for the iq.* keys (values are already validated against the descriptors).
bool onIqSet(const std::string& key, const nlohmann::json& value) {
    if (key == kIqDcBlock) {
        const bool on = value.get<bool>();
        if (Engine::setIqDcBlocking(on) != Engine::OK) return false;
        persist("iqCorrection", on);
        return true;
    }
    if (key == kIqInvert) {
        const bool on = value.get<bool>();
        if (Engine::setIqInvert(on) != Engine::OK) return false;
        persist("invertIQ", on);
        return true;
    }
    if (key == kIqDecimation) {
        const int ratio = std::stoi(value.get<std::string>());
        if (Engine::setDecimation(ratio) != Engine::OK) return false;
        persist("decimation", ratio);
        return true;
    }
    return false;
}

// Upstream's default config sends streams to "Audio"; loadStreamConfig falls back to the first provider ("None").
std::string defaultProvider(const std::vector<std::string>& providers) {
    if (std::find(providers.begin(), providers.end(), "Audio") != providers.end()) return "Audio";
    return providers.empty() ? std::string("None") : providers.front();
}

std::vector<SettingDescriptor> buildDescriptors(const std::map<std::string, StreamApply>& streams,
                                                const std::vector<std::string>& providers) {
    std::vector<SettingDescriptor> descs;
    appendFftDescriptors(descs);
    appendIqDescriptors(descs);
    appendTuningDescriptors(descs);
    appendUiDescriptors(descs);
    for (const auto& [name, apply] : streams) {
        SettingDescriptor vol;
        vol.key = kPrefix + name + kVolume;
        vol.group = "Audio";
        vol.label = name + " volume";
        vol.type = SettingType::Float;
        vol.min = 0;
        vol.max = 1;
        vol.step = 0.01;
        vol.defaultValue = 1.0;
        vol.tier = Tier::Simple;
        vol.help = {"How loud this audio stream plays",
                    "Scales the audio of this stream before it reaches the selected audio output.",
                    "0 is silent, 1 is full level. It does not change what is received, only how loud it sounds.",
                    "Turn it down if the audio is too loud or distorts; turn it up if it is too quiet."};
        vol.related = {kPrefix + name + kMuted, kPrefix + name + kSink};
        descs.push_back(std::move(vol));

        SettingDescriptor mute;
        mute.key = kPrefix + name + kMuted;
        mute.group = "Audio";
        mute.label = name + " muted";
        mute.type = SettingType::Bool;
        mute.defaultValue = false;
        mute.tier = Tier::Simple;
        mute.help = {"Silence this audio stream",
                     "Mutes the stream's audio without changing its volume setting.",
                     "When on, nothing from this stream is played; reception keeps running.",
                     "Use it to quickly silence a station without losing your volume level."};
        mute.related = {kPrefix + name + kVolume, kPrefix + name + kSink};
        descs.push_back(std::move(mute));

        SettingDescriptor sink;
        sink.key = kPrefix + name + kSink;
        sink.group = "Audio";
        sink.label = name + " output";
        sink.type = SettingType::Enum;
        for (const auto& p : providers) {
            std::string help;
            if (p == "None") help = "Discard the audio (nothing is played)";
            else if (p == "Audio") help = "Play through the computer's speakers or headphones";
            sink.options.push_back({p, p, help});
        }
        sink.defaultValue = defaultProvider(providers);
        sink.tier = Tier::Simple;
        sink.help = {"Where this audio goes: your speakers, or another program.",
                     "Each audio stream is sent to one output. The list shows every output that is available "
                     "right now; modules can add more (for example a network or virtual audio cable output).",
                     "The stream's sound switches to the chosen output straight away. 'None' keeps receiving "
                     "but plays nothing.",
                     "Change it when you want to hear this stream on a different device, or feed it to another "
                     "program such as a decoder. Leave it on your speakers otherwise."};
        sink.related = {kPrefix + name + kVolume, kPrefix + name + kMuted};
        descs.push_back(std::move(sink));
    }
    return descs;
}

// Registry change handler for owner "core".
bool onSet(const std::string& key, nlohmann::json& value) {
    if (key.rfind("fft.", 0) == 0) return onFftSet(key, value);
    if (key.rfind("iq.", 0) == 0) return onIqSet(key, value);
    if (key == kUiTier) {  // "simple" or "advanced" (validated against the options)
        // Applied before the registry stores the value, like the other core handlers. Safe: after a handler returns
        // true, set() can only fail to store if the owner was unregistered meanwhile (UnknownOwner) or a coerced
        // value no longer validates; this handler does not coerce and owner "core" is never unregistered (it lives
        // for the whole process), so config "uiTier", "@tier" and the stored value cannot diverge.
        persist("uiTier", value);
        settings().setContext("@tier", value);  // delivered after this set's SETTING_CHANGED (registry.h)
        return true;
    }
    if (key == kTuningMode) {  // value is "normal" or "center" (validated against the options)
        const TuningMode m = value.get<std::string>() == "center" ? TuningMode::Center : TuningMode::Normal;
        currentTuningMode.store(m);
        persist("centerTuning", m == TuningMode::Center);
        return true;
    }
    if (key.rfind(kPrefix, 0) != 0) return false;
    std::string field;
    std::string name;
    if (endsWith(key, kVolume)) {
        field = "volume";
        name = key.substr(kPrefix.size(), key.size() - kPrefix.size() - kVolume.size());
    }
    else if (endsWith(key, kMuted)) {
        field = "muted";
        name = key.substr(kPrefix.size(), key.size() - kPrefix.size() - kMuted.size());
    }
    else if (endsWith(key, kSink)) {
        field = "sink";
        name = key.substr(kPrefix.size(), key.size() - kPrefix.size() - kSink.size());
    }
    else {
        return false;
    }
    StreamApply apply;
    {
        std::lock_guard<std::recursive_mutex> lk(state().mtx);
        auto it = state().streams.find(name);
        if (it == state().streams.end()) return false;
        apply = it->second;
    }
    return apply ? apply(field, value) : false;
}

// Publishes the current schema. Descriptors are built under s.mtx (which onSet also takes), but the registry is
// called after releasing it, so onSchemaChanged never fires under s.mtx. publishMtx serialises publications so a
// later schema cannot be overtaken by an earlier one; it is recursive so an onSchemaChanged subscriber may
// re-enter addStream/removeStream on the same thread. `values`: actual values of keys this publication adds (see
// SettingsRegistry::replaceDescriptors).
void publishSchema(State& s, const std::map<std::string, nlohmann::json>& values = {}) {
    std::lock_guard<std::recursive_mutex> pub(s.publishMtx);
    std::vector<SettingDescriptor> descs;
    {
        std::lock_guard<std::recursive_mutex> lk(s.mtx);
        descs = buildDescriptors(s.streams, s.providers);
    }
    if (!s.registered) {
        // Refused only if something else took the name "core" (the registry logs it); retried at the next publication
        s.registered = settings().registerOwner(kOwner, std::move(descs), onSet);
    }
    else {
        settings().replaceDescriptors(kOwner, std::move(descs), values);
    }
}

}  // namespace

void addStream(const std::string& stream, float volume, bool muted, const std::string& sink, StreamApply apply) {
    State& s = state();
    {
        std::lock_guard<std::recursive_mutex> lk(s.mtx);
        s.streams[stream] = std::move(apply);
    }
    // The stream's keys enter the schema with its real values, not the descriptor defaults (a recreated stream
    // would otherwise show volume 1.0 until streamChanged below). streamChanged still follows: it is what announces
    // the values (SETTING_CHANGED) and covers a first publication that registers the owner.
    publishSchema(s, {{kPrefix + stream + kVolume, static_cast<double>(volume)},
                      {kPrefix + stream + kMuted, muted},
                      {kPrefix + stream + kSink, sink}});
    streamChanged(stream, volume, muted, sink);
}

void removeStream(const std::string& stream) {
    State& s = state();
    {
        std::lock_guard<std::recursive_mutex> lk(s.mtx);
        if (s.streams.erase(stream) == 0) return;
    }
    publishSchema(s);
}

void streamChanged(const std::string& stream, float volume, bool muted, const std::string& sink) {
    settings().setFromModule(kOwner, kPrefix + stream + kVolume, static_cast<double>(volume));
    settings().setFromModule(kOwner, kPrefix + stream + kMuted, muted);
    settings().setFromModule(kOwner, kPrefix + stream + kSink, sink);
}

void setSinkProviders(const std::vector<std::string>& providers) {
    State& s = state();
    {
        std::lock_guard<std::recursive_mutex> lk(s.mtx);
        s.providers = providers;
    }
    std::lock_guard<std::recursive_mutex> pub(s.publishMtx);
    if (s.registered) publishSchema(s);
}

void fftChanged(int size, double rate, int window) {
    State& s = state();
    {
        std::lock_guard<std::recursive_mutex> pub(s.publishMtx);
        if (!s.registered) publishSchema(s);
    }
    settings().setFromModule(kOwner, kFftSize, std::to_string(size));
    settings().setFromModule(kOwner, kFftRate, rate);
    settings().setFromModule(kOwner, kFftWindow, kWindowNames[window < 0 ? 0 : window > 2 ? 2 : window]);
}

void iqChanged(bool dcBlock, bool invert, int decimation) {
    State& s = state();
    {
        std::lock_guard<std::recursive_mutex> pub(s.publishMtx);
        if (!s.registered) publishSchema(s);
    }
    const bool known = std::find(std::begin(kDecimations), std::end(kDecimations), decimation) != std::end(kDecimations);
    settings().setFromModule(kOwner, kIqDcBlock, dcBlock);
    settings().setFromModule(kOwner, kIqInvert, invert);
    settings().setFromModule(kOwner, kIqDecimation, std::to_string(known ? decimation : 1));
}

TuningMode tuningMode() { return currentTuningMode.load(); }

void tuningModeChanged(TuningMode mode) {
    State& s = state();
    {
        std::lock_guard<std::recursive_mutex> pub(s.publishMtx);
        if (!s.registered) publishSchema(s);
    }
    currentTuningMode.store(mode);
    settings().setFromModule(kOwner, kTuningMode, tuningModeName(mode));
}

void uiTierChanged(const std::string& tier) {
    State& s = state();
    {
        std::lock_guard<std::recursive_mutex> pub(s.publishMtx);
        if (!s.registered) publishSchema(s);
    }
    const std::string valid = tier == "advanced" ? "advanced" : "simple";
    settings().setFromModule(kOwner, kUiTier, valid);
    settings().setContext("@tier", valid);
}

}  // namespace zeesdr::core_settings
