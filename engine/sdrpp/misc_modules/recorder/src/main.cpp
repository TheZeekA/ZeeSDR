// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR: SDR++'s recorder ported to the headless engine (Phase 3a Task 9). The ImGui menu, folder picker and meter go;
// the settings are descriptors (owner = the instance name, bundled instance "Recorder"). Audio records a radio's stream,
// baseband the IQ at the effective rate (after decimation), both as int16 or float32 WAV (ruling I4) through
// wav_file.h, which creates files from UTF-8 paths and never overwrites (ruling I2) and has its sizes rewritten every
// 2 s (ruling I1). The folder is created only at Start and must be a local drive path (ruling I3; "" = the default
// "%USERPROFILE%\ZeeSDR Recordings"). Automatic stops (disk almost full, write failure, source stopped) run as engine
// tasks (ruling B1); the monitor thread only posts them. A part rolls over before the WAV size limit and when the sample
// rate changes. Upstream's module interface (modComManager) and RF64 container are not ported. See
// docs/module-porting.md and docs/upstream-sync.md.
//
// Ruling (review of Task 9, I1; it overrides the pre-flight wording that every rate-change rollover is an engine
// task): the rate-change rollover runs on the DSP thread, in writeBlock, under the writer mutex, the moment a block
// arrives at a new rate (the audio stream's srChange, or the IQ front end's effective rate), so no sample lands in a part
// labelled with the wrong rate. It is allowed there because it only closes one file and opens the next: it touches no
// API state, no DSP topology and no other module.
#define NOMINMAX
#include <module.h>
#include <config.h>
#include <core.h>
#include <dsp/types.h>
#include <dsp/stream.h>
#include <dsp/sink/handler_sink.h>
#include <signal_path/signal_path.h>
#include <utils/flog.h>
#include <windows.h>
#include <shlobj.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>
#include <zeesdr/engine.h>
#include <zeesdr/methods/method_registry.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/telemetry/telemetry.h>
#include <zeesdr/view/vfo_registry.h>
#include "recorder_logic.h"
#include "wav_file.h"

SDRPP_MOD_INFO{
    /* Name:            */ "recorder",
    /* Description:     */ "Recorder module for SDR++",
    /* Author:          */ "Ryzerth",
    /* Version:         */ 0, 4, 0,  // ZeeSDR: 0.4 (headless)
    /* Max instances    */ 1         // ZeeSDR: one recorder (upstream: any number)
};

ConfigManager config;

namespace {

namespace fs = std::filesystem;
namespace rec = zeesdr::rec;
using zeesdr::SettingDescriptor;
using zeesdr::SettingType;
using zeesdr::Tier;
using nlohmann::json;

constexpr const char* kGroup = "Recorder";
constexpr float kSilence = 10e-6f;  // upstream SILENCE_LVL

// Sentences (Shared contracts of the plan; {folder} and {file} substituted).
constexpr const char* kRefuseSource = "Press Start first: there's nothing to record while the radio is stopped.";
constexpr const char* kRefuseFolder = "ZeeSDR can't save recordings in \xE2\x80\x9C{folder}\xE2\x80\x9D. Pick another folder in the Recorder settings.";
constexpr const char* kRefuseSpace = "There's less than 200 MB free on the drive with \xE2\x80\x9C{folder}\xE2\x80\x9D. Free up space or pick another folder.";
constexpr const char* kRefuseNoAudio = "Add a receiver first: there is no sound to record.";
constexpr const char* kRefuseDisabled = "The recorder is turned off. Turn it on first.";
constexpr const char* kRefuseRate = "ZeeSDR can't record right now: the radio reports no sample rate. Press Stop, then Start, and try again.";
constexpr int kMaxNameAttempts = 100;
constexpr const char* kRefuseNames = "There are already 100 recordings with this name in \xE2\x80\x9C{folder}\xE2\x80\x9D. Change the File name setting or pick another folder.";
constexpr const char* kStopFirst = "Stop the recording before changing this.";
constexpr const char* kBadTemplate = "File names can't contain \\ / : * ? \" < > | and are at most 200 characters.";
constexpr const char* kStopDiskFull = "Recording stopped: the drive is almost full. What was recorded is saved in {file}.";
constexpr const char* kStopWriteFailed = "Recording stopped: ZeeSDR couldn't write to {file}. Was the drive removed?";
constexpr const char* kStopSource = "Recording stopped because the radio stopped. What was recorded is saved in {file}.";
constexpr const char* kStopReceiver = "Recording stopped because its receiver was removed. What was recorded is saved in {file}.";

std::string replaceAll(std::string s, const std::string& from, const std::string& to) {
    for (size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + to.size())) s.replace(at, from.size(), to);
    return s;
}

