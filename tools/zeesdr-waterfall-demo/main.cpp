// SPDX-License-Identifier: GPL-3.0-or-later
// zeesdr-waterfall-demo: a Win32 window hosting zeesdr_render.dll, fed by the engine through EngineBridge.
//   zeesdr-waterfall-demo [--source NAME] [--file PATH] [--synth] [--freq HZ] [--config DIR] [--modules DIR]
//                         [--adapter warp|default|N] [--bandplan PATH] [--bookmarks PATH] [--palette-json PATH]
//                         [--max-fps N] [--stats] [--offscreen] [--self-test SECONDS]
// Threads: the UI thread (window, or the offscreen frame loop) owns the renderer (zsr_create/zsr_recover/zsr_destroy);
// the renderer's callback runs on its render thread (offscreen: the UI thread); engine events arrive on the engine
// dispatcher thread; every zse_* call runs on the bridge's worker thread.
// Shutdown order: renderer callbacks stop -> the worker runs zse_stop + zse_shutdown (the thread that ran zse_init) and
// exits -> zsr_destroy. Every wait is bounded.
#include "crash_report.h"
#include "engine_bridge.h"
#include "no_audio_seam.h"

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>  // CommandLineToArgvW

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr UINT WM_APP_RECOVER = WM_APP + 1;  // ZSR_REQ_DEVICE_LOST: zsr_recover on the creating (UI) thread
constexpr UINT WM_APP_CURSOR = WM_APP + 2;   // ZSR_REQ_CURSOR changed
constexpr UINT_PTR kTimerStats = 1, kTimerSelfTest = 2;
constexpr uint32_t kMousePointerId = 1;
constexpr int kExitOk = 0, kExitStartup = 2, kExitSelfTestFailed = 3;
constexpr double kSynthTargetHz = 200000.0;  // the FM carrier the self-test double-clicks
constexpr double kPreTuneHz = -100000.0;
constexpr int kOffscreenW = 1024, kOffscreenH = 640;

int64_t qpcNs() {
    // As the engine's FFT ring timestamps (fft_ring.cpp nowNs): (c / f) * 1e9 + (c % f) * 1e9 / f.
    LARGE_INTEGER c, f;
    QueryPerformanceCounter(&c);
    QueryPerformanceFrequency(&f);
    const uint64_t cu = static_cast<uint64_t>(c.QuadPart), fu = static_cast<uint64_t>(f.QuadPart);
    return static_cast<int64_t>((cu / fu) * 1000000000ull + (cu % fu) * 1000000000ull / fu);
}
int64_t qpcUs() { return qpcNs() / 1000; }

