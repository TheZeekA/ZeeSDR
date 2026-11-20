// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR: the recorder's naming and sizing rules as pure functions (unit-tested in engine/tests/test_recorder_logic.cpp).
// Upstream built the file name with std::regex on the GUI's template and joined it to the folder as a string; ZeeSDR
// sanitises every part for Windows (ruling I2 of Phase 3a) and never overwrites a file.
#pragma once
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>
#include <string_view>
#include <vector>

namespace zeesdr::rec {

enum class SampleType { Int16, Float32 };  // ruling I4: baseband and audio offer only these

constexpr uint64_t kMaxWavDataBytes = 0xF0000000ull;  // a part rolls over before the 4 GiB RIFF limit
constexpr uint64_t kMinFreeBytes = 200ull << 20;      // recording stops (or is refused) below 200 MB free
constexpr size_t kMaxNameChars = 180;
constexpr size_t kMaxLabelChars = 40;
constexpr size_t kMaxTemplateChars = 200;
constexpr const char* kDefaultTemplate = "$t_$y-$M-$d_$h-$m-$s_$f_$n";

struct NameFields {
    std::string type;  // "audio" or "baseband"
    double hz = 0;
    std::tm when{};
    std::string label;  // already sanitised (sanitizeLabel)
};

inline bool fileNameChar(char c) {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) || c == ' ' || c == '.' || c == '_' || c == '(' || c == ')' || c == '-';
}

// The station label the shell passes ($n): digits followed by "Hz" are removed (the frequency already has $f), only
// [A-Za-z0-9 ._-] is kept, runs of spaces collapse, trimmed, at most 40 characters.
inline std::string sanitizeLabel(std::string_view in) {
    std::string s;
    for (size_t i = 0; i < in.size(); i++) {
        if (std::isdigit(static_cast<unsigned char>(in[i]))) {
            size_t j = i;
            while (j < in.size() && std::isdigit(static_cast<unsigned char>(in[j]))) j++;
            if (j + 2 <= in.size() && (in[j] == 'H' || in[j] == 'h') && (in[j + 1] == 'z' || in[j + 1] == 'Z')) {
                i = j + 1;  // drop "<digits>Hz"
                continue;
            }
        }
        const char c = in[i];
        const unsigned char u = static_cast<unsigned char>(c);
        if (std::isalnum(u) || c == '.' || c == '_' || c == '-') s.push_back(c);
        else if (c == ' ' && !s.empty() && s.back() != ' ') s.push_back(' ');
    }
    while (!s.empty() && s.back() == ' ') s.pop_back();
    if (s.size() > kMaxLabelChars) s.resize(kMaxLabelChars);
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

// A template the user may set: at most 200 characters, none of \ / : * ? " < > | and no control character.
inline bool templateValid(std::string_view t) {
    if (t.empty() || t.size() > kMaxTemplateChars) return false;
    for (char c : t) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x20 || std::string_view("\\/:*?\"<>|").find(c) != std::string_view::npos) return false;
    }
    return true;
}

// Baseband files must carry the centre frequency for ZeeSDR's File source: a template without $f gets "_$f".
inline std::string ensureFrequencyToken(std::string templ) {
    if (templ.find("$f") == std::string::npos) templ += "_$f";
    return templ;
}

// Ruling I2: a name Windows accepts. Trailing dots and spaces are trimmed; a reserved device name (CON, PRN, AUX, NUL,
// COM1-9, LPT1-9, compared without case, also before an extension) gets a "_" prefix; never empty.
inline std::string safeFileName(std::string s) {
    while (!s.empty() && (s.back() == '.' || s.back() == ' ')) s.pop_back();
    while (!s.empty() && s.front() == ' ') s.erase(s.begin());
    if (s.empty()) return "recording";
    std::string base = s.substr(0, s.find('.'));
    while (!base.empty() && base.back() == ' ') base.pop_back();  // Windows trims spaces before the extension
    for (char& c : base) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    const bool numbered = base.size() == 4 && (base.rfind("COM", 0) == 0 || base.rfind("LPT", 0) == 0) && base[3] >= '1' && base[3] <= '9';
    if (base == "CON" || base == "PRN" || base == "AUX" || base == "NUL" || base == "CONIN$" || base == "CONOUT$" || numbered)
        s = "_" + s;
    return s;
}

