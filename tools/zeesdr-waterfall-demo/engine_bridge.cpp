// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine_bridge.h"

#include "support/iq_wav.h"

#include <windows.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <random>
#include <system_error>

using nlohmann::json;
namespace fs = std::filesystem;

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n > 0 ? n : 0), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

namespace {

constexpr auto kStartTimeout = std::chrono::seconds(120);         // zse_init + writing the synth file + zse_start
constexpr auto kSelfTestStartTimeout = std::chrono::seconds(40);  // + the 60 s self-test, inside CTest's 120 s
constexpr auto kWorkerJoinTimeout = std::chrono::seconds(20);
constexpr size_t kMaxVfoEvents = 1024;

std::string zseError() {
    const char* e = zse_last_error();
    return e ? std::string(e) : std::string();
}

// The engine's (buf, cap, needed) convention, looping while the result grows.
template <class F>
bool fetchJson(F&& call, std::string& out) {
    size_t needed = 0;
    std::string buf(256, '\0');
    for (int attempt = 0; attempt < 8; ++attempt) {
        const zse_status st = call(buf.data(), buf.size(), &needed);
        if (st == ZSE_OK) {
            out.assign(buf.c_str());
            return true;
        }
        if (st != ZSE_ERR_BUFFER_TOO_SMALL) return false;
        buf.assign(needed + 64, '\0');
    }
    return false;
}

void logErr(const std::string& s) {
    std::fprintf(stderr, "zeesdr-waterfall-demo: %s\n", s.c_str());
    std::fflush(stderr);
}

// A zse_* call that never returns holds the engine API mutex, so neither zse_stop/zse_shutdown nor the worker's join
// would come back, and abandoning the worker would leave it using freed objects. Report and terminate instead.
[[noreturn]] void terminateNow(const std::string& why, UINT code) {
    std::fprintf(stdout, "%s\n", why.c_str());
    std::fprintf(stderr, "zeesdr-waterfall-demo: %s; terminating\n", why.c_str());
    std::fflush(stdout);
    std::fflush(stderr);
    TerminateProcess(GetCurrentProcess(), code);
    std::abort();  // not reached
}

// Mirrors zsdrIsBackupStamp (engine/sdrpp/core/src/config.cpp): exactly YYYYMMDD-HHMMSS, 15 characters.
bool isBackupStamp(const std::wstring& s) {
    if (s.size() != 15 || s[8] != L'-') return false;
    for (size_t i = 0; i < s.size(); ++i)
        if (i != 8 && (s[i] < L'0' || s[i] > L'9')) return false;
    return true;
}

// The engine's own files in its config directory, by exact name: config.json, the save's temp file config.json.tmp
// (ConfigManager::save writes "<file>.tmp" and renames it) and the corrupt backups "config.json.corrupt-<stamp>".
// Nothing else ("config.json.bak", "config.json.corrupt-keep" belong to the user). Regular files only, not
// recursive, never a directory or a link's target: --config may be any directory the user names.
bool isEngineConfigFile(const std::wstring& name) {
    static const std::wstring kBackup = L"config.json.corrupt-";
    return name == L"config.json" || name == L"config.json.tmp" ||
           (name.rfind(kBackup, 0) == 0 && isBackupStamp(name.substr(kBackup.size())));
}

bool deleteEngineConfigFiles(const fs::path& dir, std::string& err) {
    std::error_code ec;
    if (!fs::exists(dir, ec)) return true;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code sec;
        const fs::file_status st = it->symlink_status(sec);
        if (sec || !fs::is_regular_file(st) || !isEngineConfigFile(it->path().filename().wstring())) continue;
        if (!fs::remove(it->path(), sec) && sec) {
            err = "cannot delete " + narrow(it->path().wstring()) + ": " + sec.message();
            return false;
        }
    }
    if (ec) {
        err = "cannot list the config directory " + narrow(dir.wstring()) + ": " + ec.message();
        return false;
    }
    return true;
}