void out(const std::string& s) {
    std::fwrite(s.data(), 1, s.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}
void err(const std::string& s) {
    std::fprintf(stderr, "zeesdr-waterfall-demo: %s\n", s.c_str());
    std::fflush(stderr);
}

std::string envVar(const wchar_t* name) {
    std::wstring buf(32768, L'\0');
    const DWORD n = GetEnvironmentVariableW(name, buf.data(), static_cast<DWORD>(buf.size()));
    if (n == 0 || n >= buf.size()) return {};
    buf.resize(n);
    return narrow(buf);
}

fs::path exeDir() {
    std::wstring buf(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    buf.resize(n);
    return fs::path(buf).parent_path();
}

fs::path u8path(const std::string& s) { return fs::path(widen(s)); }
std::string pathUtf8(const fs::path& p) { return narrow(p.wstring()); }

bool readFile(const std::string& path, std::string& text, std::string& why) {
    constexpr uintmax_t kMaxBytes = 8u * 1024 * 1024;
    // The size first (final review item 14a): a huge file is refused without reading it into memory.
    std::error_code ec;
    const uintmax_t size = fs::file_size(u8path(path), ec);
    if (ec) { why = "cannot open " + path; return false; }
    if (size > kMaxBytes) { why = path + " is larger than 8 MiB"; return false; }
    std::ifstream f(u8path(path), std::ios::binary);
    if (!f) { why = "cannot open " + path; return false; }
    std::ostringstream ss;
    ss << f.rdbuf();
    text = ss.str();
    if (text.size() > 8u * 1024 * 1024) { why = path + " is larger than 8 MiB"; return false; }
    return true;
}

bool onBattery() {
    SYSTEM_POWER_STATUS s{};
    return GetSystemPowerStatus(&s) && s.ACLineStatus == 0;
}

uint32_t keyMods() {
    uint32_t m = 0;
    if (GetKeyState(VK_SHIFT) < 0) m |= ZSR_MOD_SHIFT;
    if (GetKeyState(VK_CONTROL) < 0) m |= ZSR_MOD_CTRL;
    if (GetKeyState(VK_MENU) < 0) m |= ZSR_MOD_ALT;
    return m;
}

// ---- Command line ------------------------------------------------------------------------------------------------

const char* const kUsage =
    "usage: zeesdr-waterfall-demo [--source NAME] [--file PATH] [--synth] [--freq HZ] [--config DIR] [--modules DIR]\n"
    "                             [--adapter warp|default|N] [--bandplan PATH] [--bookmarks PATH]\n"
    "                             [--palette-json PATH] [--max-fps N] [--stats] [--offscreen] [--self-test SECONDS]\n"
    "  --synth              play a generated IQ file around 100 MHz (FM +200 kHz, FM -100 kHz, AM -300 kHz, USB +350 kHz)\n"
    "  --config DIR         engine config (default %LOCALAPPDATA%\\ZeeSDR\\demo); --self-test deletes it first\n"
    "  --modules DIR        engine module DLLs (default <exe dir>\\modules)\n"
    "  --offscreen          no window: an offscreen target rendered at 60 Hz from the main thread\n"
    "  --stats              print the title line (source, centre, fps, GPU p95, CPU) every second\n"
    "  --self-test SECONDS  double-click the +200 kHz signal and wait for the engine to tune there; exit 0 on success,\n"
    "                       3 on a timeout\n"
    "keys: P palette, A auto levels, R reduction, B bloom, F persistence, H spectrum, S snapshot, Space start/stop\n";

// false with why empty: --help.
bool parseArgs(DemoOptions& o, std::string& why) {
    int argc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &argc);  // UTF-16: Unicode paths survive on any code page
    if (!wargv) { why = "cannot read the command line"; return false; }
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.push_back(narrow(wargv[i]));
    LocalFree(wargv);
    bool modulesGiven = false;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        auto value = [&](std::string& v) {
            if (i + 1 >= args.size()) { why = "missing value after " + a; return false; }
            v = args[++i];
            return true;
        };
        auto number = [&](double& v) {
            std::string s;
            if (!value(s)) return false;
            char* end = nullptr;
            v = std::strtod(s.c_str(), &end);
            if (s.empty() || *end != '\0' || !std::isfinite(v)) { why = "bad number after " + a + ": " + s; return false; }
            return true;
        };
        if (a == "--source") { if (!value(o.source)) return false; }
        else if (a == "--file") { if (!value(o.file)) return false; }
        else if (a == "--synth") { o.synth = true; }
        else if (a == "--freq") { if (!number(o.freqHz)) return false; o.haveFreq = true; }
        else if (a == "--config") { if (!value(o.configDir)) return false; o.configExplicit = true; }
        else if (a == "--modules") { if (!value(o.modulesDir)) return false; modulesGiven = true; }
        else if (a == "--adapter") { if (!value(o.adapter)) return false; }
        else if (a == "--bandplan") { if (!value(o.bandPlan)) return false; o.bandPlanExplicit = true; }
        else if (a == "--bookmarks") { if (!value(o.bookmarks)) return false; o.bookmarksExplicit = true; }
        else if (a == "--palette-json") { if (!value(o.paletteJson)) return false; }
        else if (a == "--max-fps") {
            double v;
            if (!number(v)) return false;
            if (v < 0 || v > 1000 || v != std::floor(v)) { why = "--max-fps must be an integer in [0, 1000]"; return false; }
            o.maxFps = static_cast<int>(v);
        }
        else if (a == "--stats") { o.stats = true; }
        else if (a == "--offscreen") { o.offscreen = true; }
        else if (a == "--self-test") {
            if (!number(o.selfTestSec)) return false;
            // number() already refuses NaN and infinities; at most a day (final review item 14c).
            if (!(o.selfTestSec > 0 && o.selfTestSec <= 86400)) {
                why = "--self-test needs a number of seconds in (0, 86400]";
                return false;
            }
            o.selfTest = true;
        }
        else if (a == "--help" || a == "-h" || a == "/?") { why.clear(); return false; }
        else { why = "unknown option: " + a; return false; }
    }
    if (o.configExplicit && o.configDir.empty()) { why = "--config needs a directory"; return false; }
    if (o.selfTest && !o.configExplicit) {
        // It deletes only the engine's own files there, but never in the user's real config by default.
        why = "--self-test deletes the engine config files in --config first, so it needs an explicit --config DIR";
        return false;
    }
    if (!o.configExplicit) {
        const std::string lad = envVar(L"LOCALAPPDATA");
        o.configDir = pathUtf8((lad.empty() ? exeDir() : u8path(lad)) / L"ZeeSDR" / L"demo");
    }
    const fs::path dir = exeDir();
    if (!modulesGiven) o.modulesDir = pathUtf8(dir / L"modules");
    if (!o.bandPlanExplicit) o.bandPlan = pathUtf8(dir / L"data" / L"sample_bandplan.json");
    if (!o.bookmarksExplicit) o.bookmarks = pathUtf8(dir / L"data" / L"sample_bookmarks.json");
    if (o.adapter != "warp" && o.adapter != "default") {
        char* end = nullptr;
        const long v = std::strtol(o.adapter.c_str(), &end, 10);
        if (o.adapter.empty() || *end != '\0' || v < 0 || v > 64) { why = "--adapter must be warp, default or N"; return false; }
    }
    return true;
}

int32_t adapterIndex(const std::string& a) {
    if (a == "warp") return ZSR_ADAPTER_WARP;
    if (a == "default") return ZSR_ADAPTER_DEFAULT;
    return static_cast<int32_t>(std::strtol(a.c_str(), nullptr, 10));
}

// ---- The application ---------------------------------------------------------------------------------------------

struct App;

// --self-test (R12): wait for 20 FFT frames and the Radio VFO, move the VFO off +200 kHz if it is already there,
// double-click +200 kHz in the waterfall, and pass on a VFO_CHANGED for Radio near +200 kHz received after the TUNE
// request was posted.
class SelfTest {
public:
    SelfTest(App& app, double seconds);
    int step();  // -1 while running, kExitOk on success, kExitSelfTestFailed on the timeout

private:
    void doubleClick();
    App& app_;
    int64_t startNs_, deadlineNs_;
    enum class Phase { WaitReady, PreTune, Click, WaitResult } phase_ = Phase::WaitReady;
    double snapHz_ = 0;
    uint64_t serialBase_ = 0, tuneBase_ = 0;
    int64_t clickNs_ = 0;
    int clicks_ = 0;
};

struct App {
    DemoOptions o;
    std::atomic<HWND> hwnd{nullptr};  // read by the console control handler on its own thread (final review item 14b)
    zsr_renderer* r = nullptr;
    std::unique_ptr<EngineBridge> bridge;
    std::atomic<bool> callbacksOpen{false};