std::string u8(const fs::path& p) {
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}
fs::path fromU8(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

// %USERPROFILE%\ZeeSDR Recordings (P8: not Documents/Music, which OneDrive may redirect). Empty if unknown.
fs::path defaultFolder() {
    PWSTR p = nullptr;
    fs::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &p)) && p) out = fs::path(p) / L"ZeeSDR Recordings";
    CoTaskMemFree(p);
    return out;
}

// Free bytes on the drive holding `folder` (its nearest existing ancestor). -1 if unknown.
int64_t freeBytesAt(const fs::path& folder) {
    fs::path p = folder;
    std::error_code ec;
    while (!p.empty() && !fs::exists(p, ec)) {
        if (p == p.parent_path()) break;
        p = p.parent_path();
    }
    ULARGE_INTEGER avail{};
    if (!GetDiskFreeSpaceExW(p.c_str(), &avail, nullptr, nullptr)) return -1;
    return static_cast<int64_t>(avail.QuadPart);
}

SettingDescriptor base(const char* key, const char* label, SettingType type) {
    SettingDescriptor d;
    d.key = key;
    d.group = kGroup;
    d.label = label;
    d.type = type;
    d.tier = Tier::Advanced;
    return d;
}

std::vector<SettingDescriptor> makeDescriptors(const std::vector<std::string>& streams) {
    std::vector<SettingDescriptor> out;
    auto mode = base("mode", "What to record", SettingType::Enum);
    mode.options = { { "audio", "The sound you hear", "Records what the receiver plays, as an audio file." },
                     { "baseband", "The raw radio signal (IQ)", "Records everything the radio receives, to play back in ZeeSDR later." } };
    mode.defaultValue = "audio";
    mode.help = { "Whether to record the sound you hear or the raw radio signal (IQ).",
                  "The sound you hear is a normal audio file any player opens. The raw radio signal (IQ) keeps the whole "
                  "band the radio receives, so you can tune around in it later with ZeeSDR's File source; it is large, "
                  "about 35 GB per hour at the usual rate.",
                  "Decides what the next recording contains. It cannot change while recording.",
                  "Leave it on the sound you hear unless you want to explore a recording later." };
    out.push_back(mode);

    auto folder = base("folder", "Recordings folder", SettingType::Folder);
    folder.defaultValue = "";
    folder.help = { "The folder where recordings are saved.",
                    "Empty means the ZeeSDR Recordings folder in your user folder. It is created the first time you record. "
                    "Recordings never leave your PC.",
                    "New recordings go into this folder. It cannot change while recording.",
                    "When you want recordings on another drive, for example one with more free space." };
    out.push_back(folder);

    auto stream = base("audioStream", "Receiver", SettingType::Enum);
    stream.options = { { "", "The selected receiver", "Records whichever receiver is selected when recording starts." } };
    for (const auto& s : streams) stream.options.push_back({ s, s, "" });
    stream.defaultValue = "";
    stream.visibleWhen = "mode=='audio'";
    stream.help = { "Which receiver's sound is recorded.",
                    "With more than one receiver, each plays its own sound; this picks the one to record.",
                    "The next recording takes its sound from this receiver.",
                    "Leave it on The selected receiver unless you use more than one receiver." };
    out.push_back(stream);

    auto stereo = base("stereo", "Stereo", SettingType::Bool);
    stereo.defaultValue = true;
    stereo.visibleWhen = "mode=='audio'";
    stereo.help = { "Records two channels (stereo) instead of one (mono).",
                    "FM broadcast can be stereo; most other signals are the same on both channels, so mono halves the size.",
                    "Stereo files are twice as large as mono ones.",
                    "Turn it off to save space when you record voice channels." };
    out.push_back(stereo);

    auto type = base("sampleType", "Sample format", SettingType::Enum);
    type.options = { { "int16", "16-bit", "Compact; fine for listening and for IQ from an RTL-SDR." },
                     { "float32", "32-bit float", "Twice the size; keeps every detail of the signal." } };
    type.defaultValue = "int16";
    type.help = { "How each sample is stored in the file.",
                  "16-bit is what audio players expect and is plenty for an RTL-SDR, whose own samples are 8-bit. "
                  "32-bit float keeps more detail but doubles the size.",
                  "Changes the size and precision of the next recording.",
                  "Leave it on 16-bit." };
    out.push_back(type);

    auto silence = base("skipSilence", "Skip silence", SettingType::Bool);
    silence.defaultValue = false;
    silence.visibleWhen = "mode=='audio'";
    silence.help = { "Leaves silent stretches out of an audio recording.",
                     "While the squelch (the level that mutes noise) keeps the sound off, nothing is written, so a long "
                     "recording of a quiet channel keeps only the talk.",
                     "The file is shorter than the time spent recording.",
                     "Turn it on for channels that are silent most of the time, with the squelch on." };
    out.push_back(silence);

    auto templ = base("nameTemplate", "File name", SettingType::String);
    templ.defaultValue = rec::kDefaultTemplate;
    templ.help = { "How recording files are named.",
                   "Codes are replaced: $t the kind (audio or baseband), $f the frequency in Hz, $y $M $d the date, $h $m $s "
                   "the time, $n the station name. Raw radio signal (IQ) files always contain the frequency, so ZeeSDR can "
                   "play them back at the right place.",
                   "Names the next recording. An existing file is never replaced: a number is added instead.",
                   "Only if you want a different naming scheme." };
    out.push_back(templ);

    auto tz = base("timezone", "Time in names", SettingType::Enum);
    tz.options = { { "local", "Local time", "Your PC's clock." }, { "utc", "UTC", "Coordinated Universal Time." } };
    tz.defaultValue = "local";
    tz.help = { "Whether the time in file names is your local time or UTC.",
                "Radio logs are often kept in UTC, which does not change with daylight saving.",
                "Changes the date and time written into file names.",
                "Choose UTC if you log what you hear for others." };
    out.push_back(tz);

    auto start = base("start", "Record", SettingType::Action);
    start.help = { "Starts recording.", "A new file is created in the recordings folder.", "Everything from now on is saved.",
                   "When you hear something you want to keep." };
    out.push_back(start);
    auto stop = base("stop", "Stop recording", SettingType::Action);
    stop.help = { "Stops recording and finishes the file.", "The file can be played as soon as it is stopped.",
                  "Nothing more is saved.", "When you have what you wanted." };
    out.push_back(stop);

    auto readout = [&](const char* key, const char* label, SettingType t, const char* unit, const char* shortHelp) {
        auto r = base(key, label, t);
        r.unit = unit;
        r.readOnly = true;
        r.help.shortText = shortHelp;
        out.push_back(r);
    };
    readout("recording", "Recording", SettingType::Bool, "", "On while a recording is running.");
    readout("elapsedSec", "Recorded", SettingType::Float, "s", "How long the current recording is.");
    readout("fileBytes", "File size", SettingType::Int, "B", "How large the current recording is, in bytes.");
    readout("freeBytes", "Free space", SettingType::Int, "B", "Free space on the drive with the recordings folder.");
    readout("filePath", "File", SettingType::String, "", "The file being recorded.");
    readout("levelDb", "Level", SettingType::Float, "dBFS", "How loud the recorded sound is (signal level).");
    readout("lastStop", "Last stop", SettingType::String, "", "Why the last recording ended, if it was not you who stopped it.");
    return out;
}

}  // namespace