// The demo's synthetic recording: 1,024,000 S/s, 6 s, 16-bit, (FM +200 kHz + FM -100 kHz + AM -300 kHz + USB +350 kHz)
// x 0.4, plus a fixed-seed Gaussian noise floor (about -90 dBFS per FFT bin at the engine's default 65536-point FFT).
// file_source takes the centre frequency from the file name ("<centre>Hz": the first digits followed by "Hz") and
// loops the file (WavReader::readSamples rewinds at the end). The "_noise1" suffix retires cached noiseless files of
// the same size; bump it whenever the content changes.
constexpr uint32_t kSynthRate = 1024000;
constexpr double kSynthSeconds = 6.0;
constexpr float kSynthNoiseSigma = 0.013f;  // per I/Q component, full scale = 1

fs::path synthPath() {
    wchar_t buf[MAX_PATH + 1];
    const DWORD n = GetTempPathW(MAX_PATH + 1, buf);
    std::error_code ec;
    fs::path dir = (n > 0 && n <= MAX_PATH) ? fs::path(std::wstring(buf, n)) : fs::temp_directory_path(ec);
    return dir / L"zeesdr-demo_100000000Hz_noise1.wav";
}

bool ensureSynthFile(const fs::path& path, std::string& err) {
    const uintmax_t samples = static_cast<uintmax_t>(kSynthRate * kSynthSeconds);
    const uintmax_t expected = 44 + samples * 4;  // 44-byte header, 2 channels x 16 bit
    std::error_code ec;
    if (fs::exists(path, ec) && fs::file_size(path, ec) == expected && !ec) return true;  // reused when the size matches
    try {
        std::vector<std::complex<float>> sum(static_cast<size_t>(samples));
        auto add = [&](std::vector<std::complex<float>>&& v) {
            const size_t n = std::min(sum.size(), v.size());
            for (size_t i = 0; i < n; ++i) sum[i] += v[i];
        };
        add(zeesdr::test::makeFmTone(kSynthRate, 1000.0, 75000.0, kSynthSeconds, 200000.0));
        add(zeesdr::test::makeFmTone(kSynthRate, 1000.0, 75000.0, kSynthSeconds, -100000.0));
        add(zeesdr::test::makeAmTone(kSynthRate, 1000.0, kSynthSeconds, -300000.0));
        add(zeesdr::test::makeUsbTone(kSynthRate, 1000.0, kSynthSeconds, 350000.0));
        std::mt19937 rng(0x2E5DA7u);
        std::normal_distribution<float> noise(0.0f, kSynthNoiseSigma);
        for (auto& s : sum) s = s * 0.4f + std::complex<float>(noise(rng), noise(rng));
        // Written beside the target under a per-process name and renamed over it, so a concurrent run never reads a
        // half-written file.
        fs::path tmp = path;
        tmp += L".tmp-" + std::to_wstring(GetCurrentProcessId());
        zeesdr::test::writeIqWav(tmp, sum, kSynthRate, false);
        fs::rename(tmp, path, ec);
        if (ec) {
            fs::remove(tmp, ec);
            std::error_code ec2;
            if (!(fs::exists(path, ec2) && fs::file_size(path, ec2) == expected)) {
                err = "cannot place the synthetic IQ file at " + narrow(path.wstring());
                return false;
            }
        }
    } catch (const std::exception& e) {
        err = std::string("cannot write the synthetic IQ file: ") + e.what();
        return false;
    }
    return true;
}

std::string jsonQuote(const std::string& s) { return json(s).dump(); }

}  // namespace

EngineBridge::EngineBridge(zsr_renderer* r) : r_(r) {
    zse_set_event_callback(&EngineBridge::engineEventThunk, this);
    worker_ = std::thread([this] { workerLoop(); });
}

EngineBridge::~EngineBridge() { stop(); }

void EngineBridge::engineEventThunk(zse_event_type type, const char* owner, const char* payload, void* user) {
    // owner and payload are valid only during the callback: copied into std::strings here.
    static_cast<EngineBridge*>(user)->onEngineEvent(type, owner ? owner : "", payload ? payload : "{}");
}

void EngineBridge::post(std::function<void()> job) {
    {
        std::lock_guard<std::mutex> lk(qm_);
        if (quit_) return;
        jobs_.push_back(std::move(job));
    }
    qcv_.notify_one();
}