    std::mutex dm;  // display settings: keys on the UI thread, SPLIT from the render thread
    zsr_display_settings display{};
    bool battery = false;

    std::atomic<int> cursor{ZSR_CURSOR_ARROW};
    std::atomic<bool> recoverPending{false};
    std::atomic<bool> quit{false};

    int widthPx = 0, heightPx = 0;
    float dpiScale = 1.0f;

    // Input (UI thread).
    bool mousePressOpen = false;
    bool trackingLeave = false;
    std::map<uint32_t, int> touchOpen;  // open touch/pen presses: pointer id -> zsr_device
    float lastX = 0, lastY = 0;

    // Stats (UI thread).
    int64_t lastStatsNs = 0;
    uint64_t lastFrames = 0;
    uint64_t lastCpu100ns = 0;

    std::unique_ptr<SelfTest> selfTest;
    int exitCode = kExitOk;

    void applyDisplay() {  // dm held by the caller
        if (zsr_set_display(r, &display) != ZSR_OK) err(std::string("zsr_set_display: ") + zsr_last_error());
    }
    void pointer(int kind, int device, uint32_t id, float x, float y, int button, uint32_t mods, float wheel = 0,
                 int64_t timeUs = -1) {
        zsr_pointer_event e{};
        e.struct_size = sizeof e;
        e.kind = kind;
        e.device = device;
        e.pointer_id = id;
        e.x = x;
        e.y = y;
        e.button = button;
        e.modifiers = mods;
        e.wheel_delta = wheel;
        e.time_us = timeUs >= 0 ? timeUs : qpcUs();
        zsr_pointer(r, &e);
        if (kind != ZSR_PTR_CANCEL && kind != ZSR_PTR_LEAVE) {
            lastX = x;
            lastY = y;
        }
    }
    // The host MUST send CANCEL when it loses capture or focus during a press (zeesdr_render.h).
    void cancelPresses() {
        if (mousePressOpen) {
            mousePressOpen = false;
            pointer(ZSR_PTR_CANCEL, ZSR_DEV_MOUSE, kMousePointerId, lastX, lastY, 0, 0);
        }
        for (const auto& [id, device] : touchOpen) pointer(ZSR_PTR_CANCEL, device, id, lastX, lastY, 0, 0);
        touchOpen.clear();
    }
    void tickStats(int64_t nowNs);
    bool toggleKey(WPARAM vk);
    void snapshot();
};

// The app for wndProc and the console control handler. g_appMtx is held by the handler while it uses the app and by main
// when it clears g_app, so the handler never touches an App that main is about to destroy.
std::atomic<App*> g_app{nullptr};
std::mutex g_appMtx;
HANDLE g_shutdownDone = nullptr;  // manual-reset; set by main after run() has shut everything down in order (leaked)

// Renderer callback: the render thread (offscreen: the UI thread), no renderer lock held. Never blocks; no
// zsr_snapshot_png/zsr_resize/zsr_recover/zsr_destroy here (ZSR_ERR_STATE).
void onRendererRequest(const zsr_request* req, void* user) {
    App* a = static_cast<App*>(user);
    if (!a->callbacksOpen.load()) return;
    switch (req->kind) {
    case ZSR_REQ_VIEW:
    case ZSR_REQ_TUNE:
    case ZSR_REQ_VFO_OFFSET:
    case ZSR_REQ_VFO_BANDWIDTH:
        a->bridge->onRendererRequest(*req);  // copied and posted to the worker
        break;
    case ZSR_REQ_SPLIT: {  // kept for this session only
        std::lock_guard<std::mutex> lk(a->dm);
        a->display.split = static_cast<float>(req->a);
        a->applyDisplay();
        break;
    }
    case ZSR_REQ_CURSOR:
        a->cursor = static_cast<int>(req->a);
        if (a->hwnd) PostMessageW(a->hwnd, WM_APP_CURSOR, 0, 0);
        break;
    case ZSR_REQ_DEVICE_LOST:
        a->recoverPending = true;
        if (a->hwnd) PostMessageW(a->hwnd, WM_APP_RECOVER, 0, 0);
        break;
    default:
        break;
    }
}

void App::tickStats(int64_t nowNs) {
    zsr_stats s{};
    s.struct_size = sizeof s;
    if (zsr_get_stats(r, &s) != ZSR_OK) return;
    FILETIME c, e, k, u;
    uint64_t cpu = 0;
    if (GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u))
        cpu = ((uint64_t(k.dwHighDateTime) << 32) | k.dwLowDateTime) + ((uint64_t(u.dwHighDateTime) << 32) | u.dwLowDateTime);
    const double dt = lastStatsNs ? static_cast<double>(nowNs - lastStatsNs) / 1e9 : 0.0;
    double fps = 0, cpuPct = 0;
    if (dt > 0) {
        fps = static_cast<double>(s.frames_rendered - lastFrames) / dt;
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        // Process CPU over all logical processors, as Task Manager shows it.
        cpuPct = static_cast<double>(cpu - lastCpu100ns) / (dt * 1e7 * std::max<DWORD>(si.dwNumberOfProcessors, 1)) * 100.0;
    }
    lastStatsNs = nowNs;
    lastFrames = s.frames_rendered;
    lastCpu100ns = cpu;
    const EngineBridge::Status st = bridge->status();
    char gpu[32];
    if (s.gpu_ms_p95 >= 0) std::snprintf(gpu, sizeof gpu, "%.2f", s.gpu_ms_p95);
    else std::snprintf(gpu, sizeof gpu, "n/a");
    char line[512];
    std::snprintf(line, sizeof line,
                  "ZeeSDR waterfall demo · %s%s · %.3f MHz · %.0f fps · GPU %s ms · CPU %.0f%%",
                  st.source.empty() ? "no source" : st.source.c_str(),
                  st.deviceLost ? " (device lost)" : (st.running ? "" : " (stopped)"), st.centerHz / 1e6, fps, gpu,
                  cpuPct);
    if (hwnd) SetWindowTextW(hwnd, widen(line).c_str());
    if (o.stats) out(line);
}

