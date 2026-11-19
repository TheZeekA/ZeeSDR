// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR: the rigctl protocol as pure functions (Phase 3b Task 11): line splitting, parsing and the reply bytes of
// upstream SDR++'s rigctl server (engine/sdrpp/misc_modules/rigctl_server/src/main.cpp at the pinned commit), without
// its exceptions (upstream used std::stoll). No exceptions, no allocation beyond the outputs, never reads past the
// input. Unit- and fuzz-tested in engine/tests/test_rigctl_proto.cpp.
//
// Deviations from upstream, on purpose:
//  - Empty words (leading, trailing or repeated spaces) are skipped; upstream turned a leading space into an empty
//    command and answered RPRT 1.
//  - A line longer than kMaxLine is reported once (Overlong; the server answers RPRT 1) and discarded up to its newline;
//    upstream silently cut it to 8192 bytes.
//  - F accepts only a plain decimal number with an optional fraction, finite, 0 < hz <= 1e12 (upstream: std::stoll,
//    which threw on garbage). The reply truncates to uint64_t as upstream.
//  - M: any negative bandwidth means "keep" (upstream: only values parsed as > 0 were applied); more than 1 000 000 Hz
//    is refused. The bandwidth's character check (digits, an optional leading '-') is upstream's.
//  - A compound command (several letters, as "fm") has at most kMaxCompound letters.
#pragma once
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace zeesdr::rigctl {

constexpr size_t kMaxLine = 1024;
constexpr size_t kMaxCompound = 8;
constexpr int kMaxBandwidth = 1000000;

// Feeds bytes, yields complete lines. A '\r' right before '\n' is dropped; NUL ends nothing. A line that grows past
// kMaxLine yields Overlong once and is then discarded up to its '\n'.
class LineSplitter {
public:
    enum class Kind { Line, Overlong };
    void feed(std::span<const uint8_t> in, std::vector<std::pair<Kind, std::string>>& out) {
        for (uint8_t b : in) {
            const char c = static_cast<char>(b);
            if (discarding_) {
                if (c == '\n') discarding_ = false;
                continue;
            }
            if (c == '\n') {
                if (!cur_.empty() && cur_.back() == '\r') cur_.pop_back();
                out.emplace_back(Kind::Line, std::move(cur_));
                cur_.clear();
                continue;
            }
            if (cur_.size() >= kMaxLine) {
                out.emplace_back(Kind::Overlong, std::string());
                cur_.clear();
                discarding_ = true;
                continue;
            }
            cur_.push_back(c);
        }
    }
    // A line has started but not ended (ruling I5: the server drops it after 30 s).
    bool hasPartial() const { return !cur_.empty() || discarding_; }
    // Drops the started line. An over-long line keeps being discarded up to its newline (security review): its tail
    // must never be read as a command.
    void dropPartial() { cur_.clear(); }

private:
    std::string cur_;
    bool discarding_ = false;
};

enum class Op { SetFreq, GetFreq, SetMode, GetMode, SetVfo, GetVfo, ChkVfo, GetSplit /* s */, SetSplit /* S */,
                RecorderStart, RecorderStop, Quit, Start, Stop, DumpState, GetPowerstat, ModeQuery, Invalid };

struct Request {
    Op op = Op::Invalid;
    double hz = 0;          // SetFreq
    std::string mode;       // SetMode: the ZeeSDR radio mode (NFM, WFM, AM, DSB, USB, CW, LSB, RAW)
    int bandwidth = 0;      // SetMode: Hz, 0 = keep the current bandwidth
    std::string vfo;        // SetVfo: "VFO"
};

// ZeeSDR radio mode -> rigctl mode (upstream radioModeToString); "" when unknown.
inline std::string_view modeToRig(std::string_view m) {
    if (m == "NFM") return "FM";
    if (m == "WFM" || m == "AM" || m == "DSB" || m == "USB" || m == "CW" || m == "LSB" || m == "RAW") return m;
    return "";
}
// rigctl mode -> ZeeSDR radio mode; nullopt when unknown (case-sensitive, as upstream).
inline std::optional<std::string> modeFromRig(std::string_view m) {
    if (m == "FM") return std::string("NFM");
    if (m == "WFM" || m == "AM" || m == "DSB" || m == "USB" || m == "CW" || m == "LSB" || m == "RAW") return std::string(m);
    return std::nullopt;
}

namespace detail {

inline std::vector<std::string_view> words(std::string_view line) {
    std::vector<std::string_view> out;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && line[i] == ' ') i++;
        const size_t start = i;
        while (i < line.size() && line[i] != ' ') i++;
        if (i > start) out.push_back(line.substr(start, i - start));
    }
    return out;
}