void EngineBridge::workerLoop() {
    for (;;) {
        std::function<void()> job;
        std::optional<std::pair<double, double>> view;
        {
            std::unique_lock<std::mutex> lk(qm_);
            qcv_.wait(lk, [&] { return quit_ || pendingView_ || !jobs_.empty(); });
            if (quit_) break;
            if (pendingView_) {
                view = pendingView_;
                pendingView_.reset();
            } else {
                job = std::move(jobs_.front());
                jobs_.pop_front();
            }
        }
        if (view) {
            if (zse_set_view(view->first, view->second) != ZSE_OK) logErr("zse_set_view: " + zseError());
        } else if (job) {
            job();
        }
    }
    // The engine is shut down on this thread, the one zse_init ran on (final review item 17): engine objects with thread
    // affinity are created and destroyed on one thread. The audio sink's RtAudio calls CoInitialize in its constructor
    // and CoUninitialize in its destructor; destroyed on the host's UI thread, that CoUninitialize would undo the UI
    // thread's own COM initialisation. zse_shutdown delivers the queued events (still forwarded to the live renderer);
    // post() refuses new work by now.
    if (engineInitialised_) {
        zse_stop();
        zse_shutdown();
    }
    std::lock_guard<std::mutex> lk(qm_);
    workerDone_ = true;
    qcv_.notify_all();
}

bool EngineBridge::start(const DemoOptions& o, std::string& err) {
    struct Result {
        std::mutex m;
        std::condition_variable cv;
        bool done = false, ok = false;
        std::string err;
    };
    auto res = std::make_shared<Result>();  // shared: the job may outlive a timed-out start()
    post([this, o, res] {
        std::string e;
        bool ok = false;
        do {
            // R12: the self-test starts from a fresh engine config, so no vfoOffsets saved by an earlier run move the VFO.
            // Only the engine's own files go; never a directory or anything else (--config may be any directory).
            stage_ = "deleting the engine config files";
            if (o.selfTest && !deleteEngineConfigFiles(fs::path(widen(o.configDir)), e)) break;
            {
                std::error_code ec;
                fs::create_directories(fs::path(widen(o.configDir)), ec);
            }
            stage_ = "zse_init";
            if (zse_init(o.configDir.c_str(), o.modulesDir.c_str()) != ZSE_OK) { e = "zse_init: " + zseError(); break; }
            engineInitialised_ = true;

            stage_ = "selecting the source";
            std::string srcJson;
            if (!fetchJson([](char* b, size_t c, size_t* n) { return zse_list_sources(b, c, n); }, srcJson)) {
                e = "zse_list_sources: " + zseError();
                break;
            }
            std::set<std::string> sources;
            if (json j = json::parse(srcJson, nullptr, false); j.is_array())
                for (const auto& s : j)
                    if (s.is_string()) sources.insert(s.get<std::string>());
            {
                std::lock_guard<std::mutex> lk(m_);
                sources_ = sources;
            }

            // Source: --source wins, then --file (File), then --synth (File), then the engine's start-up pick.
            std::string selected;
            {
                std::string sel;
                if (fetchJson([](char* b, size_t c, size_t* n) { return zse_get_selected_source(b, c, n); }, sel))
                    if (json j = json::parse(sel, nullptr, false); j.is_string()) selected = j.get<std::string>();
            }
            std::string source = o.source;
            if (source.empty() && (!o.file.empty() || o.synth)) source = "File";
            if (source.empty()) source = selected.empty() ? "File" : selected;
            if (o.synth && source != "File") logErr("--synth ignored: --source " + source + " is not the File source");
            if (source != selected && zse_select_source(source.c_str()) != ZSE_OK) {
                e = "selecting source " + source + ": " + zseError();
                break;
            }
            if (source == "File") {
                std::string path = o.file;
                bool useSynth = o.synth && o.file.empty();
                if (path.empty() && !useSynth) {
                    std::string cur;
                    fetchJson([](char* b, size_t c, size_t* n) { return zse_get_value("source.File", "path", b, c, n); },
                              cur);
                    json j = json::parse(cur, nullptr, false);
                    if (!j.is_string() || j.get<std::string>().empty()) useSynth = true;  // File with no path
                }
                if (useSynth) {
                    stage_ = "writing the synthetic IQ file";
                    const fs::path p = synthPath();
                    if (!ensureSynthFile(p, e)) break;
                    path = narrow(p.wstring());
                    if (zse_set_value("source.File", "float32", "false") != ZSE_OK)
                        logErr("source.File float32: " + zseError());
                }
                if (!path.empty() && zse_set_value("source.File", "path", jsonQuote(path).c_str()) != ZSE_OK) {
                    e = "source.File path: " + zseError();
                    break;
                }
            }
            if (o.haveFreq) {
                const zse_status st = zse_tune(o.freqHz);
                if (st == ZSE_ERR_REJECTED) logErr("--freq ignored: the source has a fixed centre (" + zseError() + ")");
                else if (st != ZSE_OK) { e = "zse_tune: " + zseError(); break; }
            }
            {
                std::lock_guard<std::mutex> lk(m_);
                status_.source = source;
            }
            stage_ = "reading the initial engine state";
            refreshFromEngine();  // the initial FFT ring, VFOs, view, centre and VFO modes
            stage_ = "zse_start";
            if (zse_start() != ZSE_OK) { e = "zse_start (" + source + "): " + zseError(); break; }
            int running = 0;
            zse_is_running(&running);
            {
                std::lock_guard<std::mutex> lk(m_);
                status_.running = running != 0;
            }
            ok = true;
        } while (false);
        stage_ = "done";
        std::lock_guard<std::mutex> lk(res->m);
        res->done = true;
        res->ok = ok;
        res->err = e;
        res->cv.notify_all();
    });
    const auto limit = o.selfTest ? kSelfTestStartTimeout : kStartTimeout;
    std::unique_lock<std::mutex> lk(res->m);
    if (!res->cv.wait_for(lk, limit, [&] { return res->done; })) {
        // A zse_* call (or the synth file) is stuck on the worker. Nothing past it can be shut down cleanly: the
        // engine API mutex is held, and the worker must not outlive this object. Report and terminate.
        const long long secs = std::chrono::duration_cast<std::chrono::seconds>(limit).count();
        const std::string why = std::string(o.selfTest ? "self-test: FAIL: " : "") +
                                "engine start-up did not finish within " + std::to_string(secs) +
                                " s (stuck in: " + stage_.load() + ")";
        terminateNow(why, o.selfTest ? 3 : 4);
    }
    err = res->err;
    return res->ok;
}