void App::snapshot() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t name[64];
    swprintf_s(name, L"ZeeSDR-%04u%02u%02u-%02u%02u%02u.png", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    const std::string profile = envVar(L"USERPROFILE");
    const fs::path dir = profile.empty() ? fs::path(L".") : u8path(profile) / L"Pictures";
    std::error_code ec;
    fs::create_directories(dir, ec);
    const std::string path = pathUtf8(dir / name);
    zsr_renderer* rr = r;
    // zsr_snapshot_png blocks up to 5 s: it runs on the worker (never on the UI thread, never in the callback). The
    // worker is joined before zsr_destroy, so rr outlives the job.
    bridge->post([rr, path] {
        if (zsr_snapshot_png(rr, path.c_str()) == ZSR_OK) out("snapshot: " + path);
        else err("snapshot failed: " + std::string(zsr_last_error()));
    });
}

// The demo's own keys (no Ctrl/Alt). false: the key belongs to the renderer.
bool App::toggleKey(WPARAM vk) {
    std::lock_guard<std::mutex> lk(dm);
    switch (vk) {
    case 'P': {
        int32_t n = 0;
        zsr_palette_count(r, &n);
        if (n > 0) display.palette = (display.palette + 1) % n;
        char name[128] = {};
        size_t need = 0;
        zsr_palette_name(r, display.palette, name, sizeof name, &need);
        out(std::string("palette: ") + name);
        break;
    }
    case 'A':
        display.auto_levels = display.auto_levels ? 0 : 1;
        out(display.auto_levels ? "auto levels: on" : "auto levels: off");
        break;
    case 'R':
        display.reduction = display.reduction == ZSR_REDUCE_PEAK ? ZSR_REDUCE_AVERAGE : ZSR_REDUCE_PEAK;
        out(display.reduction == ZSR_REDUCE_PEAK ? "reduction: peak" : "reduction: average");
        break;
    case 'B':
        battery = onBattery();
        if (battery) {  // P17: bloom is off on battery
            display.features &= ~ZSR_FEAT_BLOOM;
            out("bloom: off (on battery)");
        } else {
            display.features ^= ZSR_FEAT_BLOOM;
            out((display.features & ZSR_FEAT_BLOOM) ? "bloom: on" : "bloom: off");
        }
        break;
    case 'F':
        display.features ^= ZSR_FEAT_PERSISTENCE;
        out((display.features & ZSR_FEAT_PERSISTENCE) ? "persistence: on" : "persistence: off");
        break;
    case 'H':
        display.split = display.split > 0 ? 0.0f : 0.3f;
        break;
    case 'S':
        snapshot();
        return true;
    case VK_SPACE:
        bridge->post([] {
            int running = 0;
            zse_is_running(&running);
            const zse_status st = running ? zse_stop() : zse_start();
            if (st != ZSE_OK) err(std::string(running ? "zse_stop: " : "zse_start: ") + zse_last_error());
            else out(running ? "source stopped" : "source started");
        });
        return true;
    default:
        return false;
    }
    applyDisplay();
    return true;
}

// ---- Self-test ---------------------------------------------------------------------------------------------------

SelfTest::SelfTest(App& app, double seconds) : app_(app) {
    startNs_ = qpcNs();
    deadlineNs_ = startNs_ + static_cast<int64_t>(seconds * 1e9);
}

void SelfTest::doubleClick() {
    double off = 0, span = 1;
    app_.bridge->viewInBand(off, span);
    const float w = static_cast<float>(app_.widthPx), h = static_cast<float>(app_.heightPx);
    const float x = static_cast<float>((kSynthTargetHz - (off - span / 2)) / span * w);
    const float y = h * 0.85f;  // inside the waterfall (the spectrum takes the top 30 %)
    const int64_t t0 = qpcUs();
    app_.pointer(ZSR_PTR_DOWN, ZSR_DEV_MOUSE, kMousePointerId, x, y, 0, 0, 0, t0);
    app_.pointer(ZSR_PTR_UP, ZSR_DEV_MOUSE, kMousePointerId, x, y, 0, 0, 0, t0 + 30000);
    app_.pointer(ZSR_PTR_DOWN, ZSR_DEV_MOUSE, kMousePointerId, x, y, 0, 0, 0, t0 + 80000);
    app_.pointer(ZSR_PTR_UP, ZSR_DEV_MOUSE, kMousePointerId, x, y, 0, 0, 0, t0 + 110000);
    char buf[192];
    std::snprintf(buf, sizeof buf, "self-test: double-click at x=%.1f y=%.1f (view offset %.0f Hz, span %.0f Hz)", x, y,
                  off, span);
    out(buf);
    clickNs_ = qpcNs();
    ++clicks_;
}

