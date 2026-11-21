#define NOMINMAX
#include <utils/flog.h>
#include <module.h>
#include <signal_path/signal_path.h>
#include <wavreader.h>
#include <core.h>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <mutex>
#include <regex>
#include <algorithm>
#include <stdexcept>
// ZeeSDR: the ImGui menu (imgui.h, gui/gui.h, gui/widgets/file_select.h, gui/tuner.h) is replaced by settings
// descriptors (owner "source.File") and zeesdr::vfos(); see docs/module-porting.md. Worker code is unchanged.
#include <zeesdr/engine.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/view/vfo_registry.h>
#include "pacer.h" // ZeeSDR: files play at their own sample rate
#include "network_path.h" // ZeeSDR: a stored network path is opened on the first start, not at start-up

#define CONCAT(a, b) ((std::string(a) + b).c_str())

SDRPP_MOD_INFO{
    /* Name:            */ "file_source",
    /* Description:     */ "Wav file source module for SDR++",
    /* Author:          */ "Ryzerth",
    /* Version:         */ 0, 1, 1,
    /* Max instances    */ 1
};

ConfigManager config;

namespace {
    // ZeeSDR: settings owner and descriptors (replace the file selector and the "Float32 Mode" checkbox)
    const char* const SOURCE_NAME = "File";
    const char* const OWNER = "source.File";
    const uint32_t MIN_SAMPLE_RATE = 1000;      // ZeeSDR: plausible WAV header range (1 kHz .. 100 MS/s)
    const uint32_t MAX_SAMPLE_RATE = 100000000;

    std::vector<zeesdr::SettingDescriptor> makeDescriptors() {
        zeesdr::SettingDescriptor path;
        path.key = "path";
        path.group = "Recording";
        path.label = "Recording file";
        path.type = zeesdr::SettingType::File;
        path.defaultValue = "";
        path.tier = zeesdr::Tier::Simple;
        path.help = { "A recording of radio signals to play back instead of a live device.",
                      "Pick a .wav IQ recording, for example one saved by SDR++ or ZeeSDR. The frequency it was "
                      "recorded at is read from the file name: a name containing 100000000Hz plays as if the radio "
                      "were tuned to 100 MHz. The sample rate is read from the file itself. The file is checked when "
                      "you press play: if it is missing or not a usable IQ recording, playback does not start and "
                      "you are told why.",
                      "The spectrum, waterfall and audio play the recording instead of live signals, starting over "
                      "when it reaches the end. The centre frequency is fixed to the recording's and cannot be tuned.",
                      "When you want to replay a recording, or try ZeeSDR without a radio plugged in. Stop playback "
                      "first: the file cannot be changed while it plays." };
        path.related = { "float32" };
        path.fileExtensions = { ".wav" }; // ZeeSDR: the shell's file picker shows only .wav files (openFile reads WAV only)

        zeesdr::SettingDescriptor f32;
        f32.key = "float32";
        f32.group = "Recording";
        f32.label = "32-bit float samples";
        f32.type = zeesdr::SettingType::Bool;
        f32.defaultValue = false;
        f32.tier = zeesdr::Tier::Advanced;
        f32.help = { "Read the recording as 32-bit decimal (floating-point) samples instead of 16-bit whole numbers.",
                     "IQ recordings store each sample either as 16-bit integers (the usual format) or as 32-bit "
                     "floating-point numbers. This must match how the file was saved.",
                     "If it does not match the file, playback is loud noise instead of signals. A change takes effect "
                     "the next time playback starts.",
                     "Turn it on only if a recording plays as pure noise and you know it was saved as 32-bit float." };
        f32.related = { "path" };
        return { path, f32 };
    }

    // Paths in settings and configs are UTF-8 (see docs/upstream-sync.md)
    std::filesystem::path fromUtf8(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }
    std::string toUtf8(const std::filesystem::path& p) {
        std::u8string s = p.u8string();
        return std::string(s.begin(), s.end());
    }
}