class RecorderModule : public ModuleManager::Instance {
public:
    RecorderModule(std::string instanceName) : name(std::move(instanceName)) {
        config.acquire();
        loadConfigLocked(config.conf);
        config.release(true);

        audioSink.init(nullptr, audioHandler, this);
        iqSink.init(nullptr, iqHandler, this);

        streams = sigpath::sinkManager.getStreamNames();
        ownerRegistered = zeesdr::settings().registerOwner(name, makeDescriptors(streams),
                                                           [this](const std::string& k, json& v) { return onSetting(k, v); });
        if (!ownerRegistered) return;
        pushValues();
        zeesdr::methods().registerMethod(name, "setLabel", [this](const json& p, json&) {
            if (!p.is_object() || !p.contains("text") || !p["text"].is_string()) return ZSE_ERR_TYPE_MISMATCH;
            std::lock_guard<std::recursive_mutex> lk(recMtx);
            label = rec::sanitizeLabel(p["text"].get<std::string>());
            return ZSE_OK;
        });
        zeesdr::methods().registerMethod(name, "estimate", [this](const json&, json& r) {
            std::lock_guard<std::recursive_mutex> lk(recMtx);
            r = { { "bytesPerSecond", estimateBytesPerSecond() } };
            return ZSE_OK;
        });
        // Test-only hooks, registered only when the test harness sets ZEESDR_RECORDER_TEST_HOOKS=1 before zse_init.
#ifdef ZEESDR_TESTING  // test hooks exist only in Debug builds (security review of 3b)
        char flag[4] = {};
        if (GetEnvironmentVariableA("ZEESDR_RECORDER_TEST_HOOKS", flag, sizeof flag) == 1 && flag[0] == '1') {
            zeesdr::methods().registerMethod(name, "_test", [this](const json& p, json&) {
                if (!p.is_object()) return ZSE_ERR_TYPE_MISMATCH;
                if (p.contains("maxDataBytes") && p["maxDataBytes"].is_number()) maxDataBytes = p["maxDataBytes"].get<uint64_t>();
                if (p.contains("freeBytes")) freeOverride = p["freeBytes"].is_number() ? p["freeBytes"].get<int64_t>() : -1;
                if (p.contains("failWrites") && p["failWrites"].is_boolean()) {
                    std::lock_guard<std::mutex> lk(writerMtx);
                    failWrites = p["failWrites"].get<bool>();
                    file.failWrites(failWrites);
                }
                return ZSE_OK;
            });
        }
#endif
        publishIdle("");

        srHandler.ctx = this;
        srHandler.handler = [](float sr, void* ctx) { static_cast<RecorderModule*>(ctx)->audioRate = sr; };
        regHandler.ctx = this;
        regHandler.handler = [](std::string, void* ctx) { static_cast<RecorderModule*>(ctx)->refreshStreams(); };
        unregHandler.ctx = this;
        unregHandler.handler = [](std::string s, void* ctx) { static_cast<RecorderModule*>(ctx)->streamGoing(s); };
        unregdHandler.ctx = this;
        unregdHandler.handler = [](std::string, void* ctx) { static_cast<RecorderModule*>(ctx)->refreshStreams(); };
        sigpath::sinkManager.onStreamRegistered.bindHandler(&regHandler);
        sigpath::sinkManager.onStreamUnregister.bindHandler(&unregHandler);
        sigpath::sinkManager.onStreamUnregistered.bindHandler(&unregdHandler);
    }