int SelfTest::step() {
    const int64_t now = qpcNs();
    zsr_stats s{};
    s.struct_size = sizeof s;
    zsr_get_stats(app_.r, &s);
    EngineBridge::VfoInfo radio;
    const bool haveRadio = app_.bridge->vfo("Radio", radio);
    double off = 0, span = 0;
    const bool haveBand = app_.bridge->viewInBand(off, span);
    char buf[256];

    // A VFO_CHANGED payload the renderer refused means the overlay no longer mirrors the engine.
    if (const uint64_t bad = app_.bridge->vfoApplyFailures(); bad > 0) {
        out("self-test: FAIL: zsr_apply_vfo_event_json refused " + std::to_string(bad) + " VFO_CHANGED payload(s)");
        return kExitSelfTestFailed;
    }
    if (now > deadlineNs_) {
        std::string missing;
        if (s.fft_frames_ingested < 20)
            missing += " fft_frames_ingested=" + std::to_string(s.fft_frames_ingested) + " (< 20);";
        if (!haveRadio) missing += " the \"Radio\" VFO is unknown;";
        if (!haveBand) missing += " the band (effective sample rate) is unknown;";
        if (app_.bridge->status().centerHz <= 0) missing += " the centre frequency is unknown;";
        if (phase_ == Phase::PreTune) missing += " no VFO_CHANGED near -100 kHz after the pre-tune;";
        if (phase_ == Phase::WaitResult) {
            if (app_.bridge->tuneRequestsPosted() < tuneBase_ + 1) missing += " the double-click produced no TUNE request;";
            std::snprintf(buf, sizeof buf,
                          " no VFO_CHANGED for \"Radio\" within %.0f Hz of +200 kHz after the TUNE (Radio offset now "
                          "%.0f Hz);", snapHz_, radio.offsetHz);
            missing += buf;
        }
        out("self-test: FAIL (timeout):" + missing);
        return kExitSelfTestFailed;
    }

    switch (phase_) {
    case Phase::WaitReady: {
        if (s.fft_frames_ingested < 20 || !haveRadio || !haveBand || app_.bridge->status().centerHz <= 0) return -1;
        snapHz_ = radio.snapInterval > 0 ? radio.snapInterval : 1000.0;
        std::snprintf(buf, sizeof buf, "self-test: ready (%llu FFT frames, Radio at %.0f Hz, snap %.0f Hz, view %.0f Hz)",
                      static_cast<unsigned long long>(s.fft_frames_ingested), radio.offsetHz, snapHz_, span);
        out(buf);
        if (std::abs(radio.offsetHz - kSynthTargetHz) <= snapHz_) {
            // Already there: VFO_CHANGED fires only on a change, so move it away first.
            serialBase_ = app_.bridge->vfoEventSerial();
            const double target = app_.bridge->status().centerHz + kPreTuneHz;
            app_.bridge->post([target] {
                if (zse_tune_vfo("Radio", target) != ZSE_OK)
                    std::fprintf(stderr, "zeesdr-waterfall-demo: self-test pre-tune: %s\n", zse_last_error());
            });
            out("self-test: the VFO already sits at +200 kHz; moving it to -100 kHz first");
            phase_ = Phase::PreTune;
            return -1;
        }
        phase_ = Phase::Click;
        return -1;
    }
    case Phase::PreTune:
        if (app_.bridge->sawVfoEvent("Radio", serialBase_, 0, kPreTuneHz, snapHz_)) phase_ = Phase::Click;
        return -1;
    case Phase::Click:
        // Only VFO_CHANGED events received after the TUNE request was posted count (R12).
        serialBase_ = app_.bridge->vfoEventSerial();
        tuneBase_ = app_.bridge->tuneRequestsPosted();
        doubleClick();
        phase_ = Phase::WaitResult;
        return -1;
    case Phase::WaitResult:
        if (app_.bridge->sawVfoEvent("Radio", serialBase_, tuneBase_ + 1, kSynthTargetHz, snapHz_)) {
            app_.bridge->vfo("Radio", radio);
            std::snprintf(buf, sizeof buf,
                          "self-test: PASS (VFO_CHANGED Radio offsetHz %.0f after %d double-click%s, %.1f s)",
                          radio.offsetHz, clicks_, clicks_ == 1 ? "" : "s", static_cast<double>(now - startNs_) / 1e9);
            out(buf);
            return kExitOk;
        }
        // No TUNE came out of the renderer yet (e.g. the clicks landed before the first frame): click again after 3 s.
        if (app_.bridge->tuneRequestsPosted() < tuneBase_ + 1 && now - clickNs_ > 3'000'000'000LL) doubleClick();
        return -1;
    }
    return -1;
}

// ---- Window ------------------------------------------------------------------------------------------------------

HCURSOR cursorFor(int c) {
    LPCWSTR id = IDC_ARROW;
    switch (c) {
    case ZSR_CURSOR_CROSS: id = IDC_CROSS; break;
    case ZSR_CURSOR_SIZE_WE: id = IDC_SIZEWE; break;
    case ZSR_CURSOR_SIZE_NS: id = IDC_SIZENS; break;
    case ZSR_CURSOR_HAND: id = IDC_HAND; break;
    case ZSR_CURSOR_GRAB: id = IDC_SIZEALL; break;
    default: break;
    }
    return LoadCursorW(nullptr, id);
}

void finishSelfTest(App& a, int rc) {
    a.exitCode = rc;
    a.selfTest.reset();
    if (a.hwnd) {
        KillTimer(a.hwnd, kTimerSelfTest);
        PostMessageW(a.hwnd, WM_CLOSE, 0, 0);
    } else {
        a.quit = true;
    }
}

float px(LPARAM l, bool y) { return static_cast<float>(y ? GET_Y_LPARAM(l) : GET_X_LPARAM(l)); }

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    App* a = g_app;
    if (!a || !a->r) return DefWindowProcW(hwnd, msg, wParam, lParam);
    switch (msg) {
    case WM_CLOSE:
        // Not DestroyWindow yet: the renderer targets this HWND until zsr_destroy, which comes after zse_shutdown.
        zsr_set_visible(a->r, 0);
        ShowWindow(hwnd, SW_HIDE);
        PostQuitMessage(a->exitCode);
        return 0;
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED) {
            zsr_set_visible(a->r, 0);
        } else {
            a->widthPx = LOWORD(lParam);
            a->heightPx = HIWORD(lParam);
            zsr_resize(a->r, a->widthPx, a->heightPx, a->dpiScale);
            zsr_set_visible(a->r, 1);
        }
        return 0;
    case WM_DPICHANGED: {
        a->dpiScale = HIWORD(wParam) / 96.0f;
        const RECT* rc = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(hwnd, nullptr, rc->left, rc->top, rc->right - rc->left, rc->bottom - rc->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        RECT cr;
        GetClientRect(hwnd, &cr);
        a->widthPx = cr.right;
        a->heightPx = cr.bottom;
        zsr_resize(a->r, a->widthPx, a->heightPx, a->dpiScale);  // the size may not have changed, the scale did
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        ValidateRect(hwnd, nullptr);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            SetCursor(cursorFor(a->cursor));
            return TRUE;
        }
        break;
    case WM_APP_CURSOR: {
        POINT pt;
        if (GetCursorPos(&pt) && (GetCapture() == hwnd || WindowFromPoint(pt) == hwnd)) SetCursor(cursorFor(a->cursor));
        return 0;
    }
    case WM_APP_RECOVER:
        if (a->recoverPending.exchange(false) && zsr_recover(a->r) != ZSR_OK)
            err(std::string("zsr_recover: ") + zsr_last_error());
        return 0;
    case WM_TIMER:
        if (wParam == kTimerStats) {
            a->tickStats(qpcNs());
        } else if (wParam == kTimerSelfTest && a->selfTest) {
            const int rc = a->selfTest->step();
            if (rc >= 0) finishSelfTest(*a, rc);
        }
        return 0;
    case WM_POWERBROADCAST:
        if (wParam == PBT_APMPOWERSTATUSCHANGE) {
            std::lock_guard<std::mutex> lk(a->dm);
            a->battery = onBattery();
            if (a->battery && (a->display.features & ZSR_FEAT_BLOOM)) {
                a->display.features &= ~ZSR_FEAT_BLOOM;  // P17
                a->applyDisplay();
            }
        }
        return TRUE;

    // ---- Mouse (physical px: the process is PerMonitorV2 aware) ----
    case WM_MOUSEMOVE:
        if (!a->trackingLeave) {
            TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, hwnd, 0};
            a->trackingLeave = TrackMouseEvent(&t) != FALSE;
        }
        a->pointer(ZSR_PTR_MOVE, ZSR_DEV_MOUSE, kMousePointerId, px(lParam, false), px(lParam, true), 0, keyMods());
        return 0;
    case WM_MOUSELEAVE:
        a->trackingLeave = false;
        if (!a->mousePressOpen) a->pointer(ZSR_PTR_LEAVE, ZSR_DEV_MOUSE, kMousePointerId, a->lastX, a->lastY, 0, 0);
        return 0;
    case WM_LBUTTONDOWN:
        SetFocus(hwnd);
        SetCapture(hwnd);
        a->mousePressOpen = true;
        a->pointer(ZSR_PTR_DOWN, ZSR_DEV_MOUSE, kMousePointerId, px(lParam, false), px(lParam, true), 0, keyMods());
        return 0;
    case WM_LBUTTONUP:
        if (a->mousePressOpen) {
            a->mousePressOpen = false;  // before ReleaseCapture, whose WM_CAPTURECHANGED must not cancel
            a->pointer(ZSR_PTR_UP, ZSR_DEV_MOUSE, kMousePointerId, px(lParam, false), px(lParam, true), 0, keyMods());
        }
        if (GetCapture() == hwnd) ReleaseCapture();
        return 0;
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_MBUTTONUP: {
        const bool down = msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN;
        const int button = (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP) ? 1 : 2;
        a->pointer(down ? ZSR_PTR_DOWN : ZSR_PTR_UP, ZSR_DEV_MOUSE, kMousePointerId, px(lParam, false),
                   px(lParam, true), button, keyMods());
        return 0;
    }
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};  // screen coordinates
        ScreenToClient(hwnd, &pt);
        const float delta = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam));
        const uint32_t mods = keyMods();
        if (msg == WM_MOUSEWHEEL && (mods & ZSR_MOD_CTRL)) {
            // A precision-touchpad pinch reaches legacy apps as Ctrl+wheel.
            zsr_manipulation(a->r, static_cast<float>(std::pow(1.0015, delta)), 0.0f, static_cast<float>(pt.x),
                             static_cast<float>(pt.y));
        } else {
            a->pointer(msg == WM_MOUSEWHEEL ? ZSR_PTR_WHEEL : ZSR_PTR_HWHEEL, ZSR_DEV_MOUSE, kMousePointerId,
                       static_cast<float>(pt.x), static_cast<float>(pt.y), 0, mods, delta);
        }
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND>(lParam) != hwnd && a->mousePressOpen) {
            a->mousePressOpen = false;
            a->pointer(ZSR_PTR_CANCEL, ZSR_DEV_MOUSE, kMousePointerId, a->lastX, a->lastY, 0, 0);
        }
        return 0;
    case WM_KILLFOCUS:
        a->cancelPresses();
        if (GetCapture() == hwnd) ReleaseCapture();
        return 0;

    // ---- Touch and pen (WM_POINTER; the mouse keeps sending WM_MOUSE*) ----
    case WM_POINTERDOWN:
    case WM_POINTERUPDATE:
    case WM_POINTERUP:
    case WM_POINTERLEAVE: {
        const uint32_t id = GET_POINTERID_WPARAM(wParam);
        POINTER_INPUT_TYPE type = PT_POINTER;
        if (!GetPointerType(id, &type) || type == PT_MOUSE) break;
        const int device = type == PT_PEN ? ZSR_DEV_PEN : type == PT_TOUCHPAD ? ZSR_DEV_TOUCHPAD : ZSR_DEV_TOUCH;
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};  // screen coordinates
        ScreenToClient(hwnd, &pt);
        const float x = static_cast<float>(pt.x), y = static_cast<float>(pt.y);
        if (msg == WM_POINTERDOWN) {
            a->touchOpen[id] = device;
            a->pointer(ZSR_PTR_DOWN, device, id, x, y, 0, keyMods());
        } else if (msg == WM_POINTERUPDATE) {
            a->pointer(ZSR_PTR_MOVE, device, id, x, y, 0, keyMods());
        } else if (msg == WM_POINTERUP) {
            // A cancelled contact (palm rejection, a system gesture) ends without a final request.
            const bool cancelled = IS_POINTER_CANCELED_WPARAM(wParam);
            if (a->touchOpen.erase(id))
                a->pointer(cancelled ? ZSR_PTR_CANCEL : ZSR_PTR_UP, device, id, x, y, 0, cancelled ? 0 : keyMods());
        } else if (!a->touchOpen.count(id)) {
            a->pointer(ZSR_PTR_LEAVE, device, id, a->lastX, a->lastY, 0, 0);
        }
        return 0;
    }
    case WM_POINTERCAPTURECHANGED: {
        const uint32_t id = GET_POINTERID_WPARAM(wParam);
        if (auto it = a->touchOpen.find(id); it != a->touchOpen.end()) {
            const int device = it->second;  // the pointer's own device type
            a->touchOpen.erase(it);
            a->pointer(ZSR_PTR_CANCEL, device, id, a->lastX, a->lastY, 0, 0);
        }
        return 0;
    }

    // ---- Keys ----
    case WM_KEYDOWN: {
        const bool repeat = (lParam & (1 << 30)) != 0;
        const uint32_t mods = keyMods();
        if ((mods & (ZSR_MOD_CTRL | ZSR_MOD_ALT)) == 0 &&
            (wParam == 'P' || wParam == 'A' || wParam == 'R' || wParam == 'B' || wParam == 'F' || wParam == 'H' ||
             wParam == 'S' || wParam == VK_SPACE)) {
            if (!repeat) a->toggleKey(wParam);
            return 0;
        }
        if (wParam >= 1 && wParam <= 254) zsr_key(a->r, static_cast<int32_t>(wParam), 1, mods);
        return 0;
    }
    case WM_KEYUP:
        if (wParam >= 1 && wParam <= 254) zsr_key(a->r, static_cast<int32_t>(wParam), 0, keyMods());
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