void EngineBridge::attachRing() {
    const zse_fft_ring* ring = nullptr;
    if (zse_fft_attach(&ring) == ZSE_OK && ring) {
        if (zsr_attach_ring(r_, ring) != ZSR_OK) logErr(std::string("zsr_attach_ring: ") + zsr_last_error());
        // The band before the first SAMPLE_RATE_CHANGED: the newest frame's span, read with the ring's seqlock protocol
        // (fft_ring.h: atomic write_seq, then seq even and unchanged around the field; final review item 14d).
        auto load64 = [](const volatile int64_t& v, std::memory_order o) {
            return std::atomic_ref<int64_t>(const_cast<int64_t&>(v)).load(o);  // loads only: the engine writes the ring
        };
        const int64_t seq = load64(ring->write_seq, std::memory_order_acquire);
        if (seq >= 0) {
            const zse_fft_slot_header* slot = zse_fft_slot(ring, seq);
            const int64_t s1 = load64(slot->seq, std::memory_order_acquire);
            const double sr =
                std::atomic_ref<double>(const_cast<double&>(slot->sample_rate)).load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            const int64_t s2 = load64(slot->seq, std::memory_order_relaxed);
            if (s1 == 2 * seq + 2 && s2 == s1) {
                std::lock_guard<std::mutex> lk(m_);
                if (bandHz_ <= 0 && std::isfinite(sr) && sr > 0) bandHz_ = sr;
            }
        }
    } else if (!stopped_) {
        logErr("zse_fft_attach: " + zseError());
    }
}

