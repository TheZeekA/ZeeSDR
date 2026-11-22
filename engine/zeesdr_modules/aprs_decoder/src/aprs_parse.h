// SPDX-License-Identifier: GPL-3.0-or-later
// APRS payload parser (ZeeSDR-own, Phase 4b Task 8). Pure code; the payload is untrusted text from the air.
// Understood: position with and without a timestamp (plain and compressed), Mic-E, object, status, message; weather,
// telemetry and everything else is shown as plain text under its kind. Coordinates are range-checked and only ever
// formatted as text. Nothing is logged here. Reference: the APRS Protocol Reference 1.0.1 (Tapr, 2000), chapters 5 to 10
// and 12 (the position, compressed position, Mic-E, object, message and status formats), written from the public text.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include "ax25.h"

namespace aprs {

struct AprsPacket {
    std::string type;      // "Position", "Mic-E", "Object", "Status", "Message", "Weather", "Telemetry", "Other"
    std::string to;        // the addressee of a message, otherwise the AX.25 destination
    std::string position;  // "36.8700 S, 174.7700 E" or empty
    std::string text;      // the comment or message body (raw: the engine cleans it before it is shown)
};

namespace detail {

inline bool isDigit(char c) { return c >= '0' && c <= '9'; }

inline std::string fmtPos(double lat, double lon) {
    char b[64];
    std::snprintf(b, sizeof b, "%.4f %c, %.4f %c", std::fabs(lat), lat < 0 ? 'S' : 'N', std::fabs(lon), lon < 0 ? 'W' : 'E');
    return b;
}

// "DDMM.mm" with spaces for lost precision: degrees digits, minutes digits, '.' in the right place
inline bool parseDm(const std::string& s, size_t at, int degDigits, double& out) {
    if (at + static_cast<size_t>(degDigits) + 5 > s.size()) return false;
    auto digit = [&](size_t i, int& v) {
        const char c = s[i];
        if (c == ' ') {  // position ambiguity
            v = 0;
            return true;
        }
        if (!isDigit(c)) return false;
        v = c - '0';
        return true;
    };
    int deg = 0;
    for (int i = 0; i < degDigits; i++) {
        int v;
        if (!digit(at + static_cast<size_t>(i), v)) return false;
        deg = deg * 10 + v;
    }
    const size_t m = at + static_cast<size_t>(degDigits);
    int m1, m2, h1, h2;
    if (!digit(m, m1) || !digit(m + 1, m2) || s[m + 2] != '.' || !digit(m + 3, h1) || !digit(m + 4, h2)) return false;
    const int minutes = m1 * 10 + m2;
    if (minutes >= 60) return false;
    out = deg + (minutes + (h1 * 10 + h2) / 100.0) / 60.0;
    return true;
}

// Position starting at s[at]: uncompressed "DDMM.mmN/DDDMM.mmEs" or compressed (13 characters). Sets `pos` and the
// offset where the comment starts.
inline bool parsePosition(const std::string& s, size_t at, std::string& pos, size_t& commentAt) {
    if (at >= s.size()) return false;
    if (isDigit(s[at]) || s[at] == ' ') {
        double lat, lon;
        if (at + 19 > s.size() || !parseDm(s, at, 2, lat)) return false;
        const char ns = s[at + 7];
        if (ns != 'N' && ns != 'S') return false;
        if (!parseDm(s, at + 9, 3, lon)) return false;
        const char ew = s[at + 17];
        if (ew != 'E' && ew != 'W') return false;
        if (lat > 90.0 || lon > 180.0) return false;
        pos = fmtPos(ns == 'S' ? -lat : lat, ew == 'W' ? -lon : lon);
        commentAt = at + 19;
        return true;
    }
    if (at + 13 > s.size()) return false;
    auto b91 = [&](size_t i, double& v) {
        v = 0;
        for (size_t k = 0; k < 4; k++) {
            const int c = static_cast<unsigned char>(s[i + k]);
            if (c < 33 || c > 124) return false;
            v = v * 91 + (c - 33);
        }
        return true;
    };
    double la, lo;
    if (!b91(at + 1, la) || !b91(at + 5, lo)) return false;
    const double lat = 90.0 - la / 380926.0, lon = -180.0 + lo / 190463.0;
    if (lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0) return false;
    pos = fmtPos(lat, lon);
    commentAt = at + 13;
    return true;
}

inline std::string trimRight(std::string s) {
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

inline bool inPtoZ(char c) { return c >= 'P' && c <= 'Z'; }

// Mic-E (APRS101 chapter 10): the latitude is in the destination address, the rest in the first bytes of the payload.
// Each of the six destination characters carries one latitude digit; the fourth also says north or south, the fifth
// adds 100 to the longitude degrees, the sixth says west or east.
inline bool parseMicE(const std::string& dst, const std::string& info, std::string& pos, std::string& comment) {
    if (dst.size() < 6 || info.size() < 9) return false;
    int d[6];
    for (size_t i = 0; i < 6; i++) {
        const char c = dst[i];
        if (c >= '0' && c <= '9') d[i] = c - '0';
        else if (c >= 'A' && c <= 'J') d[i] = c - 'A';
        else if (c >= 'P' && c <= 'Y') d[i] = c - 'P';
        else if (c == 'K' || c == 'L' || c == 'Z') d[i] = 0;  // lost precision
        else return false;
    }
    const bool north = inPtoZ(dst[3]);
    const bool lonOffset = inPtoZ(dst[4]);
    const bool west = inPtoZ(dst[5]);
    const double latMin = d[2] * 10 + d[3] + (d[4] * 10 + d[5]) / 100.0;
    if (latMin >= 60.0) return false;
    const double lat = d[0] * 10 + d[1] + latMin / 60.0;
    if (lat > 90.0) return false;
    const int b1 = static_cast<unsigned char>(info[1]), b2 = static_cast<unsigned char>(info[2]), b3 = static_cast<unsigned char>(info[3]);
    if (b1 < 28 || b2 < 28 || b3 < 28) return false;
    int lonDeg = b1 - 28;
    if (lonOffset) lonDeg += 100;
    if (lonDeg >= 180 && lonDeg <= 189) lonDeg -= 80;
    else if (lonDeg >= 190 && lonDeg <= 199) lonDeg -= 190;
    int lonMin = b2 - 28;
    if (lonMin >= 60) lonMin -= 60;
    const int lonHund = b3 - 28;
    if (lonDeg > 180 || lonMin >= 60 || lonHund > 99) return false;
    const double lon = lonDeg + (lonMin + lonHund / 100.0) / 60.0;
    if (lon > 180.0) return false;
    pos = fmtPos(north ? lat : -lat, west ? -lon : lon);
    comment = info.substr(9);
    return true;
}

}  // namespace detail

inline AprsPacket parseAprs(const Ax25Frame& f) {
    AprsPacket p;
    p.to = f.dst;
    const std::string& s = f.info;
    auto other = [&] {
        p.type = "Other";
        p.position.clear();
        p.text = s;
    };
    if (s.empty()) {
        other();
        return p;
    }
    size_t commentAt = 0;
    switch (s[0]) {
        case '!':
        case '=':
            if (detail::parsePosition(s, 1, p.position, commentAt)) {
                p.type = "Position";
                p.text = s.substr(commentAt);
            }
            else other();
            break;
        case '/':
        case '@':  // a seven character timestamp first
            if (s.size() > 8 && detail::parsePosition(s, 8, p.position, commentAt)) {
                p.type = "Position";
                p.text = s.substr(commentAt);
            }
            else other();
            break;
        case '`':
        case '\'': {
            std::string comment;
            if (detail::parseMicE(f.dst, s, p.position, comment)) {
                p.type = "Mic-E";
                p.text = comment;
            }
            else other();
            break;
        }
        case ':':  // ":ADDRESSEE:text{number"
            if (s.size() >= 11 && s[10] == ':') {
                p.type = "Message";
                p.to = detail::trimRight(s.substr(1, 9));
                std::string text = s.substr(11);
                const size_t brace = text.rfind('{');  // the message number
                if (brace != std::string::npos && text.size() - brace <= 6) text.resize(brace);
                p.text = text;
            }
            else other();
            break;
        case ';':  // ";NAME_____*DDHHMMzPOSITION"
            if (s.size() >= 18 && (s[10] == '*' || s[10] == '_') && detail::parsePosition(s, 18, p.position, commentAt)) {
                p.type = "Object";
                p.text = detail::trimRight(s.substr(1, 9)) + (s[10] == '_' ? " (removed) " : ": ") + s.substr(commentAt);
            }
            else other();
            break;
        case '>':
            p.type = "Status";
            p.text = s.substr(1);
            break;
        case '_':
            p.type = "Weather";
            p.text = s.substr(1);
            break;
        case 'T':
            if (s.size() > 1 && s[1] == '#') {
                p.type = "Telemetry";
                p.text = s.substr(2);
            }
            else other();
            break;
        default: other();
    }
    return p;
}

// A token bucket for table rows: a burst of packets (a repeater echoing, a noisy channel that happens to pass the CRC,
// a hostile flood) cannot flood the view. `allow` is called with a millisecond clock.
class RowLimiter {
public:
    explicit RowLimiter(double perSecond = 20.0, double burst = 60.0) : rate_(perSecond), burst_(burst), tokens_(burst) {}
    bool allow(int64_t nowMs) {
        if (last_ != 0) tokens_ = std::min(burst_, tokens_ + rate_ * static_cast<double>(nowMs - last_) / 1000.0);
        last_ = nowMs;
        if (tokens_ >= 1.0) {
            tokens_ -= 1.0;
            return true;
        }
        dropped_++;
        return false;
    }
    uint64_t dropped() const { return dropped_; }
    void reset() {
        tokens_ = burst_;
        last_ = 0;
        dropped_ = 0;
    }

private:
    double rate_, burst_, tokens_;
    int64_t last_ = 0;
    uint64_t dropped_ = 0;
};

}  // namespace aprs