BOOL WINAPI onConsoleCtrl(DWORD type) {
    {
        std::lock_guard<std::mutex> lk(g_appMtx);
        if (App* a = g_app.load()) {
            a->quit = true;
            if (HWND h = a->hwnd.load()) PostMessageW(h, WM_CLOSE, 0, 0);
        }
    }
    // Console close, logoff and shutdown end the process as soon as this handler returns (final review item 14b): wait,
    // at most 5 s, for the orderly shutdown (engine, renderer) to finish. Ctrl+C / Ctrl+Break return at once.
    if ((type == CTRL_CLOSE_EVENT || type == CTRL_LOGOFF_EVENT || type == CTRL_SHUTDOWN_EVENT) && g_shutdownDone)
        WaitForSingleObject(g_shutdownDone, 5000);
    return TRUE;  // handled: the main loop shuts down in order
}

void loadHostData(App& a) {
    auto load = [&](const std::string& path, bool required, zsr_status (*set)(zsr_renderer*, const char*),
                    const char* what) {
        std::error_code ec;
        if (!required && !fs::exists(u8path(path), ec)) return;
        std::string text, why;
        if (!readFile(path, text, why)) { err(std::string(what) + ": " + why); return; }
        if (set(a.r, text.c_str()) != ZSR_OK) err(std::string(what) + " " + path + ": " + zsr_last_error());
    };
    load(a.o.bandPlan, a.o.bandPlanExplicit, &zsr_set_band_plan_json, "band plan");
    load(a.o.bookmarks, a.o.bookmarksExplicit, &zsr_set_bookmarks_json, "bookmarks");
}

