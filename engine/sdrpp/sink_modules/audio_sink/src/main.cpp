#include <module.h>
#include <signal_path/signal_path.h>
#include <signal_path/sink.h>
#include <dsp/sink/null_sink.h>
#include <dsp/buffer/packer.h>
#include <dsp/convert/stereo_to_mono.h>
#include <utils/flog.h>
#include <RtAudio.h>
#include <config.h>
#include <core.h>
#include <algorithm>
#include <memory>
#include <mutex>
// ZeeSDR: the ImGui menu (imgui.h, gui/gui.h) is replaced by settings descriptors (owner "sink.<stream>.Audio");
// see docs/module-porting.md. The audio worker (doStart/doStop/callback) is unchanged except where marked.
#include <chrono>
#include <thread>
#include <zeesdr/events/event_bus.h>
#include <zeesdr/settings/registry.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifdef ZEESDR_TESTING
#include <zeesdr/methods/method_registry.h>  // ZeeSDR: the Debug-build "_test" method
#endif

// ZeeSDR: ZEESDR_TEST_NO_AUDIO=1 (every engine test executable sets it, engine/tests/support/no_audio.cpp) keeps the
// sink on its null device: tests must never make a sound on the owner's speakers. Read once.
static bool testsMustBeSilent() {
    static const bool silent = [] {
        char v[4] = {};
        return GetEnvironmentVariableA("ZEESDR_TEST_NO_AUDIO", v, sizeof v) == 1 && v[0] == '1';
    }();
    return silent;
}

#define CONCAT(a, b) ((std::string(a) + b).c_str())

SDRPP_MOD_INFO{
    /* Name:            */ "audio_sink",
    /* Description:     */ "Audio sink module for SDR++",
    /* Author:          */ "Ryzerth",
    /* Version:         */ 0, 1, 0,
    /* Max instances    */ 1
};

ConfigManager config;

namespace {
    // Device option values (the "device" setting and the config's "device" key):
    //   "none"     no sound output (null sink); always offered, so a machine without audio hardware works
    //   "default"  whatever the system's default output is when playback starts (the default value)
    //   <name>     a specific device: its RtAudio name, made valid UTF-8 (invalid bytes -> U+FFFD) and made
    //              unique ("name (2)") so it can be a registry key and survive a JSON round trip. RtAudio device
    //              ids are not stable between runs, names are. Limit: two devices with the identical name get
    //              "name", "name (2)" in enumeration order, so after a re-plug the pair can swap their keys.
    const char* const KEY_NONE = "none";
    const char* const KEY_DEFAULT = "default";
    const unsigned int FALLBACK_RATE = 48000;

    std::string sanitizeUtf8(const std::string& in) {
        std::string out;
        size_t i = 0;
        while (i < in.size()) {
            const unsigned char c = in[i];
            size_t len = c < 0x80 ? 1 : (c >= 0xC2 && c <= 0xDF) ? 2 : (c >= 0xE0 && c <= 0xEF) ? 3 : (c >= 0xF0 && c <= 0xF4) ? 4 : 0;
            bool ok = len != 0 && i + len <= in.size();
            for (size_t k = 1; ok && k < len; k++) { ok = (static_cast<unsigned char>(in[i + k]) & 0xC0) == 0x80; }
            if (ok && len == 3) {
                const unsigned char c1 = in[i + 1];
                if ((c == 0xE0 && c1 < 0xA0) || (c == 0xED && c1 > 0x9F)) { ok = false; }
            }
            if (ok && len == 4) {
                const unsigned char c1 = in[i + 1];
                if ((c == 0xF0 && c1 < 0x90) || (c == 0xF4 && c1 > 0x8F)) { ok = false; }
            }
            if (ok) {
                out.append(in, i, len);
                i += len;
            }
            else {
                out += "\xEF\xBF\xBD";
                i++;
            }
        }
        return out;
    }