void EngineBridge::refreshFromEngine() {
    attachRing();
    std::string vfos;
    if (fetchJson([](char* b, size_t c, size_t* n) { return zse_list_vfos(b, c, n); }, vfos)) {
        if (zsr_set_vfos_json(r_, vfos.c_str()) != ZSR_OK) logErr(std::string("zsr_set_vfos_json: ") + zsr_last_error());
        std::vector<std::string> names;
        json j = json::parse(vfos, nullptr, false);
        {
            std::lock_guard<std::mutex> lk(m_);
            vfos_.clear();
        }
        if (j.is_array()) {
            for (const auto& v : j) {
                noteVfoJson(v.dump(), false);
                if (v.is_object() && v.contains("name") && v["name"].is_string())
                    names.push_back(v["name"].get<std::string>());
            }
        }
        for (const auto& n : names) {
            std::string mode;  // the chip label: the VFO owner's "mode" (Radio: "WFM", "NFM", ...)
            if (fetchJson([&](char* b, size_t c, size_t* nd) { return zse_get_value(n.c_str(), "mode", b, c, nd); },
                          mode))
                applyLabel(n, mode);
        }
    }
    double off = 0, span = 0;
    if (zse_get_view(&off, &span) == ZSE_OK) {
        {
            std::lock_guard<std::mutex> lk(m_);
            viewOffsetHz_ = off;
            viewSpanHz_ = span;
        }
        if (std::isfinite(off) && std::isfinite(span) && span > 0) zsr_set_view(r_, off, span, 0);
    }
    double hz = 0;
    int locked = 0;
    if (zse_get_center_frequency(&hz, &locked) == ZSE_OK) {
        {
            std::lock_guard<std::mutex> lk(m_);
            status_.centerHz = hz;
        }
        zsr_set_center_frequency(r_, hz, locked);
    }
}

void EngineBridge::applyLabel(const std::string& vfo, const std::string& modeJson) {
    json j = json::parse(modeJson, nullptr, false);
    if (!j.is_string()) return;
    const std::string label = j.get<std::string>();
    const zsr_status st = zsr_set_vfo_label(r_, vfo.c_str(), label.c_str());
    if (st != ZSR_OK && st != ZSR_ERR_NOT_FOUND) logErr(std::string("zsr_set_vfo_label: ") + zsr_last_error());
}

void EngineBridge::noteVfoJson(const std::string& objJson, bool fromEvent) {
    json v = json::parse(objJson, nullptr, false);
    if (!v.is_object() || !v.contains("name") || !v["name"].is_string()) return;
    const std::string name = v["name"].get<std::string>();
    auto num = [&](const char* k) { return v.contains(k) && v[k].is_number() ? v[k].get<double>() : 0.0; };
    auto flag = [&](const char* k) { return v.contains(k) && v[k].is_boolean() && v[k].get<bool>(); };
    std::lock_guard<std::mutex> lk(m_);
    if (flag("removed")) {
        vfos_.erase(name);
        return;
    }
    VfoInfo info;
    info.offsetHz = num("offsetHz");
    info.bandwidthHz = num("bandwidthHz");
    info.snapInterval = num("snapInterval");
    info.selected = flag("selected");
    vfos_[name] = info;
    if (fromEvent) {
        vfoEvents_.push_back({name, info.offsetHz, ++vfoSerial_, tunesPosted_});
        if (vfoEvents_.size() > kMaxVfoEvents) vfoEvents_.pop_front();
    }
}

