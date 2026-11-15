// SPDX-License-Identifier: GPL-3.0-or-later
// zeesdr-cli: console harness that drives zeesdr_core.dll through the C ABI only. It includes nothing but
// zeesdr_engine.h (which pulls in the C fft_ring.h layout header) and the C/C++ standard library: if this program
// can do it, so can any other host.
#include <zeesdr/abi/zeesdr_engine.h>

#include <windows.h>
#include <io.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr int kExitOk = 0, kExitBadArgs = 2, kExitEngine = 3;

std::atomic<bool> g_stop{false};
std::mutex g_printMutex;
FILE* g_out = stdout;  // the real stdout; engine log output (which also writes to fd 1) is diverted to stderr

// ---------------------------------------------------------------------------------------------------------------
// Output (UTF-8 bytes, one lock so event lines from the dispatcher thread never interleave with main's lines)

void printLine(const std::string& s) {
    std::lock_guard<std::mutex> lk(g_printMutex);
    std::fwrite(s.data(), 1, s.size(), g_out);
    std::fputc('\n', g_out);
    std::fflush(g_out);
}

void printErr(const std::string& s) {
    std::lock_guard<std::mutex> lk(g_printMutex);
    std::fwrite(s.data(), 1, s.size(), stderr);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

std::string toUtf8(const wchar_t* w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string s(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

// ---------------------------------------------------------------------------------------------------------------
// JSON helpers (no JSON library: the ABI hands out JSON text and this tool only needs a few shapes)

std::string jsonQuote(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) {
                    char b[8];
                    std::snprintf(b, sizeof b, "\\u%04x", c);
                    o += b;
                } else {
                    o += static_cast<char>(c);
                }
        }
    }
    return o + "\"";
}