// Expands the template: $t type, $f "<integer Hz>Hz", $h $m $s $d $M (two digits), $y (four digits), $n label. An
// empty $n also removes one adjacent "_" or "-" (the one before it, else the one after). Characters outside
// [A-Za-z0-9 ._()-] become "_"; at most 180 characters; then safeFileName (never empty).
inline std::string expandName(std::string_view templ, const NameFields& f) {
    auto two = [](int v) {
        char b[8];
        std::snprintf(b, sizeof b, "%02d", v);
        return std::string(b);
    };
    std::string out;
    std::vector<bool> token;  // per character of out: it came from an expanded token (review M3: never cut those)
    for (size_t i = 0; i < templ.size(); i++) {
        if (templ[i] != '$' || i + 1 >= templ.size()) {
            out.push_back(templ[i]);
            token.push_back(false);
            continue;
        }
        const char k = templ[i + 1];
        std::string v;
        bool known = true;
        switch (k) {
            case 't': v = f.type; break;
            case 'f': {
                char b[40];
                std::snprintf(b, sizeof b, "%.0fHz", std::isfinite(f.hz) ? std::round(f.hz) : 0.0);
                v = b;
                break;
            }
            case 'h': v = two(f.when.tm_hour); break;
            case 'm': v = two(f.when.tm_min); break;
            case 's': v = two(f.when.tm_sec); break;
            case 'd': v = two(f.when.tm_mday); break;
            case 'M': v = two(f.when.tm_mon + 1); break;
            case 'y': {
                char b[8];
                std::snprintf(b, sizeof b, "%04d", f.when.tm_year + 1900);
                v = b;
                break;
            }
            case 'n':
                v = f.label;
                if (v.empty()) {
                    if (!out.empty() && (out.back() == '_' || out.back() == '-')) {
                        out.pop_back();
                        token.pop_back();
                    }
                    else if (i + 2 < templ.size() && (templ[i + 2] == '_' || templ[i + 2] == '-')) i++;
                }
                break;
            default: known = false;
        }
        if (!known) {
            out.push_back('$');
            token.push_back(false);
            continue;
        }
        out += v;
        token.insert(token.end(), v.size(), true);
        i++;
    }
    for (char& c : out)
        if (!fileNameChar(c)) c = '_';
    // Over the limit: shorten literal template text only, from the end of its longest run, so the frequency and time
    // survive (the File source reads "<Hz>Hz" back) and short separators between tokens stay; only tokens longer than
    // the limit on their own are cut.
    while (out.size() > kMaxNameChars) {
        size_t bestEnd = 0, bestLen = 0;
        for (size_t i = 0; i < out.size();) {
            if (token[i]) {
                i++;
                continue;
            }
            size_t j = i;
            while (j < out.size() && !token[j]) j++;
            if (j - i > bestLen) {
                bestLen = j - i;
                bestEnd = j;
            }
            i = j;
        }
        if (bestLen == 0) break;
        out.erase(bestEnd - 1, 1);
        token.erase(token.begin() + static_cast<std::ptrdiff_t>(bestEnd - 1));
    }
    if (out.size() > kMaxNameChars) out.resize(kMaxNameChars);
    return safeFileName(out);
}

// "<base>_part<n>" for parts after the first (part 1 is the base itself).
inline std::string partName(const std::string& base, int part) {
    return part <= 1 ? base : base + "_part" + std::to_string(part);
}

// "<name>" for attempt 1, then "<name> (2)", "<name> (3)" ... (ruling I2: never overwrite).
inline std::string uniqueName(const std::string& name, int attempt) {
    return attempt <= 1 ? name : name + " (" + std::to_string(attempt) + ")";
}

inline uint64_t bytesPerSecond(double rate, int channels, SampleType t) {
    if (!(rate > 0) || !std::isfinite(rate) || channels <= 0) return 0;
    return static_cast<uint64_t>(std::llround(rate)) * static_cast<uint64_t>(channels) * (t == SampleType::Float32 ? 4u : 2u);
}

}  // namespace zeesdr::rec
