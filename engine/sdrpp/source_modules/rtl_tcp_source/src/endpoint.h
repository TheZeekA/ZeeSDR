// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR addition (not upstream): parses the rtl_tcp server address the user types (or the config file holds).
// The text is untrusted input. Header-only and free of SDR++/Winsock dependencies, so it can be unit-tested
// (engine/tests/test_rtl_tcp.cpp).
//
// Accepted (after trimming whitespace and an optional, case-insensitive "rtl_tcp://" or "tcp://" prefix):
//   name             raspberrypi.local     [A-Za-z0-9.-], labels of 1..63 characters, at most 253 in total
//   name:port        pi.local:1235
//   IPv4[:port]      192.168.1.20:1234     an all-numeric name must be a dotted quad with octets 0..255
//   [IPv6][:port]    [::1]:1234
//   IPv6             ::1                   two or more colons, no port (and no zone id)
// Ports are 1..65535. Anything else is refused with one plain-language sentence.
#pragma once
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace zeesdr {

struct RtlTcpEndpoint {
    bool ok = false;
    std::string host;         // without brackets
    std::optional<int> port;  // absent: the caller's default (1234)
    std::string error;        // set when !ok
};

namespace endpoint_detail {

inline constexpr std::size_t kMaxInput = 512;  // longer text is refused before any parsing
inline constexpr std::size_t kMaxName = 253;
inline constexpr std::size_t kMaxLabel = 63;

inline bool isDigit(char c) { return c >= '0' && c <= '9'; }
inline bool isHex(char c) { return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
inline bool isAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
inline bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f'; }

inline bool startsWithNoCase(std::string_view s, std::string_view lowerPrefix) {
    if (s.size() < lowerPrefix.size()) return false;
    for (std::size_t i = 0; i < lowerPrefix.size(); i++) {
        char a = s[i];
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (a != lowerPrefix[i]) return false;
    }
    return true;
}

// 1..65535, decimal digits only (leading zeros allowed, at most 5 digits).
inline std::optional<int> parsePort(std::string_view s) {
    if (s.empty() || s.size() > 5) return std::nullopt;
    int v = 0;
    for (char c : s) {
        if (!isDigit(c)) return std::nullopt;
        v = v * 10 + (c - '0');
    }
    if (v < 1 || v > 65535) return std::nullopt;
    return v;
}

// Dotted quad, each octet 0..255 with 1..3 digits.
inline bool isIpv4(std::string_view s) {
    int parts = 0;
    std::size_t i = 0;
    while (true) {
        std::size_t start = i;
        int v = 0;
        while (i < s.size() && isDigit(s[i])) {
            if (i - start >= 3) return false;
            v = v * 10 + (s[i] - '0');
            i++;
        }
        if (i == start || v > 255) return false;
        if (i - start > 1 && s[start] == '0') return false;  // "020": Windows resolvers read it as octal
        parts++;
        if (i == s.size()) break;
        if (s[i] != '.' || parts == 4) return false;
        i++;
    }
    return parts == 4;
}

// Host name: [A-Za-z0-9.-], labels 1..63, total <= 253. A name made only of digits and dots is an IPv4 address and
// must be a valid one (so "1234" or "1.2.3.256" never reaches the resolver, which would read them as numbers).
inline bool isHostName(std::string_view s) {
    if (s.empty() || s.size() > kMaxName) return false;
    bool numeric = true;
    std::size_t label = 0;
    for (char c : s) {
        if (c == '.') {
            if (label == 0) return false;  // leading or doubled dot
            label = 0;
            continue;
        }
        if (!isDigit(c) && !isAlpha(c) && c != '-') return false;
        if (!isDigit(c)) numeric = false;
        if (++label > kMaxLabel) return false;
    }
    if (label == 0) return false;  // trailing dot
    return numeric ? isIpv4(s) : true;
}

// IPv6 text form: groups of 1..4 hex digits separated by ':', at most one "::" (then at most 7 groups, else exactly
// 8), optionally ending in an IPv4 dotted quad that counts as two groups. No zone id.
inline bool isIpv6(std::string_view s) {
    if (s.size() < 2 || s.size() > 45) return false;
    const std::size_t dbl = s.find("::");
    if (dbl != std::string_view::npos && s.find("::", dbl + 1) != std::string_view::npos) return false;
    int groups = 0;
    std::size_t i = 0;
    if (s.substr(0, 2) == "::") i = 2;
    else if (s[0] == ':') return false;
    while (i < s.size()) {
        std::size_t start = i;
        while (i < s.size() && isHex(s[i])) i++;
        if (i < s.size() && s[i] == '.') {  // embedded IPv4: must be the last part
            if (!isIpv4(s.substr(start))) return false;
            groups += 2;
            break;
        }
        std::size_t len = i - start;
        if (len == 0 || len > 4) return false;
        groups++;
        if (i == s.size()) break;
        if (s[i] != ':') return false;
        i++;
        if (i == s.size()) return false;  // trailing single ':'
        if (s[i] == ':') {
            if (i - 1 != dbl) return false;
            i++;  // a trailing "::" ends the loop
        }
    }
    return dbl != std::string_view::npos ? groups <= 7 : groups == 8;
}

}  // namespace endpoint_detail

inline constexpr const char* kRtlTcpEndpointError =
    "Type a computer name or IP address, like 192.168.1.20 or raspberrypi.local (optionally followed by :1234).";

// Never throws; any failure returns ok == false with kRtlTcpEndpointError.
inline RtlTcpEndpoint parseRtlTcpEndpoint(std::string_view text) {
    using namespace endpoint_detail;
    RtlTcpEndpoint bad;
    bad.error = kRtlTcpEndpointError;
    if (text.size() > kMaxInput) return bad;

    while (!text.empty() && isSpace(text.front())) text.remove_prefix(1);
    while (!text.empty() && isSpace(text.back())) text.remove_suffix(1);
    if (startsWithNoCase(text, "rtl_tcp://")) text.remove_prefix(10);
    else if (startsWithNoCase(text, "tcp://")) text.remove_prefix(6);
    if (text.empty()) return bad;

    std::string_view host;
    std::optional<int> port;
    if (text.front() == '[') {
        const std::size_t close = text.find(']');
        if (close == std::string_view::npos) return bad;
        host = text.substr(1, close - 1);
        if (!isIpv6(host)) return bad;
        const std::string_view rest = text.substr(close + 1);
        if (!rest.empty()) {
            if (rest.front() != ':') return bad;
            port = parsePort(rest.substr(1));
            if (!port) return bad;
        }
    } else {
        std::size_t colons = 0;
        for (char c : text) colons += c == ':';
        if (colons >= 2) {
            host = text;
            if (!isIpv6(host)) return bad;
        } else if (colons == 1) {
            const std::size_t c = text.find(':');
            host = text.substr(0, c);
            if (!isHostName(host)) return bad;
            port = parsePort(text.substr(c + 1));
            if (!port) return bad;
        } else {
            host = text;
            if (!isHostName(host)) return bad;
        }
    }

    RtlTcpEndpoint ok;
    ok.ok = true;
    ok.host = std::string(host);
    ok.port = port;
    return ok;
}

}  // namespace zeesdr
