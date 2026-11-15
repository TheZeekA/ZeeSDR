// SPDX-License-Identifier: GPL-3.0-or-later
#include <zeesdr/core_settings.h>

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

struct State {
    std::recursive_mutex mtx;         // guards streams; taken by onSet
    std::recursive_mutex publishMtx;  // serialises registry publications; guards registered
    std::map<std::string, StreamApply> streams;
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

std::vector<SettingDescriptor> buildDescriptors(const std::map<std::string, StreamApply>& streams) {
    std::vector<SettingDescriptor> descs;
    appendFftDescriptors(descs);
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
        vol.related = {kPrefix + name + kMuted};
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
        mute.related = {kPrefix + name + kVolume};
        descs.push_back(std::move(mute));
    }
    return descs;
}

// Registry change handler for owner "core".
bool onSet(const std::string& key, const nlohmann::json& value) {
    if (key.rfind("fft.", 0) == 0) return onFftSet(key, value);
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
// re-enter addStream/removeStream on the same thread.
void publishSchema(State& s) {
    std::lock_guard<std::recursive_mutex> pub(s.publishMtx);
    std::vector<SettingDescriptor> descs;
    {
        std::lock_guard<std::recursive_mutex> lk(s.mtx);
        descs = buildDescriptors(s.streams);
    }
    if (!s.registered) {
        s.registered = true;
        settings().registerOwner(kOwner, std::move(descs), onSet);
    }
    else {
        settings().replaceDescriptors(kOwner, std::move(descs));
    }
}

}  // namespace

void addStream(const std::string& stream, float volume, bool muted, StreamApply apply) {
    State& s = state();
    {
        std::lock_guard<std::recursive_mutex> lk(s.mtx);
        s.streams[stream] = std::move(apply);
    }
    publishSchema(s);
    streamChanged(stream, volume, muted);
}

void removeStream(const std::string& stream) {
    State& s = state();
    {
        std::lock_guard<std::recursive_mutex> lk(s.mtx);
        if (s.streams.erase(stream) == 0) return;
    }
    publishSchema(s);
}

void streamChanged(const std::string& stream, float volume, bool muted) {
    settings().setFromModule(kOwner, kPrefix + stream + kVolume, static_cast<double>(volume));
    settings().setFromModule(kOwner, kPrefix + stream + kMuted, muted);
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

}  // namespace zeesdr::core_settings