    ~RecorderModule() {
        // Hard rule (engine.h): stopRecording joins the DSP handler and the monitor (the threads that post tasks), then
        // cancels; the cancel below is the backstop. Stopping here finalises the file (engine shutdown included).
        stopRecording("");
        if (ownerRegistered) {
            sigpath::sinkManager.onStreamRegistered.unbindHandler(&regHandler);
            sigpath::sinkManager.onStreamUnregister.unbindHandler(&unregHandler);
            sigpath::sinkManager.onStreamUnregistered.unbindHandler(&unregdHandler);
            zeesdr::methods().unregisterOwner(name);
            zeesdr::cancelEngineTasks(name);
            zeesdr::telemetry().clearOwner(name);
            zeesdr::settings().unregisterOwner(name);
        }
    }

    void postInit() { refreshStreams(); }
    void enable() { enabled = true; }
    void disable() {
        stopRecording("");
        enabled = false;
    }
    bool isEnabled() { return enabled; }

private:
    // ---- config: per instance, as upstream (config.conf[name]); upstream's "recPath" is never read (security, P14) ----
    void loadConfigLocked(json& all) {
        if (!all.is_object()) all = json::object();
        json& c = all[name];
        if (!c.is_object()) c = json::object();
        auto str = [&](const char* k, const char* def) { return c.contains(k) && c[k].is_string() ? c[k].get<std::string>() : std::string(def); };
        auto flag = [&](const char* k, bool def) { return c.contains(k) && c[k].is_boolean() ? c[k].get<bool>() : def; };
        // Upstream stored the mode as a number (RECORDER_MODE_BASEBAND 0, RECORDER_MODE_AUDIO 1)
        if (c.contains("mode") && c["mode"].is_number_integer()) baseband = c["mode"].get<int>() == 0;
        else baseband = str("mode", "audio") == "baseband";
        folder = str("folder", "");
        if (!zeesdr::folderPathProblem(folder).empty()) folder.clear();
        audioStream = str("audioStream", "");
        stereo = flag("stereo", true);
        const std::string t = str("sampleType", "int16");
        float32 = t == "float32" || t == "Float32";
        skipSilence = flag("ignoreSilence", false);
        nameTemplate = str("nameTemplate", rec::kDefaultTemplate);
        if (!rec::templateValid(nameTemplate)) nameTemplate = rec::kDefaultTemplate;
        utc = str("timezone", "local") == "utc";
        writeConfigLocked(c);
        c.erase("recPath");
        c.erase("container");
        c.erase("audioVolume");
    }
    void writeConfigLocked(json& c) {
        c["mode"] = baseband ? "baseband" : "audio";
        c["folder"] = folder;
        c["audioStream"] = audioStream;
        c["stereo"] = stereo.load();
        c["sampleType"] = float32 ? "float32" : "int16";
        c["ignoreSilence"] = skipSilence.load();
        c["nameTemplate"] = nameTemplate;
        c["timezone"] = utc ? "utc" : "local";
    }
    void saveConfig() {
        config.acquire();
        {
            std::lock_guard<std::recursive_mutex> lk(recMtx);
            writeConfigLocked(config.conf[name]);
        }
        config.release(true);
    }
    void pushValues() {
        std::vector<std::pair<const char*, json>> v;
        {
            std::lock_guard<std::recursive_mutex> lk(recMtx);
            v = { { "mode", baseband ? "baseband" : "audio" }, { "folder", folder }, { "stereo", stereo.load() },
                  { "sampleType", float32 ? "float32" : "int16" }, { "skipSilence", skipSilence.load() },
                  { "nameTemplate", nameTemplate }, { "timezone", utc ? "utc" : "local" } };
        }
        for (auto& [k, val] : v) zeesdr::settings().setFromModule(name, k, val);
        refreshStreams();
    }