// [0-9]+(\.[0-9]*)?, finite, 0 < hz <= 1e12
inline std::optional<double> parseHz(std::string_view s) {
    size_t i = 0, digits = 0;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') i++, digits++;
    if (digits == 0) return std::nullopt;
    if (i < s.size() && s[i] == '.') {
        i++;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') i++;
    }
    if (i != s.size() || s.size() > 64) return std::nullopt;
    double v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc() || r.ptr != s.data() + s.size() || !std::isfinite(v) || !(v > 0) || v > 1e12) return std::nullopt;
    return v;
}

// Upstream's check (digits, '-' only first), then range: negative = keep (0), 0..kMaxBandwidth.
inline std::optional<int> parseBandwidth(std::string_view s) {
    if (s.empty()) return std::nullopt;
    for (size_t i = 0; i < s.size(); i++)
        if (!(s[i] >= '0' && s[i] <= '9') && !(s[i] == '-' && i == 0)) return std::nullopt;
    if (s == "-") return 0;  // upstream: atoi("-") = 0, keep
    if (s[0] == '-') {
        for (size_t i = 1; i < s.size(); i++)
            if (s[i] < '0' || s[i] > '9') return std::nullopt;
        return 0;  // any negative: keep
    }
    long long v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc() || r.ptr != s.data() + s.size() || v > kMaxBandwidth) return std::nullopt;
    return static_cast<int>(v);
}

inline Request parseCommand(std::string_view cmd, const std::vector<std::string_view>& args) {
    Request r;
    const size_t n = args.size() + 1;  // upstream's parts.size()
    auto is = [&](std::string_view a, std::string_view b = {}) { return cmd == a || (!b.empty() && cmd == b); };
    if (is("F", "\\set_freq")) {
        if (n != 2) return r;
        if (auto hz = parseHz(args[0])) {
            r.op = Op::SetFreq;
            r.hz = *hz;
        }
        return r;
    }
    if (is("f", "\\get_freq")) return Request{Op::GetFreq};
    if (is("M", "\\set_mode")) {
        if (n >= 2 && args[0] == "?") return Request{Op::ModeQuery};
        if (n != 3) return r;
        const auto bw = parseBandwidth(args[1]);
        const auto mode = modeFromRig(args[0]);
        if (!bw || !mode) return r;
        r.op = Op::SetMode;
        r.mode = *mode;
        r.bandwidth = *bw;
        return r;
    }
    if (is("m", "\\get_mode")) return Request{Op::GetMode};
    if (is("V", "\\set_vfo")) {
        if (n != 2) return r;
        if (args[0] == "?") return Request{Op::GetVfo};  // upstream answers "VFO\n", as for get_vfo
        if (args[0] != "VFO") return r;
        r.op = Op::SetVfo;
        r.vfo = "VFO";
        return r;
    }
    if (is("v", "\\get_vfo")) return Request{Op::GetVfo};
    if (is("\\chk_vfo")) return Request{Op::ChkVfo};
    if (is("s")) return Request{Op::GetSplit};
    if (is("S")) return Request{Op::SetSplit};
    if (is("AOS", "\\recorder_start")) return Request{Op::RecorderStart};
    if (is("LOS", "\\recorder_stop")) return Request{Op::RecorderStop};
    if (is("q", "\\quit")) return Request{Op::Quit};
    if (is("\\start")) return Request{Op::Start};
    if (is("\\stop")) return Request{Op::Stop};
    if (is("\\dump_state")) return Request{Op::DumpState};
    if (is("\\get_powerstat")) return Request{Op::GetPowerstat};
    return r;
}

}  // namespace detail