    bool hasWasapi() {
        std::vector<RtAudio::Api> apis;
        RtAudio::getCompiledApi(apis);
        return std::find(apis.begin(), apis.end(), RtAudio::WINDOWS_WASAPI) != apis.end();
    }
}

class AudioSink : SinkManager::Sink {
public:
    AudioSink(SinkManager::Stream* stream, std::string streamName) {
        _stream = stream;
        _streamName = streamName;
        owner = "sink." + _streamName + ".Audio";
        ns.init(_stream->sinkOut);
        s2m.init(_stream->sinkOut);
        monoPacker.init(&s2m.out, 512);
        stereoPacker.init(_stream->sinkOut, 512);

        // ZeeSDR: WASAPI explicitly (RtAudio's default order would prefer ASIO if compiled in). If RtAudio cannot
        // be created `audio` stays empty: no devices, the "none" device still works.
        try {
            audio = std::make_unique<RtAudio>(hasWasapi() ? RtAudio::WINDOWS_WASAPI : RtAudio::UNSPECIFIED);
#if RTAUDIO_VERSION_MAJOR >= 6
            audio->setErrorCallback(&errorCallback);
#endif
        }
        catch (const std::exception& e) {
            flog::error("AudioSinkModule Error creating RtAudio: {}", e.what());
            audio.reset();
        }

        // ZeeSDR: config repair (old or hand-edited files). "device" holds an option value, "" (upstream's
        // "first device") becomes "default".
        bool created = false;
        config.acquire();
        if (!config.conf.is_object()) {
            config.conf = json::object();
            created = true;
        }
        if (!config.conf.contains(_streamName) || !config.conf[_streamName].is_object()) {
            created = true;
            config.conf[_streamName] = json::object();
        }
        json& sc = config.conf[_streamName];
        if (!sc.contains("device") || !sc["device"].is_string() || sc["device"].get<std::string>().empty()) {
            created = true;
            sc["device"] = KEY_DEFAULT;
        }
        if (!sc.contains("devices") || !sc["devices"].is_object()) {
            created = true;
            sc["devices"] = json::object();
        }
        selectedKey = sc["device"].get<std::string>();
        config.release(created);

        {
            std::lock_guard<std::recursive_mutex> lck(mtx);
            // Refresh available devices which also selects from the device name
            refresh();
            if (devId < 0) { _stream->setSampleRate(sampleRate); }
        }
        // Refused (logged by the registry) only if something else already registered this owner name
        ownerRegistered = zeesdr::settings().registerOwner(owner, makeDescriptors(), [this](const std::string& key, json& value) {
            return onSettingChanged(key, value);
        });
        publishValues();
#ifdef ZEESDR_TESTING
        // ZeeSDR (Phase 3c review): "_test" -> {"open", "running"} of the RtAudio stream, so a test can prove that two
        // streams opened at once. Debug builds only, and only with ZEESDR_AUDIO_TEST_HOOKS=1 before zse_init.
        char flag[4] = {};
        if (ownerRegistered && GetEnvironmentVariableA("ZEESDR_AUDIO_TEST_HOOKS", flag, sizeof flag) == 1 && flag[0] == '1') {
            testHook = zeesdr::methods().registerMethod(owner, "_test", [this](const json&, json& r) {
                std::lock_guard<std::recursive_mutex> lck(mtx);
                bool open = false, running = false;
                try {
                    open = audio && audio->isStreamOpen();
                    running = audio && audio->isStreamRunning();
                }
                catch (const std::exception&) {}
                r = { { "open", open }, { "running", running } };
                return ZSE_OK;
            });
        }
#endif
    }

    ~AudioSink() {
        // ZeeSDR: no setting may reach a half-destroyed sink
        if (ownerRegistered) { zeesdr::settings().unregisterOwner(owner); } // never another owner's registration
#ifdef ZEESDR_TESTING
        if (testHook) { zeesdr::methods().unregisterOwner(owner); }
#endif
        // Stop the sink (must not throw out of a destructor)
        try {
            stop();
        }
        catch (...) {}
    }