    void refreshStreams() {
        if (!ownerRegistered) return;
        // One lock across reading the names and pushing the options (Phase 3c review); only radios register audio
        // streams, so no decoder ever appears here
        std::lock_guard<std::mutex> ol(streamsOptMtx);
        std::vector<std::string> now = sigpath::sinkManager.getStreamNames();
        std::string chosen;
        {
            std::lock_guard<std::recursive_mutex> lk(recMtx);
            if (now == streams && streamsPushed) return;
            streams = now;
            streamsPushed = true;
            chosen = audioStream;
        }
        const bool exists = chosen.empty() || std::find(now.begin(), now.end(), chosen) != now.end();
        zeesdr::settings().replaceDescriptors(name, makeDescriptors(now), { { "audioStream", exists ? chosen : std::string() } });
    }

    // sinkManager.onStreamUnregister (API thread, while a radio instance is deleted): stop before the stream goes.
    void streamGoing(const std::string& s) {
        bool mine;
        {
            std::lock_guard<std::recursive_mutex> lk(recMtx);
            mine = recording && !recBaseband && recStream == s;
        }
        if (mine) stopRecording(kStopReceiver);
    }

    void publish(const char* key, json v, bool now = true) {
        if (now) zeesdr::telemetry().publishNow(name, key, std::move(v));
        else zeesdr::telemetry().publish(name, key, std::move(v));
    }
    void publishIdle(const std::string& lastStop) {
        publish("recording", false);
        publish("lastStop", lastStop);
    }

    // ---- settings ----
    bool onSetting(const std::string& key, json& v) {
        if (key == "start") return startRecording();
        if (key == "stop") {
            stopRecording("");
            return true;
        }
        const bool locked = key == "mode" || key == "folder" || key == "audioStream" || key == "stereo" || key == "sampleType";
        if (locked && recording) {
            zeesdr::SettingsRegistry::rejectReason(kStopFirst);
            return false;
        }
        if (key == "nameTemplate" && !rec::templateValid(v.get<std::string>())) {
            zeesdr::SettingsRegistry::rejectReason(kBadTemplate);
            return false;
        }
        {
            std::lock_guard<std::recursive_mutex> lk(recMtx);
            if (key == "mode") baseband = v.get<std::string>() == "baseband";
            else if (key == "folder") folder = v.get<std::string>();  // validated by the registry (folder rules)
            else if (key == "audioStream") audioStream = v.get<std::string>();
            else if (key == "stereo") stereo = v.get<bool>();
            else if (key == "sampleType") float32 = v.get<std::string>() == "float32";
            else if (key == "skipSilence") skipSilence = v.get<bool>();
            else if (key == "nameTemplate") nameTemplate = v.get<std::string>();
            else if (key == "timezone") utc = v.get<std::string>() == "utc";
        }
        saveConfig();
        return true;
    }

    uint64_t estimateBytesPerSecond() {
        const rec::SampleType t = float32 ? rec::SampleType::Float32 : rec::SampleType::Int16;
        if (baseband) return rec::bytesPerSecond(sigpath::iqFrontEnd.getSampleRate(), 2, t);
        const std::string s = resolveStream();
        if (s.empty()) return 0;
        return rec::bytesPerSecond(sigpath::sinkManager.getStreamSampleRate(s), stereo ? 2 : 1, t);
    }

    std::string resolveStream() {
        std::string s = audioStream;
        if (s.empty()) {
            auto sel = zeesdr::vfos().selected();
            if (sel) s = *sel;
        }
        auto names = sigpath::sinkManager.getStreamNames();
        return std::find(names.begin(), names.end(), s) != names.end() ? s : std::string();
    }

    fs::path folderPath() const { return folder.empty() ? defaultFolder() : fromU8(folder); }

    int64_t probeFree(const fs::path& f) const {
        const int64_t o = freeOverride.load();
        return o >= 0 ? o : freeBytesAt(f);
    }

    // Creates the next file <name><suffix>.wav, never replacing one (" (2)", " (3)" ... up to kMaxNameAttempts). On Ok,
    // sets partPath and `used` (the name taken, without ".wav"); Exists means every attempt was taken. Caller holds
    // writerMtx.
    rec::WavFile::OpenResult openPart(const std::string& baseName, uint32_t rate, std::string& used) {
        for (int attempt = 1; attempt <= kMaxNameAttempts; attempt++) {
            const std::string n = rec::uniqueName(baseName, attempt);
            const fs::path p = partFolder / fromU8(n + ".wav");
            const auto r = file.open(p, rate, partChannels, partType);
            if (r == rec::WavFile::OpenResult::Exists) continue;
            if (r == rec::WavFile::OpenResult::Ok) {
                partPath = u8(p);
                used = n;
            }
            return r;
        }
        return rec::WavFile::OpenResult::Exists;
    }