void EngineBridge::onEngineEvent(zse_event_type type, const std::string& owner, const std::string& payload) {
    // Engine dispatcher thread. zsr_* calls here only latch state (never block); zse_* work goes to the worker.
    auto parse = [&]() { return json::parse(payload, nullptr, false); };
    auto num = [](const json& j, const char* k) {
        return j.contains(k) && j[k].is_number() ? j[k].get<double>() : std::nan("");
    };
    switch (type) {
    case ZSE_EVT_FFT_RING_CHANGED:
        // zse_fft_attach takes no API lock. Events raised inside zse_init arrive before it has returned (the engine is not
        // running yet) and those drained by zse_shutdown after it: both are skipped. The start-up job attaches the newest
        // ring after zse_init (refreshFromEngine), so nothing is missed.
        if (engineInitialised_.load() && !stopped_.load()) attachRing();
        break;
    case ZSE_EVT_VIEW_CHANGED: {
        json j = parse();
        if (!j.is_object()) break;
        const double off = num(j, "offsetHz"), span = num(j, "spanHz");
        if (!(std::isfinite(off) && std::isfinite(span) && span > 0)) break;
        {
            std::lock_guard<std::mutex> lk(m_);
            viewOffsetHz_ = off;
            viewSpanHz_ = span;
        }
        zsr_set_view(r_, off, span, 1);
        break;
    }
    case ZSE_EVT_VFO_CHANGED:
        if (zsr_apply_vfo_event_json(r_, payload.c_str()) != ZSR_OK) {
            ++vfoApplyFailures_;
            logErr(std::string("zsr_apply_vfo_event_json: ") + zsr_last_error());
        }
        noteVfoJson(payload, true);
        break;
    case ZSE_EVT_FREQUENCY_CHANGED: {
        json j = parse();
        if (!j.is_object()) break;
        const double hz = num(j, "hz");
        if (!std::isfinite(hz)) break;
        const bool locked = j.contains("locked") && j["locked"].is_boolean() && j["locked"].get<bool>();
        {
            std::lock_guard<std::mutex> lk(m_);
            status_.centerHz = hz;
        }
        zsr_set_center_frequency(r_, hz, locked ? 1 : 0);
        break;
    }
    case ZSE_EVT_SAMPLE_RATE_CHANGED: {
        json j = parse();
        if (!j.is_object()) break;
        const double eff = num(j, "effectiveSampleRate");
        if (!(std::isfinite(eff) && eff > 0)) break;
        {
            std::lock_guard<std::mutex> lk(m_);
            bandHz_ = eff;
        }
        zsr_set_sample_rate(r_, eff);
        break;
    }
    case ZSE_EVT_SETTING_CHANGED: {
        bool isVfo;
        {
            std::lock_guard<std::mutex> lk(m_);
            isVfo = vfos_.count(owner) != 0;
        }
        if (!isVfo) break;
        json j = parse();
        if (j.is_object() && j.contains("key") && j["key"] == "mode" && j.contains("value"))
            applyLabel(owner, j["value"].dump());
        break;
    }
    case ZSE_EVT_EVENTS_DROPPED:
        logErr("engine events dropped (" + payload + "); re-reading the engine state");
        post([this] { refreshFromEngine(); });
        break;
    case ZSE_EVT_SOURCE_STARTED: {
        std::lock_guard<std::mutex> lk(m_);
        status_.source = owner;
        status_.running = true;
        status_.deviceLost = false;
        break;
    }
    case ZSE_EVT_SOURCE_STOPPED: {
        std::lock_guard<std::mutex> lk(m_);
        status_.running = false;
        break;
    }
    case ZSE_EVT_DEVICE_LOST: {
        // R12: only a source's own DEVICE_LOST (owner = a bare name from zse_list_sources) marks the device lost. The
        // audio sink reports an output device it cannot open as "sink.<stream>.Audio" (e.g. no audio device on CI);
        // that stream keeps running silently, so it is only logged.
        bool isSource;
        {
            std::lock_guard<std::mutex> lk(m_);
            isSource = sources_.count(owner) != 0;
            if (isSource) status_.deviceLost = true;
        }
        logErr(std::string(isSource ? "device lost: " : "note: ") + owner + " reported DEVICE_LOST " + payload);
        break;
    }
    case ZSE_EVT_LOG: {
        json j = parse();
        if (j.is_object() && j.contains("message") && j["message"].is_string())
            logErr("engine: " + j["message"].get<std::string>());
        break;
    }
    default:
        break;
    }
}