    // ZeeSDR: only the device enumeration and reselection; publishing the result is up to the callers.
    void refresh() {
        // Clear the current list
        devList.clear();
        deviceIds.clear();
        deviceKeys.clear();
        defaultDevId = -1;

        if (audio) {
            try {
                RtAudio::DeviceInfo info;
#if RTAUDIO_VERSION_MAJOR >= 6
                for (int i : audio->getDeviceIds()) {
#else
                int count = audio->getDeviceCount();
                for (int i = 0; i < count; i++) {
#endif
                    try {
                        info = audio->getDeviceInfo(i);
#if !defined(RTAUDIO_VERSION_MAJOR) || RTAUDIO_VERSION_MAJOR < 6
                        if (!info.probed) { continue; }
#endif
                        if (info.outputChannels == 0) { continue; }
                        if (info.isDefaultOutput) { defaultDevId = devList.size(); }
                        devList.push_back(info);
                        deviceIds.push_back(i);
                        deviceKeys.push_back(uniqueKey(sanitizeUtf8(info.name)));
                    }
                    catch (const std::exception& e) {
                        flog::error("AudioSinkModule Error getting audio device ({}) info: {}", i, e.what());
                    }
                }
            }
            catch (const std::exception& e) {
                flog::error("AudioSinkModule Error listing audio devices: {}", e.what());
            }
        }
        if (defaultDevId < 0 && !devList.empty()) { defaultDevId = 0; }

        // Reselect the device using its name
        selectByName(selectedKey);
    }

    void start() {
        std::lock_guard<std::recursive_mutex> lck(mtx);
        if (running) { return; }
        // ZeeSDR: a device may have appeared or gone since the last time; the schema changes only if the list did
        const std::vector<std::string> before = deviceKeys;
        refresh();
        if (before != deviceKeys) { publishSchema(); }
        running = doStart();
    }

    void stop() {
        std::lock_guard<std::recursive_mutex> lck(mtx);
        if (!running) { return; }
        running = false;  // ZeeSDR: cleared first, so an error below cannot leave a half-stopped sink "running"
        try {
            doStop();
        }
        catch (const std::exception& e) {
            flog::error("AudioSinkModule Error stopping: {}", e.what());
        }
    }

    void selectFirst() {
        selectById(defaultDevId);
    }

    // ZeeSDR: selects by option value ("none", "default" or a device key); a device that is gone falls back to
    // the default device. `selectedKey` keeps what the user asked for, so the choice returns with the device.
    void selectByName(std::string name) {
        selectedKey = name;
        if (name == KEY_NONE) {
            selectById(-1);
            return;
        }
        for (int i = 0; i < (int)deviceKeys.size(); i++) {
            if (name != KEY_DEFAULT && deviceKeys[i] == name) {
                selectById(i);
                effectiveKey = name;
                return;
            }
        }
        selectFirst();
        // The default device is in use: report "default" ("none" only when there is no device at all)
        if (devId >= 0) { effectiveKey = KEY_DEFAULT; }
    }

    void selectById(int id) {
        // If no devices are available, give up
        if (id < 0 || id >= (int)devList.size()) {
            const bool changed = devId != -1 || sampleRate != FALLBACK_RATE;
            effectiveKey = KEY_NONE;
            curDeviceKey.clear();
            devId = -1;
            devRtId = 0;
            sampleRate = FALLBACK_RATE;
            sampleRates = { FALLBACK_RATE };
            if (changed) { applyRate(); }
            return;
        }

        const unsigned int rtId = deviceIds[id];
        const bool sameDevice = (devId == id && devRtId == rtId);
        devId = id;
        devRtId = rtId;
        curDeviceKey = deviceKeys[id];

        const unsigned int defaultSr = devList[id].preferredSampleRate ? devList[id].preferredSampleRate : FALLBACK_RATE;
        sampleRates = devList[id].sampleRates;
        if (std::find(sampleRates.begin(), sampleRates.end(), defaultSr) == sampleRates.end()) { sampleRates.push_back(defaultSr); }

        bool created = false;
        config.acquire();
        json& rates = config.conf[_streamName]["devices"];
        if (!rates.contains(curDeviceKey) || !rates[curDeviceKey].is_number_integer()) {
            created = true;
            rates[curDeviceKey] = defaultSr;
        }
        unsigned int wanted = rates[curDeviceKey].get<unsigned int>();
        config.release(created);
        if (std::find(sampleRates.begin(), sampleRates.end(), wanted) == sampleRates.end()) { wanted = defaultSr; }

        const bool rateChanged = (wanted != sampleRate);
        sampleRate = wanted;
        if (!sameDevice || rateChanged) { applyRate(); }
    }

    // ZeeSDR: menuHandler (ImGui) removed; `device`, `sampleRate` and `refresh` are settings of owner
    // "sink.<stream>.Audio" (descriptors below).
    void menuHandler() {}

#if RTAUDIO_VERSION_MAJOR >= 6
    static void errorCallback(RtAudioErrorType type, const std::string& errorText) {
        switch (type) {
        case RtAudioErrorType::RTAUDIO_NO_ERROR:
            return;
        case RtAudioErrorType::RTAUDIO_WARNING:
        case RtAudioErrorType::RTAUDIO_NO_DEVICES_FOUND:
        case RtAudioErrorType::RTAUDIO_DEVICE_DISCONNECT:
            flog::warn("AudioSinkModule Warning: {} ({})", errorText, (int)type);
            break;
        default:
            // ZeeSDR: upstream throws so doStart's catch can report a failed open. Anywhere else (device
            // listing, stop/close, RtAudio's own threads) a throw would escape through code that does not expect
            // it, so those errors are only logged.
            if (throwOnError) { throw std::runtime_error(errorText); }
            flog::error("AudioSinkModule Error: {} ({})", errorText, (int)type);
            break;
        }
    }
    static inline thread_local bool throwOnError = false;
#endif

private:
    // ZeeSDR: tells the stream the new rate and restarts the audio device if it is playing (was the tail of
    // upstream's selectById and of the sample rate combo).
    void applyRate() {
        _stream->setSampleRate(sampleRate);

        if (running) { doStop(); }
        if (running) { doStart(); }
    }

    // ZeeSDR: makes `name` unique among the keys so far and different from the reserved keys.
    std::string uniqueKey(const std::string& name) const {
        std::string key = name;
        for (int n = 2; key == KEY_NONE || key == KEY_DEFAULT || std::find(deviceKeys.begin(), deviceKeys.end(), key) != deviceKeys.end(); n++) {
            key = name + " (" + std::to_string(n) + ")";
        }
        return key;
    }

    std::vector<zeesdr::SettingDescriptor> makeDescriptors() {
        std::lock_guard<std::recursive_mutex> lck(mtx);
        zeesdr::SettingDescriptor dev;
        dev.key = "device";
        dev.group = "Audio output";
        dev.label = "Output device";
        dev.type = zeesdr::SettingType::Enum;
        if (!devList.empty()) {
            dev.options.push_back({ KEY_DEFAULT, "System default", "Whatever the computer currently uses for sound." });
            for (const auto& key : deviceKeys) { dev.options.push_back({ key, key, "A speaker or headphone output found on this computer." }); }
        }
        dev.options.push_back({ KEY_NONE, "No sound output", "Nothing is played; the radio keeps running silently." });
        dev.defaultValue = devList.empty() ? KEY_NONE : KEY_DEFAULT;
        dev.tier = zeesdr::Tier::Simple;
        dev.help = { "Which speakers or headphones play the sound.",
                     "The list shows the sound outputs Windows reports. 'System default' follows the output chosen in "
                     "the Windows sound settings; 'No sound output' keeps the radio running without playing anything "
                     "(also used when no sound device is present). The list is read again when playback starts or when "
                     "you press Refresh devices.",
                     "The demodulated radio audio comes out of the chosen device. While playing, switching devices "
                     "restarts the audio output for a moment.",
                     "When the sound comes out of the wrong place, or after plugging in headphones or a USB sound card "
                     "(press Refresh devices first). Leave it on System default otherwise." };
        dev.related = { "sampleRate", "refresh" };

        zeesdr::SettingDescriptor sr;
        sr.key = "sampleRate";
        sr.group = "Audio output";
        sr.label = "Sample rate";
        sr.unit = "Hz";
        sr.type = zeesdr::SettingType::Enum;
        for (unsigned int r : sampleRates) { sr.options.push_back({ std::to_string(r), std::to_string(r) + " Hz", "" }); }
        sr.defaultValue = std::to_string(sampleRate);
        if (devId >= 0 && devList[devId].preferredSampleRate) { sr.defaultValue = std::to_string(devList[devId].preferredSampleRate); }
        sr.tier = zeesdr::Tier::Advanced;
        sr.help = { "How many audio samples per second are sent to the output device.",
                    "The rates the chosen device supports; its preferred rate is the default. It is remembered per device.",
                    "A higher rate does not make speech clearer; a rate the device handles badly can crackle. Changing it "
                    "restarts the audio output for a moment.",
                    "Only if the sound crackles or the device works best at another rate. Leave it alone otherwise." };
        sr.related = { "device" };

        zeesdr::SettingDescriptor refreshAction;
        refreshAction.key = "refresh";
        refreshAction.group = "Audio output";
        refreshAction.label = "Refresh devices";
        refreshAction.type = zeesdr::SettingType::Action;
        refreshAction.tier = zeesdr::Tier::Simple;
        refreshAction.help = { "Look for speakers and headphones again.",
                               "Windows only tells programs about sound devices when they ask. The list is also refreshed "
                               "every time playback starts.",
                               "The list of output devices is updated. The current device stays selected if it is still there.",
                               "After plugging in or removing headphones, a USB sound card or a Bluetooth speaker." };
        refreshAction.related = { "device" };

        return { dev, sr, refreshAction };
    }

    // Reflects the module's own state in the registry (no handler call).
    void publishValues() {
        if (!ownerRegistered) { return; } // never write into another owner's values
        std::string key, rate;
        {
            std::lock_guard<std::recursive_mutex> lck(mtx);
            key = effectiveKey;
            rate = std::to_string(sampleRate);
        }
        zeesdr::settings().setFromModule(owner, "device", key);
        zeesdr::settings().setFromModule(owner, "sampleRate", rate);
    }

    void publishSchema() {
        if (!ownerRegistered) { return; }
        zeesdr::settings().replaceDescriptors(owner, makeDescriptors());
        publishValues();
    }

    bool onSettingChanged(const std::string& key, const json& value) {
        std::lock_guard<std::recursive_mutex> lck(mtx);
        if (key == "refresh") {
            refresh();
            publishSchema();
            return true;
        }
        if (key == "device") {
            if (!value.is_string()) { return false; }
            const std::string k = value.get<std::string>();
            if (k != KEY_NONE && k != KEY_DEFAULT && std::find(deviceKeys.begin(), deviceKeys.end(), k) == deviceKeys.end()) { return false; }
            selectByName(k);
            config.acquire();
            config.conf[_streamName]["device"] = k;
            config.release(true);
            // The rates belong to the device
            zeesdr::settings().replaceDescriptors(owner, makeDescriptors());
            zeesdr::settings().setFromModule(owner, "sampleRate", std::to_string(sampleRate));
            return true;
        }
        if (key == "sampleRate") {
            if (!value.is_string()) { return false; }
            unsigned int r = 0;
            try {
                r = (unsigned int)std::stoul(value.get<std::string>());
            }
            catch (const std::exception&) {
                return false;
            }
            if (std::find(sampleRates.begin(), sampleRates.end(), r) == sampleRates.end()) { return false; }
            sampleRate = r;
            applyRate();
            if (devId >= 0) {
                config.acquire();
                config.conf[_streamName]["devices"][curDeviceKey] = sampleRate;
                config.release(true);
            }
            return true;
        }
        return false;
    }

    bool doStart() {
        // If no device is selected, just start the null sink. ZeeSDR: also when ZEESDR_TEST_NO_AUDIO=1 (set by every engine
        // test executable, engine/tests/support/no_audio.cpp): tests must never make a sound on the speakers
        if (devId < 0) {
            ns.start();
            return true;
        }
        if (testsMustBeSilent()) {
            // ZeeSDR: the device is never opened, but the stream is still consumed at the device's real-time pace, as the
            // tests that measure durations (the recorder's) expect from the Audio provider
            const unsigned int frames = (unsigned int)(sampleRate / 60);
            stereoPacker.setSampleCount(frames);
            stereoPacker.start();
            silentPlayer = std::thread([this, frames] {
                const auto period = std::chrono::duration<double>((double)frames / (double)sampleRate);
                auto next = std::chrono::steady_clock::now();
                for (;;) {
                    if (stereoPacker.out.read() < 0) { break; }
                    stereoPacker.out.flush();
                    next += std::chrono::duration_cast<std::chrono::steady_clock::duration>(period);
                    std::this_thread::sleep_until(next);
                }
            });
            return true;
        }

        // Configure the stream
        RtAudio::StreamParameters parameters;
        parameters.deviceId = deviceIds[devId];
        parameters.nChannels = 2;
        unsigned int bufferFrames = sampleRate / 60;
        RtAudio::StreamOptions opts;
        opts.flags = RTAUDIO_MINIMIZE_LATENCY;
        opts.streamName = _streamName;

        // Start the stream
#if RTAUDIO_VERSION_MAJOR >= 6
        struct ThrowScope {
            ThrowScope() { throwOnError = true; }
            ~ThrowScope() { throwOnError = false; }
        } throwScope;
#endif
        try {
            audio->openStream(&parameters, NULL, RTAUDIO_FLOAT32, sampleRate, &bufferFrames, &callback, this, &opts);
            stereoPacker.setSampleCount(bufferFrames);
            audio->startStream();
            stereoPacker.start();
        }
        catch (const std::exception& e) {
            flog::error("Could not open audio device {0}", e.what());
            // ZeeSDR: tell the user, release a half-open stream and keep draining the stream silently, so the
            // radio does not stall behind a sink that nobody reads.
            try {
                if (audio->isStreamOpen()) { audio->closeStream(); }
            }
            catch (const std::exception&) {}
            zeesdr::events().emit(ZSE_EVT_DEVICE_LOST, owner,
                                  json{ { "message", "Could not open the audio device \"" + curDeviceKey + "\": " + sanitizeUtf8(e.what()) +
                                                         ". Pick another output device, or press Refresh devices. Sound stays off until then." } });
            ns.start();
            return true;
        }

        flog::info("RtAudio stream open");
        return true;
    }

    // ZeeSDR: never throws. A device that vanished can make stopStream/closeStream fail; log it and finish the
    // teardown so the packers end in the stopped state and running can be cleared by the caller.
    void doStop() {
        ns.stop();
        s2m.stop();
        monoPacker.stop();
        stereoPacker.stop();
        monoPacker.out.stopReader();
        stereoPacker.out.stopReader();
        if (silentPlayer.joinable()) { silentPlayer.join(); }  // ZeeSDR: the silent test player (read() returned -1)
        if (audio) {
            try {
                if (audio->isStreamRunning()) { audio->stopStream(); }
            }
            catch (const std::exception& e) {
                flog::error("AudioSinkModule Error stopping the audio stream: {}", e.what());
            }
            try {
                if (audio->isStreamOpen()) { audio->closeStream(); }
            }
            catch (const std::exception& e) {
                flog::error("AudioSinkModule Error closing the audio stream: {}", e.what());
            }
        }
        monoPacker.out.clearReadStop();
        stereoPacker.out.clearReadStop();
    }

    static int callback(void* outputBuffer, void* inputBuffer, unsigned int nBufferFrames, double streamTime, RtAudioStreamStatus status, void* userData) {
        AudioSink* _this = (AudioSink*)userData;
        int count = _this->stereoPacker.out.read();
        if (count < 0) { return 0; }

        memcpy(outputBuffer, _this->stereoPacker.out.readBuf, nBufferFrames * sizeof(dsp::stereo_t));
        _this->stereoPacker.out.flush();
        return 0;
    }

    SinkManager::Stream* _stream;
    dsp::convert::StereoToMono s2m;
    dsp::buffer::Packer<float> monoPacker;
    dsp::buffer::Packer<dsp::stereo_t> stereoPacker;
    dsp::sink::Null<dsp::stereo_t> ns;
    std::thread silentPlayer;  // ZeeSDR: consumes the stream in real time while tests must be silent

    std::string selectedKey;   // ZeeSDR: what the user chose ("none", "default" or a device key; also in the config)
    std::string effectiveKey = KEY_NONE;  // ZeeSDR: what is in use (the chosen device may be unplugged)
    std::string curDeviceKey;  // ZeeSDR: key of the device in use (rates are stored per device key); "" for none
    std::string _streamName;
    std::string owner;         // ZeeSDR: settings owner "sink.<stream>.Audio"
    bool ownerRegistered = false; // ZeeSDR: registerOwner(owner) succeeded
    bool testHook = false;        // ZeeSDR: the Debug-build "_test" method is registered
    std::recursive_mutex mtx;  // ZeeSDR: settings handler, stream callbacks and destructor run on different threads

    int devId = -1;
    unsigned int devRtId = 0;
    bool running = false;

    int defaultDevId = -1;

    std::vector<RtAudio::DeviceInfo> devList;
    std::vector<unsigned int> deviceIds;
    std::vector<std::string> deviceKeys;

    std::vector<unsigned int> sampleRates = { FALLBACK_RATE };
    unsigned int sampleRate = FALLBACK_RATE;

    std::unique_ptr<RtAudio> audio;
};

class AudioSinkModule : public ModuleManager::Instance {
public:
    AudioSinkModule(std::string name) {
        this->name = name;
        provider.create = create_sink;
        provider.ctx = this;

        sigpath::sinkManager.registerSinkProvider("Audio", provider);
    }

    ~AudioSinkModule() {
        // Unregister sink, this will automatically stop and delete all instances of the audio sink
        sigpath::sinkManager.unregisterSinkProvider("Audio");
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
    static SinkManager::Sink* create_sink(SinkManager::Stream* stream, std::string streamName, void* ctx) {
        return (SinkManager::Sink*)(new AudioSink(stream, streamName));
    }

    std::string name;
    bool enabled = true;
    SinkManager::SinkProvider provider;
};

MOD_EXPORT void _INIT_() {
    json def = json({});
    config.setPath(core::args["root"].s() + "/audio_sink_config.json");
    config.load(def);
    // ZeeSDR: a config that is not a JSON object (hand-edited) starts over
    config.acquire();
    if (!config.conf.is_object()) { config.conf = json::object(); }
    config.release(false);
    config.enableAutoSave();
}

MOD_EXPORT void* _CREATE_INSTANCE_(std::string name) {
    AudioSinkModule* instance = new AudioSinkModule(name);
    return instance;
}

MOD_EXPORT void _DELETE_INSTANCE_(void* instance) {
    delete (AudioSinkModule*)instance;
}

MOD_EXPORT void _END_() {
    config.disableAutoSave();
    config.save();
}