class FileSourceModule : public ModuleManager::Instance {
public:
    FileSourceModule(std::string name) {
        this->name = name;

        if (core::args["server"].b()) { return; }

        config.acquire();
        std::string path = config.conf["path"];
        float32Mode = config.conf["float32"].get<bool>();
        config.release();

        // ZeeSDR: settings replace menuHandler. Register, then reflect the persisted values.
        // Refused (logged by the registry) only if something else already registered "source.File"
        ownerRegistered = zeesdr::settings().registerOwner(OWNER, makeDescriptors(), [this](const std::string& key, json& value) {
            return onSettingChanged(key, value);
        });
        {
            std::lock_guard<std::mutex> lck(mtx);
            // ZeeSDR: at start-up only a local drive path from the config is opened (allowlist): a UNC or other
            // namespace path would make Windows connect to that host and offer the user's credentials. Anything else
            // is opened by the first start (an explicit user action) instead.
            if (!path.empty() && !zeesdr::isLocalDrivePath(path)) {
                deferredPath = path;
                flog::info("FileSourceModule '{0}': the recording path is not a local drive path; it is opened when the source starts", name);
            }
            else {
                openFile(path);
            }
        }
        if (ownerRegistered) {
            zeesdr::settings().setFromModule(OWNER, "path", path);
            zeesdr::settings().setFromModule(OWNER, "float32", float32Mode.load());
        }

        handler.ctx = this;
        handler.selectHandler = menuSelected;
        handler.deselectHandler = menuDeselected;
        handler.menuHandler = menuHandler;
        handler.startHandler = start;
        handler.stopHandler = stop;
        handler.tuneHandler = tune;
        handler.stream = &stream;
        sigpath::sourceManager.registerSource(SOURCE_NAME, &handler);
    }