void EngineBridge::onRendererRequest(const zsr_request& req) {
    // Render thread (offscreen: the zsr_render_frame caller). Copy and post; never block.
    if (!requestsOpen_) return;
    const std::string vfo(req.vfo, strnlen(req.vfo, sizeof req.vfo));
    const double a = req.a, b = req.b;
    switch (req.kind) {
    case ZSR_REQ_VIEW: {
        {
            std::lock_guard<std::mutex> lk(qm_);
            if (quit_) return;
            pendingView_ = std::make_pair(a, b);  // coalesced: only the latest pending VIEW is kept
        }
        qcv_.notify_one();
        break;
    }
    case ZSR_REQ_TUNE: {
        {
            std::lock_guard<std::mutex> lk(m_);
            ++tunesPosted_;
        }
        post([vfo, a] {
            if (zse_tune_vfo(vfo.empty() ? nullptr : vfo.c_str(), a) != ZSE_OK)
                logErr("zse_tune_vfo(" + (vfo.empty() ? std::string("centre") : vfo) + "): " + zseError());
        });
        break;
    }
    case ZSR_REQ_VFO_OFFSET:
        post([vfo, a] {
            if (zse_vfo_set_offset(vfo.c_str(), a) != ZSE_OK) logErr("zse_vfo_set_offset(" + vfo + "): " + zseError());
        });
        break;
    case ZSR_REQ_VFO_BANDWIDTH:
        post([this, vfo, a, b] {
            if (zse_vfo_set_bandwidth(vfo.c_str(), a) != ZSE_OK)
                logErr("zse_vfo_set_bandwidth(" + vfo + "): " + zseError());
            // An edge drag moves the reference point too (lower/upper-referenced VFOs, or the opposite edge).
            VfoInfo info;
            const bool known = this->vfo(vfo, info);
            if (std::isfinite(b) && (!known || std::abs(info.offsetHz - b) > 0.5) &&
                zse_vfo_set_offset(vfo.c_str(), b) != ZSE_OK)
                logErr("zse_vfo_set_offset(" + vfo + "): " + zseError());
        });
        break;
    default:
        break;
    }
}

void EngineBridge::stop() {
    if (stopped_.exchange(true)) return;
    requestsOpen_ = false;
    bool joined = false;
    {
        std::unique_lock<std::mutex> lk(qm_);
        quit_ = true;
        jobs_.clear();
        pendingView_.reset();
        qcv_.notify_all();
        // The worker finishes its job, then runs zse_stop + zse_shutdown itself (workerLoop). A zse_* call in flight can
        // block for seconds (the engine bounds it); never wait forever.
        joined = qcv_.wait_for(lk, kWorkerJoinTimeout, [&] { return workerDone_; });
    }
    if (!joined) terminateNow("the engine worker did not finish within 20 s (a zse_* call is stuck)", 4);
    if (worker_.joinable()) worker_.join();
    zse_set_event_callback(nullptr, nullptr);
}

EngineBridge::Status EngineBridge::status() const {
    std::lock_guard<std::mutex> lk(m_);
    return status_;
}

bool EngineBridge::vfo(const std::string& name, VfoInfo& out) const {
    std::lock_guard<std::mutex> lk(m_);
    auto it = vfos_.find(name);
    if (it == vfos_.end()) return false;
    out = it->second;
    return true;
}

bool EngineBridge::viewInBand(double& offsetHz, double& spanHz) const {
    std::lock_guard<std::mutex> lk(m_);
    const double band = bandHz_;
    if (!(band > 0)) return false;
    double off = viewOffsetHz_, span = viewSpanHz_;
    if (!std::isfinite(off) || !std::isfinite(span) || span <= 0 || span >= band) {
        off = 0;
        span = band;
    }
    const double lim = band / 2 - span / 2;
    offsetHz = std::max(-lim, std::min(lim, off));
    spanHz = span;
    return true;
}

uint64_t EngineBridge::tuneRequestsPosted() const {
    std::lock_guard<std::mutex> lk(m_);
    return tunesPosted_;
}

uint64_t EngineBridge::vfoEventSerial() const {
    std::lock_guard<std::mutex> lk(m_);
    return vfoSerial_;
}

bool EngineBridge::sawVfoEvent(const std::string& name, uint64_t afterSerial, uint64_t minTunes, double targetHz,
                               double tolHz) const {
    std::lock_guard<std::mutex> lk(m_);
    for (const auto& e : vfoEvents_)
        if (e.name == name && e.serial > afterSerial && e.tunesAtReceipt >= minTunes &&
            std::abs(e.offsetHz - targetHz) <= tolHz)
            return true;
    return false;
}