    bool refuse(const char* sentence, const fs::path& f) {
        zeesdr::SettingsRegistry::rejectReason(replaceAll(sentence, "{folder}", u8(f)));
        return false;
    }

    bool startRecording() {
        std::lock_guard<std::recursive_mutex> lk(recMtx);
        if (recording) return true;
        if (!enabled) {
            zeesdr::SettingsRegistry::rejectReason(kRefuseDisabled);
            return false;
        }
        if (!zeesdr::Engine::isSourceRunning()) {
            zeesdr::SettingsRegistry::rejectReason(kRefuseSource);
            return false;
        }
        const bool bb = baseband;
        std::string stream;
        double rate;
        if (bb) rate = sigpath::iqFrontEnd.getSampleRate();
        else {
            stream = resolveStream();
            if (stream.empty()) {
                zeesdr::SettingsRegistry::rejectReason(kRefuseNoAudio);
                return false;
            }
            rate = sigpath::sinkManager.getStreamSampleRate(stream);
        }
        // The rate before the folder (review M5): nothing is created for a recording that cannot start
        if (!(rate > 0) || !std::isfinite(rate) || rate > 1e9) {
            zeesdr::SettingsRegistry::rejectReason(kRefuseRate);
            return false;
        }
        const fs::path dir = folderPath();
        if (dir.empty() || !zeesdr::folderPathProblem(u8(dir)).empty()) return refuse(kRefuseFolder, dir);
        std::error_code ec;
        const fs::path longDir = rec::WavFile::longPath(dir);  // review I2: deep folders pass MAX_PATH
        fs::create_directories(longDir, ec);                    // only here, never in the constructor (ruling I3)
        if (!fs::is_directory(longDir, ec)) return refuse(kRefuseFolder, dir);
        const int64_t free = probeFree(dir);
        if (free >= 0 && static_cast<uint64_t>(free) < rec::kMinFreeBytes) return refuse(kRefuseSpace, dir);

        // Name: the VFO's frequency for audio, the centre for baseband (which always carries $f)
        double hz = zeesdr::vfos().viewCenterHz.load();
        if (!bb) {
            if (auto v = zeesdr::vfos().get(stream)) hz += v->offsetHz;
        }
        const std::time_t now = std::time(nullptr);
        std::tm when{};
        if (utc) gmtime_s(&when, &now);
        else localtime_s(&when, &now);
        const std::string templ = bb ? rec::ensureFrequencyToken(nameTemplate) : nameTemplate;
        const std::string baseName = rec::expandName(templ, rec::NameFields{ bb ? "baseband" : "audio", hz, when, label });

        {
            std::lock_guard<std::mutex> wl(writerMtx);
            partFolder = dir;
            partNumber = 1;
            partChannels = bb || stereo ? 2 : 1;
            partType = float32 ? rec::SampleType::Float32 : rec::SampleType::Int16;
            partRate = static_cast<uint32_t>(std::llround(rate));
            secondsBefore = 0;
            writeFailed = false;
            file.failWrites(failWrites);
            std::string used;
            const auto r = openPart(baseName, partRate, used);
            if (r == rec::WavFile::OpenResult::Exists) return refuse(kRefuseNames, dir);
            if (r != rec::WavFile::OpenResult::Ok) return refuse(kRefuseFolder, dir);
            partBase = used;  // later parts are named after part 1's actual name (review M2)
        }

        const uint64_t id = ++session;
        recording = true;
        recBaseband = bb;
        recStream = stream;
        recSkipSilence = skipSilence.load();
        recStereo = stereo.load();
        peak = 0;
        if (bb) {
            iqStream = new dsp::stream<dsp::complex_t>();
            iqSink.setInput(iqStream);
            iqSink.start();
            sigpath::iqFrontEnd.bindIQStream(iqStream);
        }
        else {
            audioRate = rate;
            srBound = sigpath::sinkManager.bindStreamSrChange(stream, &srHandler);
            audioStreamPtr = sigpath::sinkManager.bindStream(stream);
            audioSink.setInput(audioStreamPtr);
            audioSink.start();
        }
        if (monitor.joinable()) monitor.join();  // review M10: never reassign a joinable thread
        {
            std::lock_guard<std::mutex> ml(monitorMtx);
            monitorStop = false;
        }
        monitor = std::thread([this, id] { monitorLoop(id); });
        publish("lastStop", "");
        publish("filePath", partPath);
        publish("recording", true);
        publish("elapsedSec", 0.0);
        publish("fileBytes", 44);
        if (free >= 0) publish("freeBytes", free);
        return true;
    }

