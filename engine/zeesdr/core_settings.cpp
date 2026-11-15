// SPDX-License-Identifier: GPL-3.0-or-later
#include <zeesdr/core_settings.h>

#include <map>
#include <mutex>
#include <vector>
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

std::vector<SettingDescriptor> buildDescriptors(const std::map<std::string, StreamApply>& streams) {
    std::vector<SettingDescriptor> descs;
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

}  // namespace zeesdr::core_settings