void appendUtf8(std::string& o, unsigned cp) {
    if (cp < 0x80) { o += static_cast<char>(cp); }
    else if (cp < 0x800) { o += static_cast<char>(0xC0 | (cp >> 6)); o += static_cast<char>(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) {
        o += static_cast<char>(0xE0 | (cp >> 12)); o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        o += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        o += static_cast<char>(0xF0 | (cp >> 18)); o += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); o += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

// Decoded strings of a JSON array of strings (["a","b"]); empty on any other shape.
std::vector<std::string> parseStringArray(const std::string& j) {
    std::vector<std::string> out;
    size_t i = j.find('[');
    if (i == std::string::npos) return out;
    ++i;
    while (i < j.size()) {
        while (i < j.size() && (j[i] == ' ' || j[i] == ',' || j[i] == '\n' || j[i] == '\r' || j[i] == '\t')) ++i;
        if (i >= j.size() || j[i] == ']') break;
        if (j[i] != '"') return {};
        ++i;
        std::string s;
        while (i < j.size() && j[i] != '"') {
            if (j[i] != '\\') { s += j[i++]; continue; }
            if (++i >= j.size()) return {};
            char e = j[i++];
            switch (e) {
                case 'n': s += '\n'; break;
                case 'r': s += '\r'; break;
                case 't': s += '\t'; break;
                case 'b': s += '\b'; break;
                case 'f': s += '\f'; break;
                case 'u': {
                    auto hex4 = [&](size_t at) { return static_cast<unsigned>(std::strtoul(j.substr(at, 4).c_str(), nullptr, 16)); };
                    if (i + 4 > j.size()) return {};
                    unsigned cp = hex4(i);
                    i += 4;
                    if (cp >= 0xD800 && cp < 0xDC00 && i + 6 <= j.size() && j[i] == '\\' && j[i + 1] == 'u') {
                        unsigned lo = hex4(i + 2);
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        i += 6;
                    }
                    appendUtf8(s, cp);
                    break;
                }
                default: s += e;  // '"', '\\', '/'
            }
        }
        out.push_back(s);
        ++i;
    }
    return out;
}

// Re-indents compact or arbitrarily formatted JSON text (two spaces); string contents are copied verbatim.
std::string prettyJson(const std::string& in) {
    std::string out;
    int depth = 0;
    bool inStr = false;
    auto nl = [&] { out += '\n'; out.append(static_cast<size_t>(depth) * 2, ' '); };
    for (size_t i = 0; i < in.size(); ++i) {
        char c = in[i];
        if (inStr) {
            out += c;
            if (c == '\\' && i + 1 < in.size()) out += in[++i];
            else if (c == '"') inStr = false;
            continue;
        }
        switch (c) {
            case '"': inStr = true; out += c; break;
            case '{': case '[': {
                size_t j = i + 1;
                while (j < in.size() && (in[j] == ' ' || in[j] == '\n' || in[j] == '\r' || in[j] == '\t')) ++j;
                if (j < in.size() && (in[j] == '}' || in[j] == ']')) { out += c; out += in[j]; i = j; break; }  // empty
                out += c; ++depth; nl(); break;
            }
            case '}': case ']': --depth; nl(); out += c; break;
            case ',': out += c; nl(); break;
            case ':': out += ": "; break;
            case ' ': case '\n': case '\r': case '\t': break;
            default: out += c;
        }
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------------------
// ABI wrappers

std::string lastError() {
    const char* e = zse_last_error();
    return e && *e ? e : "(no error message)";
}

// Runs a JSON-returning ABI call with the grow-and-retry buffer convention.
template <class F>
bool fetchJson(F f, std::string& out, zse_status* statusOut = nullptr) {
    std::vector<char> buf(4096);
    for (int attempt = 0; attempt < 16; ++attempt) {
        size_t needed = 0;
        zse_status st = f(buf.data(), buf.size(), &needed);
        if (st == ZSE_OK) { out.assign(buf.data()); if (statusOut) *statusOut = st; return true; }
        if (st != ZSE_ERR_BUFFER_TOO_SMALL) { if (statusOut) *statusOut = st; return false; }
        buf.assign(needed + 64, '\0');
    }
    if (statusOut) *statusOut = ZSE_ERR_INTERNAL;
    return false;
}

const char* eventName(zse_event_type t) {
    switch (t) {
        case ZSE_EVT_SETTING_CHANGED: return "SETTING_CHANGED";
        case ZSE_EVT_SCHEMA_CHANGED: return "SCHEMA_CHANGED";
        case ZSE_EVT_SOURCE_STARTED: return "SOURCE_STARTED";
        case ZSE_EVT_SOURCE_STOPPED: return "SOURCE_STOPPED";
        case ZSE_EVT_DEVICE_LOST: return "DEVICE_LOST";
        case ZSE_EVT_OVERLOAD: return "OVERLOAD";
        case ZSE_EVT_SAMPLE_RATE_CHANGED: return "SAMPLE_RATE_CHANGED";
        case ZSE_EVT_VFO_CHANGED: return "VFO_CHANGED";
        case ZSE_EVT_FFT_RING_CHANGED: return "FFT_RING_CHANGED";
        case ZSE_EVT_LOG: return "LOG";
        case ZSE_EVT_EVENTS_DROPPED: return "EVENTS_DROPPED";
        case ZSE_EVT_TELEMETRY: return "TELEMETRY";
        case ZSE_EVT_VISIBILITY_CHANGED: return "VISIBILITY_CHANGED";
        case ZSE_EVT_FREQUENCY_CHANGED: return "FREQUENCY_CHANGED";
        case ZSE_EVT_VIEW_CHANGED: return "VIEW_CHANGED";
        case ZSE_EVT_MODULES_CHANGED: return "MODULES_CHANGED";
    }
    return "UNKNOWN";
}

// Event numbers are contiguous from 1 (pinned by the ABI), so every type can be enumerated.
constexpr int kEventCount = ZSE_EVT_MODULES_CHANGED;

// --telemetry: TELEMETRY events are frequent (two per VFO up to 10 times a second), so they are hidden by default.
std::atomic<bool> g_printTelemetry{false};

void onEvent(zse_event_type type, const char* owner, const char* payload, void*) {
    if (type == ZSE_EVT_TELEMETRY && !g_printTelemetry.load()) return;
    printLine(std::string("[") + eventName(type) + "] " + (owner ? owner : "") + " " + (payload ? payload : ""));
}

// ---------------------------------------------------------------------------------------------------------------
// FFT peak (reader protocol of fft_ring.h)

int64_t load64(const volatile int64_t* p) { return InterlockedCompareExchange64(const_cast<volatile LONG64*>(p), 0, 0); }
uint32_t load32(const volatile uint32_t* p) {
    return static_cast<uint32_t>(InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(const_cast<volatile uint32_t*>(p)), 0, 0));
}

// write_seq of the current ring (-1 = no frame yet, -2 = no ring).
int64_t ringWriteSeq() {
    const zse_fft_ring* r = nullptr;
    if (zse_fft_attach(&r) != ZSE_OK || !r) return -2;
    return load64(&r->write_seq);
}

// Peak dBFS of the newest stable frame. Re-attaches on every call, which also covers a generation change; a
// frame read that straddles a reallocation (generation differs afterwards) is retried against the new header.
bool latestPeakDbfs(double& peak, uint32_t& bins) {
    for (int attempt = 0; attempt < 4; ++attempt) {
        const zse_fft_ring* r = nullptr;
        if (zse_fft_attach(&r) != ZSE_OK || !r || r->magic != ZSE_FFT_MAGIC || r->version != ZSE_FFT_VERSION) return false;
        const uint32_t gen = load32(&r->generation);
        const int64_t w = load64(&r->write_seq);
        if (w < 0) return false;  // no frame yet
        for (int64_t n = w; n >= 0 && n > w - 3; --n) {  // newest, then the two before it if it was overwritten
            const zse_fft_slot_header* s = zse_fft_slot(r, n);
            const int64_t s1 = load64(&s->seq);
            if (s1 != 2 * n + 2) continue;
            const uint32_t b = s->bins;
            if (b == 0 || b > r->max_bins) continue;
            const float* d = zse_fft_slot_data(s);
            float m = -std::numeric_limits<float>::infinity();
            for (uint32_t i = 0; i < b; ++i) m = d[i] > m ? d[i] : m;
            MemoryBarrier();
            if (load64(&s->seq) != s1) continue;
            if (load32(&r->generation) != gen) break;  // ring replaced under us: re-attach
            peak = m;
            bins = b;
            return true;
        }
        if (load32(&r->generation) == gen) return false;
    }
    return false;
}

// ---------------------------------------------------------------------------------------------------------------
// Arguments

struct Options {
    std::string source, file, mode, configDir, modulesDir;
    bool haveFreq = false, haveBandwidth = false, haveSeconds = false, dumpSchema = false, help = false;
    bool gainAuto = false, haveGain = false, listEventNames = false, telemetry = false;
    double freq = 0, bandwidth = 0, gainDb = 0, seconds = 0;
    std::vector<std::string> sets;  // raw "owner.key=json"
};

const char* kHelp =
    "zeesdr-cli: drive the ZeeSDR engine through its C ABI.\n"
    "\n"
    "Usage: zeesdr-cli [options]\n"
    "  --source NAME        select a source (File, RTL-SDR, ...)\n"
    "  --file PATH          IQ recording for the File source (selects File unless --source is given)\n"
    "  --freq HZ            tune the source (the File source has a fixed centre frequency: noted, not an error)\n"
    "  --mode MODE          Radio demodulator: WFM, NFM, AM, DSB, USB, CW, LSB, RAW\n"
    "  --bandwidth HZ       Radio bandwidth\n"
    "  --gain DB|auto       RTL-SDR gain: a value in dB (manual) or 'auto'\n"
    "  --seconds N          run for N seconds (default: until Ctrl+C)\n"
    "  --set owner.key=json set any setting (repeatable). Split at the first '=', then the key is the text after\n"
    "                       the last '.', the owner the text before it; if the owner is not a known settings\n"
    "                       owner, the longest known owner that prefixes the text is used instead (so\n"
    "                       core.stream.Radio.sink=\"Audio\" works). The value is JSON: quote strings.\n"
    "  --telemetry          also print TELEMETRY events (per-VFO signal/SNR meters; hidden by default)\n"
    "  --dump-schema        print the owners and every schema as JSON and exit\n"
    "  --config DIR         config directory (default %APPDATA%\\ZeeSDR)\n"
    "  --modules DIR        module DLL directory (default <exe dir>\\modules)\n"
    "  --help               this text\n"
    "\n"
    "At start-up the CLI initialises the engine, installs an event printer, selects the source, creates a Radio\n"
    "instance if there is none (when --mode/--bandwidth is given), routes the Radio stream to \"Audio\" when it\n"
    "is set to \"None\" (before --set is applied, so --set wins), applies the settings in the order source, file,\n"
    "radio, gain, --set, tunes, starts, then once per second prints\n"
    "  peak <dBFS> dBFS (<bins> bins)\n"
    "for the newest FFT frame, and events as '[EVENT_NAME] owner {payload}'. Ctrl+C stops cleanly.\n"
    "Exit codes: 0 ok, 2 bad arguments, 3 engine/ABI error (the engine's message is printed).\n";

bool parseNumber(const std::string& s, double& v) {
    if (s.empty()) return false;
    char* end = nullptr;
    v = std::strtod(s.c_str(), &end);
    return end && *end == '\0' && std::isfinite(v);
}

// Returns false (message printed) on a bad command line.
bool parseArgs(int argc, wchar_t** wargv, Options& o) {
    std::vector<std::string> a;
    for (int i = 1; i < argc; ++i) a.push_back(toUtf8(wargv[i]));
    auto bad = [](const std::string& m) { printErr("zeesdr-cli: " + m + " (see --help)"); return false; };
    for (size_t i = 0; i < a.size(); ++i) {
        const std::string& f = a[i];
        auto value = [&](std::string& dst) {
            if (i + 1 >= a.size()) return false;
            dst = a[++i];
            return true;
        };
        auto number = [&](double& dst, std::string& err) {
            if (i + 1 >= a.size()) { err = "missing value after " + f; return false; }
            const std::string& v = a[++i];
            if (!parseNumber(v, dst)) { err = "not a number for " + f + ": " + v; return false; }
            return true;
        };
        std::string err;
        if (f == "--help" || f == "-h") o.help = true;
        else if (f == "--dump-schema") o.dumpSchema = true;
        else if (f == "--list-event-names") o.listEventNames = true;
        else if (f == "--telemetry") o.telemetry = true;
        else if (f == "--source") { if (!value(o.source)) return bad("missing value after --source"); }
        else if (f == "--file") { if (!value(o.file)) return bad("missing value after --file"); }
        else if (f == "--mode") { if (!value(o.mode)) return bad("missing value after --mode"); }
        else if (f == "--config") { if (!value(o.configDir)) return bad("missing value after --config"); }
        else if (f == "--modules") { if (!value(o.modulesDir)) return bad("missing value after --modules"); }
        else if (f == "--freq") { if (!number(o.freq, err)) return bad(err); o.haveFreq = true; }
        else if (f == "--bandwidth") {
            if (!number(o.bandwidth, err)) return bad(err);
            if (o.bandwidth <= 0) return bad("--bandwidth must be positive");
            o.haveBandwidth = true;
        }
        else if (f == "--seconds") {
            if (!number(o.seconds, err)) return bad(err);
            if (o.seconds < 0) return bad("--seconds must not be negative");
            o.haveSeconds = true;
        }
        else if (f == "--gain") {
            std::string v;
            if (!value(v)) return bad("missing value after --gain");
            if (v == "auto") o.gainAuto = true;
            else if (!parseNumber(v, o.gainDb)) return bad("--gain wants a number of dB or 'auto', got: " + v);
            o.haveGain = true;
        }
        else if (f == "--set") {
            std::string v;
            if (!value(v)) return bad("missing value after --set");
            size_t eq = v.find('=');
            if (eq == std::string::npos || eq == 0 || v.find('.') == std::string::npos || v.find('.') > eq)
                return bad("--set wants owner.key=json, got: " + v);
            o.sets.push_back(v);
        }
        else return bad("unknown argument: " + f);
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------------------
// Engine setup

bool fail(const std::string& what) {
    printErr("zeesdr-cli: " + what + ": " + lastError());
    return false;
}

bool setValue(const std::string& owner, const std::string& key, const std::string& json) {
    if (zse_set_value(owner.c_str(), key.c_str(), json.c_str()) != ZSE_OK) return fail("setting " + owner + "." + key);
    return true;
}

bool listOwners(std::vector<std::string>& owners, std::string* raw = nullptr) {
    std::string j;
    if (!fetchJson([](char* b, size_t c, size_t* n) { return zse_list_owners(b, c, n); }, j)) return fail("zse_list_owners");
    owners = parseStringArray(j);
    if (raw) *raw = j;
    return true;
}

// "owner.key" -> owner, key. Prefers the longest known owner followed by '.'; falls back to the last '.'.
bool splitOwnerKey(const std::string& ok, const std::vector<std::string>& owners, std::string& owner, std::string& key) {
    size_t best = 0;
    for (const auto& o : owners)
        if (o.size() > best && o.size() + 1 < ok.size() && ok.compare(0, o.size(), o) == 0 && ok[o.size()] == '.') best = o.size();
    if (best) { owner = ok.substr(0, best); key = ok.substr(best + 1); return true; }
    size_t dot = ok.rfind('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 >= ok.size()) return false;
    owner = ok.substr(0, dot);
    key = ok.substr(dot + 1);
    return true;
}

int dumpSchema() {
    std::vector<std::string> owners;
    if (!listOwners(owners)) return kExitEngine;
    std::string out = "{\"owners\":[";
    for (size_t i = 0; i < owners.size(); ++i) out += (i ? "," : "") + jsonQuote(owners[i]);
    out += "],\"schemas\":{";
    for (size_t i = 0; i < owners.size(); ++i) {
        std::string schema;
        if (!fetchJson([&](char* b, size_t c, size_t* n) { return zse_get_schema(owners[i].c_str(), b, c, n); }, schema)) {
            fail("zse_get_schema(" + owners[i] + ")");
            return kExitEngine;
        }
        out += (i ? "," : "") + jsonQuote(owners[i]) + ":" + schema;
    }
    out += "}}";
    printLine(prettyJson(out));
    return kExitOk;
}

BOOL WINAPI onCtrl(DWORD) {
    g_stop = true;
    return TRUE;  // handled: the main loop shuts the engine down
}

std::string defaultConfigDir() {
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, static_cast<DWORD>(sizeof buf / sizeof buf[0]));
    if (n == 0 || n >= sizeof buf / sizeof buf[0]) return "ZeeSDR";
    return toUtf8(buf) + "\\ZeeSDR";
}

std::string defaultModulesDir() {
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(sizeof buf / sizeof buf[0]));
    std::wstring p(buf, n);
    size_t slash = p.find_last_of(L"\\/");
    std::wstring dir = slash == std::wstring::npos ? L"." : p.substr(0, slash);
    return toUtf8((dir + L"\\modules").c_str());
}

// Configures the engine per the options; false (message printed) on an engine error.
bool configure(const Options& o, bool& fixedCentre) {
    std::vector<std::string> owners;
    if (!listOwners(owners)) return false;

    std::string source = o.source;
    if (source.empty() && !o.file.empty()) source = "File";
    if (!source.empty() && zse_select_source(source.c_str()) != ZSE_OK) return fail("selecting source " + source);
    fixedCentre = (source == "File");
    if (!o.file.empty() && !setValue("source.File", "path", jsonQuote(o.file))) return false;

    if (o.haveBandwidth || !o.mode.empty()) {
        std::string mods;
        fetchJson([](char* b, size_t c, size_t* n) { return zse_list_modules(b, c, n); }, mods);
        const bool haveRadio = mods.find(jsonQuote("Radio")) != std::string::npos;
        if (!haveRadio) {
            if (zse_create_instance("radio", "Radio") != ZSE_OK) return fail("creating Radio instance");
            if (!listOwners(owners)) return false;
        }
    }

    // Route the Radio stream to the speakers when nothing chose an output yet.
    std::string sink;
    if (fetchJson([](char* b, size_t c, size_t* n) { return zse_get_value("core", "stream.Radio.sink", b, c, n); }, sink) &&
        sink == "\"None\"") {
        if (zse_set_value("core", "stream.Radio.sink", "\"Audio\"") != ZSE_OK)
            printErr("zeesdr-cli: note: could not route Radio to Audio: " + lastError());
    }

    if (!o.mode.empty() && !setValue("Radio", "mode", jsonQuote(o.mode))) return false;
    if (o.haveBandwidth) {
        char b[64];
        std::snprintf(b, sizeof b, "%.17g", o.bandwidth);
        if (!setValue("Radio", "bandwidth", b)) return false;
    }
    if (o.haveGain) {
        if (o.gainAuto) {
            if (!setValue("source.RTL-SDR", "gainMode", "\"auto\"")) return false;
        } else {
            char b[64];
            std::snprintf(b, sizeof b, "%.17g", o.gainDb);
            if (!setValue("source.RTL-SDR", "gainMode", "\"manual\"") || !setValue("source.RTL-SDR", "gain", b)) return false;
        }
    }
    for (const auto& s : o.sets) {
        size_t eq = s.find('=');
        std::string owner, key;
        if (!splitOwnerKey(s.substr(0, eq), owners, owner, key)) {
            printErr("zeesdr-cli: --set: cannot split owner and key in: " + s);
            return false;
        }
        if (!setValue(owner, key, s.substr(eq + 1))) return false;
    }
    return true;
}

int run(const Options& o) {
    std::string cfg = o.configDir.empty() ? defaultConfigDir() : o.configDir;
    std::string mods = o.modulesDir.empty() ? defaultModulesDir() : o.modulesDir;

    g_printTelemetry = o.telemetry;
    if (!o.dumpSchema) zse_set_event_callback(&onEvent, nullptr);  // --dump-schema stdout is pure JSON
    if (zse_init(cfg.c_str(), mods.c_str()) != ZSE_OK) {
        printErr("zeesdr-cli: zse_init failed: " + lastError());
        return kExitEngine;
    }
    int rc = kExitOk;
    bool started = false;
    do {
        if (o.dumpSchema) { rc = dumpSchema(); break; }
        bool fixedCentre = false;
        if (!configure(o, fixedCentre)) { rc = kExitEngine; break; }
        if (o.haveFreq) {
            zse_status st = zse_tune(o.freq);
            if (st == ZSE_ERR_REJECTED) {
                printLine("note: the selected source has a fixed centre frequency; --freq ignored (" + lastError() + ")");
            } else if (st != ZSE_OK) {
                fail("tuning");
                rc = kExitEngine;
                break;
            }
        }
        if (zse_start() != ZSE_OK) { fail("starting the source"); rc = kExitEngine; break; }
        started = true;
        const auto t0 = std::chrono::steady_clock::now();
        auto nextPeak = t0 + std::chrono::seconds(1);
        int64_t lastPeakSeq = -1;  // write_seq at the previous peak line
        while (!g_stop) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            auto now = std::chrono::steady_clock::now();
            if (o.haveSeconds && now - t0 >= std::chrono::duration<double>(o.seconds)) break;
            if (now >= nextPeak) {
                nextPeak += std::chrono::seconds(1);
                double peak;
                uint32_t bins;
                char line[96];
                const int64_t seq = ringWriteSeq();
                if (seq >= 0 && seq == lastPeakSeq) std::snprintf(line, sizeof line, "peak n/a (no new FFT frame)");
                else if (latestPeakDbfs(peak, bins)) std::snprintf(line, sizeof line, "peak %.1f dBFS (%u bins)", peak, bins);
                else std::snprintf(line, sizeof line, "peak n/a (no FFT frame yet)");
                if (seq >= 0) lastPeakSeq = seq;
                printLine(line);
            }
        }
    } while (false);
    if (started) zse_stop();
    zse_shutdown();  // drains the events queued so far
    zse_set_event_callback(nullptr, nullptr);
    return rc;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    Options o;
    if (!parseArgs(argc, argv, o)) return kExitBadArgs;
    if (o.help) {
        std::fputs(kHelp, stdout);
        return kExitOk;
    }
    if (o.listEventNames) {
        for (int t = 1; t <= kEventCount; ++t) std::printf("%s\n", eventName(static_cast<zse_event_type>(t)));
        return kExitOk;
    }
    // The engine logs to fd 1. Keep a private copy of the real stdout for this tool's output and point fd 1 (and so
    // the engine's log lines) at stderr, so stdout carries only events, peak lines and --dump-schema JSON.
    int realOut = _dup(1);
    if (realOut >= 0 && _dup2(2, 1) == 0) {
        g_out = _fdopen(realOut, "wb");
        if (!g_out) g_out = stdout;
    }
    SetConsoleCtrlHandler(onCtrl, TRUE);
    return run(o);
}