    // Ends the recording (idempotent). Runs on the API thread or an engine task (both hold the API mutex). The DSP
    // handler and the monitor are joined before the owner's tasks are cancelled (hard rule, engine.h).
    void stopRecording(const char* reason) {
        std::lock_guard<std::recursive_mutex> lk(recMtx);
        if (!recording) return;
        recording = false;
        ++session;  // tasks still queued for this recording become no-ops
        if (recBaseband) {
            sigpath::iqFrontEnd.unbindIQStream(iqStream);
            iqSink.stop();
            delete iqStream;
            iqStream = nullptr;
        }
        else {
            audioSink.stop();
            if (audioStreamPtr) sigpath::sinkManager.unbindStream(recStream, audioStreamPtr);
            audioStreamPtr = nullptr;
            if (srBound) sigpath::sinkManager.unbindStreamSrChange(recStream, &srHandler);
            srBound = false;
        }
        {
            std::lock_guard<std::mutex> ml(monitorMtx);
            monitorStop = true;
        }
        monitorCv.notify_all();
        if (monitor.joinable()) monitor.join();  // the monitor never calls this, so it is never the current thread
        // recMtx is held here, but every caller holds the API mutex or is a task of this owner on the task thread, so
        // the cancel never waits (no task of ours can be running elsewhere) and cannot deadlock (review M4).
        zeesdr::cancelEngineTasks(name);
        std::string path;
        double secs;
        uint64_t bytes;
        {
            std::lock_guard<std::mutex> wl(writerMtx);
            secs = secondsBefore + file.seconds();
            bytes = file.dataBytes() + 44;
            file.close();
            path = partPath;
        }
        publish("elapsedSec", secs);
        publish("fileBytes", bytes);
        publishIdle(reason && *reason ? replaceAll(reason, "{file}", path) : std::string());
    }

    // ---- threads ----
    // The monitor only sleeps and posts the tick (ruling B1); the tick does the work under the API mutex.
    void monitorLoop(uint64_t id) {
        for (;;) {
            {
                std::unique_lock<std::mutex> ml(monitorMtx);
                if (monitorCv.wait_for(ml, std::chrono::seconds(2), [&] { return monitorStop; })) return;
            }
            zeesdr::postEngineTask(name, [this, id] { tick(id); });
        }
    }

    // Every 2 s while recording (engine task): stop reasons, header patch, telemetry. (Rate changes roll over at once
    // in writeBlock.)
    void tick(uint64_t id) {
        std::lock_guard<std::recursive_mutex> lk(recMtx);
        if (!recording || session != id) return;
        if (!zeesdr::Engine::isSourceRunning()) return stopRecording(kStopSource);
        const int64_t free = probeFree(partFolder);
        if (free >= 0) publish("freeBytes", free, false);
        if (free >= 0 && static_cast<uint64_t>(free) < rec::kMinFreeBytes) return stopRecording(kStopDiskFull);
        double secs;
        uint64_t bytes;
        std::string path;
        bool failed, full = false;
        {
            std::lock_guard<std::mutex> wl(writerMtx);
            if (!writeFailed && !file.patchHeader()) writeFailed = true;  // ruling I1: sizes valid every 2 s
            failed = writeFailed;
            full = file.diskFull();
            secs = secondsBefore + file.seconds();
            bytes = file.dataBytes() + 44;
            path = partPath;
        }
        if (failed) return stopRecording(full ? kStopDiskFull : kStopWriteFailed);
        publish("elapsedSec", std::round(secs * 10) / 10, false);
        publish("fileBytes", bytes, false);
        publish("filePath", path, false);
        const float p = peak.exchange(0);
        publish("levelDb", p > 0 ? std::round(20 * std::log10(p) * 10) / 10 : -150.0, false);
    }

    // Closes the current part and opens the next at partRate. Caller holds writerMtx.
    bool nextPartLocked() {
        secondsBefore += file.seconds();
        file.close();
        partNumber++;
        std::string used;
        return openPart(rec::partName(partBase, partNumber), partRate, used) == rec::WavFile::OpenResult::Ok;
    }

    // DSP threads. Rolls a part over when the rate differs from the part's (review I1, ruling recorded at the top:
    // a file-only rollover on the DSP thread), and before a block would take the part past the size limit; posts a
    // stop when a write fails.
    void writeBlock(const float* data, size_t frames, double rateNow) {
        std::lock_guard<std::mutex> wl(writerMtx);
        if (writeFailed || !file.isOpen()) return;
        bool ok = true;
        if (rateNow > 0 && std::isfinite(rateNow) && rateNow <= 1e9 && static_cast<uint32_t>(std::llround(rateNow)) != partRate) {
            partRate = static_cast<uint32_t>(std::llround(rateNow));
            ok = nextPartLocked();
        }
        const uint64_t bytes = frames * static_cast<uint64_t>(partChannels) * (partType == rec::SampleType::Float32 ? 4u : 2u);
        if (ok && file.dataBytes() > 0 && file.dataBytes() + bytes > maxDataBytes.load()) ok = nextPartLocked();
        if (ok) ok = file.write(data, frames);
        if (!ok) {
            writeFailed = true;
            const char* reason = file.diskFull() ? kStopDiskFull : kStopWriteFailed;  // review M1
            const uint64_t id = session.load();
            zeesdr::postEngineTask(name, [this, id, reason] {
                std::lock_guard<std::recursive_mutex> lk(recMtx);
                if (recording && session == id) stopRecording(reason);
            });
        }
    }