// One line -> its requests: none for an empty line, several for a compound command ("fm" -> GetFreq, GetMode; each
// letter gets the same arguments, as upstream), {Invalid} for more than kMaxCompound letters or anything unknown.
inline std::vector<Request> parseLine(std::string_view line) {
    const auto w = detail::words(line);
    if (w.empty()) return {};
    const std::vector<std::string_view> args(w.begin() + 1, w.end());
    const std::string_view first = w[0];
    if (first.size() > 1 && first[0] != '\\' && first != "AOS" && first != "LOS") {
        if (first.size() > kMaxCompound) return {Request{Op::Invalid}};
        std::vector<Request> out;
        for (size_t i = 0; i < first.size(); i++) out.push_back(detail::parseCommand(first.substr(i, 1), args));
        return out;
    }
    return {detail::parseCommand(first, args)};
}

// Upstream's \dump_state reply, byte for byte.
inline std::string_view dumpState() {
    static constexpr std::string_view k =
        "0\n"
        "2\n"
        "1\n"
        "0.000000 10000000000.000000 0x2ef -1 -1 0x1 0x0\n"
        "0 0 0 0 0 0 0\n"
        "0 0 0 0 0 0 0\n"
        "0xef 1\n"
        "0xef 0\n"
        "0 0\n"
        "0x82 500\n"
        "0x82 200\n"
        "0x82 2000\n"
        "0x221 10000\n"
        "0x221 5000\n"
        "0x221 20000\n"
        "0x0c 2700\n"
        "0x0c 1400\n"
        "0x0c 3900\n"
        "0x40 160000\n"
        "0x40 120000\n"
        "0x40 200000\n"
        "0 0\n"
        "0\n"
        "0\n"
        "0\n"
        "0\n"
        "0\n"
        "0\n"
        "0\n"
        "0\n"
        "0x40000020\n"
        "0x20\n"
        "0\n"
        "0\n";
    return k;
}

// The reply bytes for a request (upstream's). hz/mode/bandwidth are the values for gets; status the RPRT code for sets.
// Quit, Start and Stop send nothing ("").
inline std::string reply(Op op, double hz, std::string_view mode, int bandwidth, int status) {
    switch (op) {
        case Op::GetFreq: {
            const uint64_t v = (std::isfinite(hz) && hz > 0) ? (hz >= 1.8e19 ? UINT64_MAX : static_cast<uint64_t>(hz)) : 0;
            char b[32];
            std::snprintf(b, sizeof b, "%llu\n", static_cast<unsigned long long>(v));
            return b;
        }
        case Op::GetMode: return std::string(mode) + "\n" + std::to_string(bandwidth) + "\n";
        case Op::ModeQuery: return "FM WFM AM DSB USB CW LSB RAW\n";
        case Op::GetVfo: return "VFO\n";
        case Op::ChkVfo: return "CHKVFO 0\n";
        case Op::GetSplit: return "0\nVFOA\n";
        case Op::DumpState: return std::string(dumpState());
        case Op::GetPowerstat: return "1\n";
        case Op::Quit:
        case Op::Start:
        case Op::Stop: return "";
        case Op::Invalid: return "RPRT 1\n";
        case Op::SetFreq:
        case Op::SetMode:
        case Op::SetVfo:
        case Op::SetSplit:
        case Op::RecorderStart:
        case Op::RecorderStop: return "RPRT " + std::to_string(status) + "\n";
    }
    return "RPRT 1\n";
}

// ---- Client side (Task 13) ----

// A get_freq reply line: digits[.digits], finite, 0 < hz <= 1e12.
inline std::optional<double> parseFreqReply(std::string_view line) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
    return detail::parseHz(line);
}

// "RPRT <int>" (int within int range, optional '-').
inline std::optional<int> parseReport(std::string_view line) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
    if (line.size() < 6 || line.substr(0, 5) != "RPRT ") return std::nullopt;
    const std::string_view num = line.substr(5);
    int v = 0;
    const auto r = std::from_chars(num.data(), num.data() + num.size(), v);
    if (r.ec != std::errc() || r.ptr != num.data() + num.size()) return std::nullopt;
    return v;
}

}  // namespace zeesdr::rigctl