    ~FileSourceModule() {
        if (core::args["server"].b()) { return; }
        stop(this);
        sigpath::sourceManager.unregisterSource(SOURCE_NAME);
        if (ownerRegistered) { zeesdr::settings().unregisterOwner(OWNER); } // never another owner's registration
        std::lock_guard<std::mutex> lck(mtx);
        if (reader != NULL) {
            reader->close();
            delete reader;
            reader = NULL;
        }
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
    static void menuSelected(void* ctx) {
        FileSourceModule* _this = (FileSourceModule*)ctx;
        double sr, freq;
        {
            std::lock_guard<std::mutex> lck(_this->mtx);
            _this->selected = true;
            sr = _this->sampleRate;
            freq = _this->centerFreq;
        }
        core::setInputSampleRate(sr);
        sigpath::sourceManager.tune(freq); // ZeeSDR: was tuner::tune(TUNER_MODE_IQ_ONLY, "", ...)
        sigpath::iqFrontEnd.setBuffering(false);
        zeesdr::vfos().setCenterLocked(true); // ZeeSDR: was gui::waterfall.centerFrequencyLocked = true (setter emits FREQUENCY_CHANGED)
        flog::info("FileSourceModule '{0}': Menu Select!", _this->name);
    }

    static void menuDeselected(void* ctx) {
        FileSourceModule* _this = (FileSourceModule*)ctx;
        {
            std::lock_guard<std::mutex> lck(_this->mtx);
            _this->selected = false;
        }
        sigpath::iqFrontEnd.setBuffering(true);
        zeesdr::vfos().setCenterLocked(false); // ZeeSDR: was gui::waterfall.centerFrequencyLocked = false (setter emits FREQUENCY_CHANGED)
        flog::info("FileSourceModule '{0}': Menu Deselect!", _this->name);
    }

    static void start(void* ctx) {
        FileSourceModule* _this = (FileSourceModule*)ctx;
        // ZeeSDR: open a path deferred at start-up now, and apply its rate/centre as selecting it would have. If it
        // fails (share offline), it stays deferred and the next start tries again, until the user picks a path.
        {
            bool apply = false;
            double sr = 0, freq = 0;
            {
                std::lock_guard<std::mutex> lck(_this->mtx);
                if (!_this->running && _this->reader == NULL && !_this->deferredPath.empty()) {
                    const std::string path = _this->deferredPath;
                    _this->openFile(path); // clears deferredPath
                    if (_this->reader == NULL) { _this->deferredPath = path; }
                    apply = _this->selected && _this->reader != NULL;
                    sr = _this->sampleRate;
                    freq = _this->centerFreq;
                }
            }
            if (apply) {
                core::setInputSampleRate(sr);
                sigpath::sourceManager.tune(freq);
            }
        }
        std::lock_guard<std::mutex> lck(_this->mtx);
        if (_this->running) { return; }
        if (_this->reader == NULL) {
            // ZeeSDR: upstream returned silently; report it so zse_start fails with a message the user can act on
            zeesdr::reportSourceStartFailed(SOURCE_NAME, _this->openError.empty() ? "No recording chosen. Pick a .wav file in the Recording file setting." : _this->openError);
            return;
        }
        if ((_this->reader->getBitDepth() == 32) != _this->float32Mode.load()) {
            // ZeeSDR: plays anyway (the header may be wrong), but the result is probably noise
            flog::warn("FileSourceModule '{0}': the recording has {1}-bit samples but the 32-bit float setting is {2}; playback will probably be noise",
                       _this->name, _this->reader->getBitDepth(), _this->float32Mode.load() ? "on" : "off");
        }
        _this->running = true;
        _this->workerThread = _this->float32Mode ? std::thread(floatWorker, _this) : std::thread(worker, _this);
        flog::info("FileSourceModule '{0}': Start!", _this->name);
    }

    static void stop(void* ctx) {
        FileSourceModule* _this = (FileSourceModule*)ctx;
        std::lock_guard<std::mutex> lck(_this->mtx);
        if (!_this->running) { return; }
        if (_this->reader == NULL) { return; }
        _this->stream.stopWriter();
        _this->workerThread.join();
        _this->stream.clearWriteStop();
        _this->running = false;
        _this->reader->rewind();
        flog::info("FileSourceModule '{0}': Stop!", _this->name);
    }

    static void tune(double freq, void* ctx) {
        FileSourceModule* _this = (FileSourceModule*)ctx;
        flog::info("FileSourceModule '{0}': Tune: {1}!", _this->name, freq);
    }

    // ZeeSDR: no menu any more (SourceManager::showSelectedMenu is never called headless)
    static void menuHandler(void* ctx) {}

    // ZeeSDR: settings handler (replaces menuHandler). Runs inside SettingsRegistry::set(); the registry still holds
    // the old value during the call and stores the new one only if this returns true.
    bool onSettingChanged(const std::string& key, const json& value) {
        if (key == "path") {
            const std::string path = value.get<std::string>();
            bool apply;
            double sr, freq;
            {
                std::lock_guard<std::mutex> lck(mtx);
                if (running) { return false; } // the worker is reading the current file
                openFile(path);
                apply = selected && reader != NULL;
                sr = sampleRate;
                freq = centerFreq;
            }
            if (apply) {
                // What upstream's menuHandler did after opening a file. Only while this source is selected, now
                // that the setting can change at any time.
                core::setInputSampleRate(sr);
                sigpath::sourceManager.tune(freq);
            }
            config.acquire();
            config.conf["path"] = path;
            config.release(true);
            return true;
        }
        if (key == "float32") {
            float32Mode = value.get<bool>(); // used at the next start, as upstream's checkbox
            config.acquire();
            config.conf["float32"] = float32Mode.load();
            config.release(true);
            return true;
        }
        return false;
    }

    // ZeeSDR: opens `path` (UTF-8) as the current recording, replacing the previous one (upstream did this in
    // menuHandler). On failure there is no reader and openError says why; start() reports it. Caller holds mtx and
    // has checked !running.
    void openFile(const std::string& path) {
        if (reader != NULL) {
            reader->close();
            delete reader;
            reader = NULL;
        }
        openError.clear();
        deferredPath.clear(); // ZeeSDR: an explicit path (user pick or the first start) replaces a deferred one
        if (path.empty()) { return; }
        try {
            const std::filesystem::path fsPath = fromUtf8(path); // throws on invalid UTF-8
            std::error_code ec;
            if (!std::filesystem::is_regular_file(fsPath, ec)) {
                throw std::runtime_error("Recording not found: " + path + ". Check that the file still exists, or pick another one.");
            }
            reader = new WavReader(fsPath);
            if (!reader->isValid()) {
                throw std::runtime_error("This file is not a WAV recording: " + path + ". Pick a .wav IQ recording.");
            }
            // ZeeSDR: the header is untrusted input; reject what the workers cannot play before it reaches the DSP
            // (a rate under 200 Hz would give the worker a block size of 0 and make it spin).
            if (reader->getChannelCount() != 2) {
                throw std::runtime_error("This recording has " + std::to_string(reader->getChannelCount()) + " channel(s), but an IQ recording needs exactly 2 (I and Q). It is probably an ordinary audio file: " + path);
            }
            if (reader->getBitDepth() != 16 && reader->getBitDepth() != 32) {
                throw std::runtime_error("This recording uses " + std::to_string(reader->getBitDepth()) + "-bit samples; only 16-bit and 32-bit float recordings can be played: " + path);
            }
            // ZeeSDR: 16-bit must be integer PCM (format 1) and 32-bit must be IEEE float (format 3); the workers read
            // exactly those, so a 32-bit integer or a compressed file would play as loud noise
            if (reader->getBitDepth() == 16 && reader->getSampleType() != 1) {
                throw std::runtime_error("This recording's 16-bit samples are compressed or in an unusual format; only uncompressed 16-bit and 32-bit floating-point recordings can be played: " + path);
            }
            if (reader->getBitDepth() == 32 && reader->getSampleType() != 3) {
                throw std::runtime_error("This recording uses 32-bit whole-number samples; only 16-bit and 32-bit floating-point recordings can be played: " + path);
            }
            if (reader->getSampleRate() < MIN_SAMPLE_RATE || reader->getSampleRate() > MAX_SAMPLE_RATE) {
                throw std::runtime_error("The recording's sample rate (" + std::to_string(reader->getSampleRate()) + " Hz) is outside what can be played (1 kHz to 100 MHz). The file may be damaged: " + path);
            }
            sampleRate = reader->getSampleRate();
            centerFreq = getFrequency(toUtf8(fsPath.filename()));
            if (!std::isfinite(centerFreq)) { // ZeeSDR: an absurdly long number in the name overflows atof
                flog::warn("FileSourceModule '{0}': frequency in file name is out of range, using 0 Hz", name);
                centerFreq = 0;
            }
        }
        catch (const std::exception& e) {
            if (reader != NULL) {
                reader->close();
                delete reader;
                reader = NULL;
            }
            openError = e.what();
            flog::error("FileSourceModule '{0}': {1}", name, openError);
        }
    }

    static void worker(void* ctx) {
        FileSourceModule* _this = (FileSourceModule*)ctx;
        double sampleRate = std::max(_this->reader->getSampleRate(), (uint32_t)1);
        int blockSize = std::min((int)(sampleRate / 200.0f), (int)STREAM_BUFFER_SIZE);
        int16_t* inBuf = new int16_t[blockSize * 2](); // ZeeSDR: zero-initialised
        zeesdr::Pacer pacer(sampleRate);

        while (true) {
            _this->reader->readSamples(inBuf, blockSize * 2 * sizeof(int16_t));
            volk_16i_s32f_convert_32f((float*)_this->stream.writeBuf, inBuf, 32768.0f, blockSize * 2);
            if (!_this->stream.swap(blockSize)) { break; };
            pacer.pace(blockSize);
        }

        delete[] inBuf;
    }

    static void floatWorker(void* ctx) {
        FileSourceModule* _this = (FileSourceModule*)ctx;
        double sampleRate = std::max(_this->reader->getSampleRate(), (uint32_t)1);
        int blockSize = std::min((int)(sampleRate / 200.0f), (int)STREAM_BUFFER_SIZE);
        dsp::complex_t* inBuf = new dsp::complex_t[blockSize]();
        zeesdr::Pacer pacer(sampleRate);

        while (true) {
            _this->reader->readSamples(_this->stream.writeBuf, blockSize * sizeof(dsp::complex_t));
            // ZeeSDR: the file is untrusted input; a NaN or infinity would poison every filter and the FFT downstream
            float* f = (float*)_this->stream.writeBuf;
            for (int i = 0; i < blockSize * 2; i++) {
                if (!std::isfinite(f[i])) { f[i] = 0.0f; }
            }
            if (!_this->stream.swap(blockSize)) { break; };
            pacer.pace(blockSize);
        }

        delete[] inBuf;
    }

    double getFrequency(std::string filename) {
        std::regex expr("[0-9]+Hz");
        std::smatch matches;
        std::regex_search(filename, matches, expr);
        if (matches.empty()) { return 0; }
        std::string freqStr = matches[0].str();
        return std::atof(freqStr.substr(0, freqStr.size() - 2).c_str());
    }

    std::string name;
    bool ownerRegistered = false; // ZeeSDR: registerOwner(OWNER) succeeded
    dsp::stream<dsp::complex_t> stream;
    SourceManager::SourceHandler handler;
    WavReader* reader = NULL;
    bool running = false;
    bool enabled = true;
    float sampleRate = 1000000;
    std::thread workerThread;

    double centerFreq = 100000000;

    std::atomic<bool> float32Mode = false; // ZeeSDR: atomic, set by the settings handler on any thread

    // ZeeSDR: guards reader, sampleRate, centerFreq, running, selected, openError and deferredPath between the settings
    // handler, the source handlers and the destructor, which may now run on different threads. Not held while calling
    // core::setInputSampleRate or sourceManager.tune (they call back into the source).
    std::mutex mtx;
    std::string openError;
    std::string deferredPath; // ZeeSDR: config path that is not a local drive path, opened by the first start (see isLocalDrivePath)
    bool selected = false;
};

MOD_EXPORT void _INIT_() {
    json def = json({});
    def["path"] = "";
    def["float32"] = false; // ZeeSDR: persisted too (upstream kept it for the session only)
    config.setPath(core::args["root"].s() + "/file_source_config.json");
    config.load(def);
    // ZeeSDR: repair missing keys and wrong types (older or hand-edited configs) so the constructor cannot throw
    config.acquire();
    if (!config.conf.is_object()) { config.conf = def; }
    if (!config.conf["path"].is_string()) { config.conf["path"] = ""; }
    if (!config.conf["float32"].is_boolean()) { config.conf["float32"] = false; }
    config.release(true);
    config.enableAutoSave();
}

MOD_EXPORT void* _CREATE_INSTANCE_(std::string name) {
    return new FileSourceModule(name);
}

MOD_EXPORT void _DELETE_INSTANCE_(void* instance) {
    delete (FileSourceModule*)instance;
}

MOD_EXPORT void _END_() {
    config.disableAutoSave();
    config.save();
}