    void notePeak(float m) {
        float prev = peak.load();
        while (m > prev && !peak.compare_exchange_weak(prev, m)) {}
    }

    static void audioHandler(dsp::stereo_t* data, int count, void* ctx) {
        auto* self = static_cast<RecorderModule*>(ctx);
        float m = 0;
        for (int i = 0; i < count; i++) m = std::max({ m, std::fabs(data[i].l), std::fabs(data[i].r) });
        self->notePeak(m);
        if (self->recSkipSilence && m < kSilence) return;
        const double rate = self->audioRate.load();
        if (self->recStereo) return self->writeBlock(reinterpret_cast<const float*>(data), static_cast<size_t>(count), rate);
        self->mono.resize(static_cast<size_t>(count));
        for (int i = 0; i < count; i++) self->mono[static_cast<size_t>(i)] = (data[i].l + data[i].r) * 0.5f;
        self->writeBlock(self->mono.data(), static_cast<size_t>(count), rate);
    }

    static void iqHandler(dsp::complex_t* data, int count, void* ctx) {
        auto* self = static_cast<RecorderModule*>(ctx);
        float m = 0;  // review M8: the level of the raw signal too
        for (int i = 0; i < count; i++) m = std::max({ m, std::fabs(data[i].re), std::fabs(data[i].im) });
        self->notePeak(m);
        self->writeBlock(reinterpret_cast<const float*>(data), static_cast<size_t>(count), sigpath::iqFrontEnd.getSampleRate());
    }

    std::string name;
    bool enabled = true;
    bool ownerRegistered = false;

    // Settings (recMtx)
    std::recursive_mutex recMtx;  // settings and the recording's state; held by the API thread and the tick task
    bool baseband = false;
    std::mutex streamsOptMtx;  // refreshStreams: reading the stream names and pushing the options (Phase 3c review)
    std::string folder, audioStream, nameTemplate = rec::kDefaultTemplate, label;
    std::atomic<bool> stereo{ true }, skipSilence{ false };
    bool float32 = false, utc = false;
    std::vector<std::string> streams;
    bool streamsPushed = false;

    // The running recording (recMtx)
    std::atomic<bool> recording{ false };
    std::atomic<uint64_t> session{ 0 };
    bool recBaseband = false;
    std::string recStream;
    std::atomic<bool> recSkipSilence{ false }, recStereo{ true };
    std::atomic<float> peak{ 0 };
    dsp::stream<dsp::stereo_t>* audioStreamPtr = nullptr;
    dsp::stream<dsp::complex_t>* iqStream = nullptr;
    dsp::sink::Handler<dsp::stereo_t> audioSink;
    dsp::sink::Handler<dsp::complex_t> iqSink;
    std::vector<float> mono;  // audio DSP thread only

    // The file (writerMtx)
    std::mutex writerMtx;
    rec::WavFile file;
    fs::path partFolder;
    std::string partBase, partPath;
    int partNumber = 1, partChannels = 2;
    rec::SampleType partType = rec::SampleType::Int16;
    uint32_t partRate = 0;
    double secondsBefore = 0;
    bool writeFailed = false, failWrites = false;

    // Monitor thread
    std::thread monitor;
    std::mutex monitorMtx;
    std::condition_variable monitorCv;
    bool monitorStop = false;

    // Test hooks ("_test" method)
    std::atomic<uint64_t> maxDataBytes{ rec::kMaxWavDataBytes };
    std::atomic<int64_t> freeOverride{ -1 };

    // The audio stream's rate (its srChange, bound while recording) for the rollover check in writeBlock
    std::atomic<double> audioRate{ 0 };
    EventHandler<float> srHandler;
    bool srBound = false;

    EventHandler<std::string> regHandler, unregHandler, unregdHandler;
};

MOD_EXPORT void _INIT_() {
    config.setPath(core::args["root"].s() + "/recorder_config.json");
    config.load(json::object());
    config.enableAutoSave();
}

MOD_EXPORT ModuleManager::Instance* _CREATE_INSTANCE_(std::string name) {
    return new RecorderModule(name);
}

MOD_EXPORT void _DELETE_INSTANCE_(void* instance) {
    delete (RecorderModule*)instance;
}

MOD_EXPORT void _END_() {
    config.disableAutoSave();
    config.save();
}
