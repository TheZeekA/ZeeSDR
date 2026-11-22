// SPDX-License-Identifier: GPL-3.0-or-later
// AX.25 UI frame parser for APRS (ZeeSDR-own, Phase 4b Task 8). Pure code; every length is checked before it indexes.
//   address block: destination, source, then up to 8 digipeaters, 7 bytes each (six callsign characters shifted left
//   by one, then a byte with the SSID in bits 1 to 4, the "has been repeated" flag in bit 7 and, in bit 0, the end of
//   the address block); then control 0x03 (unnumbered information) and PID 0xF0 (no layer 3); the rest is the payload.
// Anything else (connected-mode frames, other PIDs, more than 8 digipeaters, characters that are not printable) is
// not an APRS packet and is dropped.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace aprs {

struct Ax25Frame {
    std::string src, dst;
    std::vector<std::string> digis;  // "WIDE1-1*" for a hop that has been used
    std::string info;                // the payload, raw bytes
};

namespace detail {
inline bool parseAddress(const uint8_t* a, std::string& out, bool& last, bool& repeated) {
    std::string call;
    for (int i = 0; i < 6; i++) {
        const uint8_t c = static_cast<uint8_t>(a[i] >> 1);
        if (a[i] & 1) return false;  // the end-of-address bit belongs in the last byte only
        if (c < 0x20 || c > 0x7E) return false;
        call += static_cast<char>(c);
    }
    while (!call.empty() && call.back() == ' ') call.pop_back();
    if (call.empty()) return false;
    const int ssid = (a[6] >> 1) & 0x0F;
    if (ssid) call += "-" + std::to_string(ssid);
    out = call;
    last = (a[6] & 1) != 0;
    repeated = (a[6] & 0x80) != 0;
    return true;
}
}  // namespace detail

inline bool parseAx25(const uint8_t* d, size_t n, Ax25Frame& f) {
    if (n < 16) return false;
    f = Ax25Frame();
    bool last = false, rep = false;
    if (!detail::parseAddress(d, f.dst, last, rep) || last) return false;
    if (!detail::parseAddress(d + 7, f.src, last, rep)) return false;
    size_t pos = 14;
    int digis = 0;
    while (!last) {
        if (digis >= 8 || pos + 7 > n) return false;  // more than 8 digipeaters, or the block runs past the frame
        std::string call;
        if (!detail::parseAddress(d + pos, call, last, rep)) return false;
        f.digis.push_back(rep ? call + "*" : call);
        pos += 7;
        digis++;
    }
    if (pos + 2 > n) return false;
    if (d[pos] != 0x03 || d[pos + 1] != 0xF0) return false;
    pos += 2;
    f.info.assign(reinterpret_cast<const char*>(d + pos), n - pos);
    return true;
}

}  // namespace aprs