void initDisplay(App& a) {
    std::lock_guard<std::mutex> lk(a.dm);
    a.display.struct_size = sizeof a.display;
    zsr_display_defaults(&a.display);
    a.display.max_fps = a.o.maxFps;
    a.battery = onBattery();
    if (a.battery) a.display.features &= ~ZSR_FEAT_BLOOM;  // P17 (bloom is off by default anyway)
    if (!a.o.paletteJson.empty()) {
        std::string text, why;
        int32_t idx = -1;
        if (!readFile(a.o.paletteJson, text, why)) err("palette: " + why);
        else if (zsr_import_palette_json(a.r, text.c_str(), &idx) != ZSR_OK)
            err("palette " + a.o.paletteJson + ": " + zsr_last_error());
        else a.display.palette = idx;
    }
    a.applyDisplay();
}

HWND createWindow(App& a) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = nullptr;  // WM_SETCURSOR shows the renderer's cursor
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"ZeeSDRWaterfallDemo";
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"ZeeSDR waterfall demo", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                                CW_USEDEFAULT, 1280, 800, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) return nullptr;
    const UINT dpi = GetDpiForWindow(hwnd);
    a.dpiScale = static_cast<float>(dpi) / 96.0f;
    RECT rc{0, 0, static_cast<LONG>(1280 * a.dpiScale), static_cast<LONG>(800 * a.dpiScale)};
    AdjustWindowRectExForDpi(&rc, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
    SetWindowPos(hwnd, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    RECT cr;
    GetClientRect(hwnd, &cr);
    a.widthPx = cr.right;
    a.heightPx = cr.bottom;
    return hwnd;
}

void runOffscreenLoop(App& a) {
    // zsr_render_frame at 60 Hz from this thread; the renderer callback runs here too.
    const int64_t periodNs = 1'000'000'000LL / 60;
    int64_t next = qpcNs(), nextStats = next + 1'000'000'000LL;
    while (!a.quit) {
        if (a.recoverPending.exchange(false) && zsr_recover(a.r) != ZSR_OK)
            err(std::string("zsr_recover: ") + zsr_last_error());
        const zsr_status st = zsr_render_frame(a.r, qpcNs());
        if (st == ZSR_ERR_DEVICE_LOST) a.recoverPending = true;
        else if (st != ZSR_OK) err(std::string("zsr_render_frame: ") + zsr_last_error());
        const int64_t now = qpcNs();
        if (now >= nextStats) {
            nextStats = now + 1'000'000'000LL;
            a.tickStats(now);
        }
        if (a.selfTest) {
            const int rc = a.selfTest->step();
            if (rc >= 0) finishSelfTest(a, rc);
        }
        next += periodNs;
        const int64_t wait = next - qpcNs();
        if (wait > 0) Sleep(static_cast<DWORD>(wait / 1'000'000));
        else next = qpcNs();  // a slow frame (WARP): don't try to catch up
    }
}

int run(App& a) {
    if (!a.o.offscreen) {
        a.hwnd = createWindow(a);
        if (!a.hwnd) { err("cannot create the window"); return kExitStartup; }
    } else {
        a.widthPx = kOffscreenW;
        a.heightPx = kOffscreenH;
    }
    zsr_create_desc d{};
    d.struct_size = sizeof d;
    d.target_kind = a.o.offscreen ? ZSR_TARGET_OFFSCREEN : ZSR_TARGET_HWND;
    d.target = a.o.offscreen ? nullptr : static_cast<void*>(a.hwnd.load());
    d.width_px = a.widthPx;
    d.height_px = a.heightPx;
    d.dpi_scale = a.dpiScale;
    d.adapter = adapterIndex(a.o.adapter);
    d.callback = &onRendererRequest;
    d.user = &a;
    if (zsr_create(&d, &a.r) != ZSR_OK) {
        err(std::string("zsr_create: ") + zsr_last_error());
        if (a.hwnd) DestroyWindow(a.hwnd);
        return kExitStartup;
    }
    initDisplay(a);
    loadHostData(a);

    a.bridge = std::make_unique<EngineBridge>(a.r);  // sets the engine event callback before zse_init
    a.callbacksOpen = true;
    std::string why;
    int rc = kExitOk;
    if (!a.bridge->start(a.o, why)) {
        err("engine start-up failed: " + why);
        rc = kExitStartup;
    } else {
        if (a.o.selfTest) a.selfTest = std::make_unique<SelfTest>(a, a.o.selfTestSec);
        a.lastStatsNs = qpcNs();
        if (a.hwnd) {
            ShowWindow(a.hwnd, SW_SHOWNORMAL);
            SetTimer(a.hwnd, kTimerStats, 1000, nullptr);
            if (a.selfTest) SetTimer(a.hwnd, kTimerSelfTest, 50, nullptr);
            MSG m;
            while (GetMessageW(&m, nullptr, 0, 0) > 0) {
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
            KillTimer(a.hwnd, kTimerStats);
            KillTimer(a.hwnd, kTimerSelfTest);
        } else {
            runOffscreenLoop(a);
        }
        rc = a.exitCode;
    }

    // Shutdown, in order: renderer callbacks stop, the worker shuts the engine down and exits, zsr_destroy.
    a.callbacksOpen = false;
    a.bridge->stop();
    zsr_destroy(a.r);
    a.r = nullptr;
    a.bridge.reset();
    if (a.hwnd) {
        HWND h = a.hwnd;
        a.hwnd = nullptr;
        DestroyWindow(h);
    }
    return rc;
}

}  // namespace

int main() {
    installCrashReport();
    SetConsoleOutputCP(CP_UTF8);
    App app;
    std::string why;
    if (!parseArgs(app.o, why)) {
        if (!why.empty()) err(why);
        std::fputs(kUsage, why.empty() ? stdout : stderr);
        return why.empty() ? kExitOk : kExitStartup;
    }
    if (!envVar(L"ZEESDR_DEMO_FAKE_NO_AUDIO_DEVICES").empty()) {
        // Test seam (Demo.SelfTestNoAudioDevice): the audio sink sees no endpoint, as on a CI runner.
        std::string seamErr;
        if (!installNoAudioDevicesSeam(u8path(app.o.modulesDir).wstring(), seamErr)) {
            err("ZEESDR_DEMO_FAKE_NO_AUDIO_DEVICES: " + seamErr);
            return kExitStartup;
        }
        out("test seam: the audio sink sees no audio devices");
    }
    g_shutdownDone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_app = &app;
    SetConsoleCtrlHandler(&onConsoleCtrl, TRUE);
    int rc = run(app);
    {
        std::lock_guard<std::mutex> lk(g_appMtx);
        g_app = nullptr;
    }
    if (g_shutdownDone) SetEvent(g_shutdownDone);  // releases a console close/logoff/shutdown handler that waits
    SetConsoleCtrlHandler(&onConsoleCtrl, FALSE);
    if (!envVar(L"ZEESDR_DEMO_FAKE_NO_AUDIO_DEVICES").empty() && noAudioSeamComImbalances() > 0) {
        out("test seam: FAIL: the audio sink's COM initialisation was undone on another thread");
        if (rc == kExitOk) rc = kExitSelfTestFailed;
    }
    return rc;
}
