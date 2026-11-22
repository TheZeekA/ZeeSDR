// SPDX-License-Identifier: GPL-3.0-or-later
// Test-side APRS encoder (Phase 4b Task 8): AX.25 UI frame -> CRC-16/X.25 -> HDLC (flags, bit stuffing) -> NRZI -> AFSK
// 1200 baud (Bell 202) audio at 24 kS/s, with a clock error, noise and an unequal tone level if asked. It writes the
// CRC and the framing itself (not by calling the decoder's code). Every callsign is a reserved test callsign.
#pragma once
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <string>
#include <vector>

namespace aprstest {

constexpr double kFs = 24000.0;
constexpr double kPi = 3.14159265358979323846;

inline uint16_t crc(const std::vector<uint8_t>& d) {  // CRC-16/X.25, bitwise, written out again here
    uint16_t c = 0xFFFF;
    for (uint8_t b : d)
        for (int i = 0; i < 8; i++) {
            const bool bit = ((c ^ (b >> i)) & 1) != 0;
            c = static_cast<uint16_t>(c >> 1);
            if (bit) c ^= 0x8408;
        }
    return static_cast<uint16_t>(~c);
}

inline std::vector<uint8_t> address(const std::string& call, int ssid, bool last, bool repeated = false) {
    std::vector<uint8_t> a(7, static_cast<uint8_t>(' ' << 1));
    for (size_t i = 0; i < call.size() && i < 6; i++) a[i] = static_cast<uint8_t>(call[i] << 1);
    a[6] = static_cast<uint8_t>(0x60 | (ssid << 1) | (last ? 1 : 0) | (repeated ? 0x80 : 0));
    return a;
}

// dst, src and digipeaters as "CALL" or "CALL-n"
inline std::vector<uint8_t> frameBytes(const std::string& dst, const std::string& src, const std::vector<std::string>& digis,
                                       const std::string& info, bool withCrc = true) {
    auto split = [](const std::string& s, std::string& call, int& ssid) {
        const size_t dash = s.find('-');
        call = s.substr(0, dash);
        ssid = dash == std::string::npos ? 0 : std::stoi(s.substr(dash + 1));
    };
    std::vector<uint8_t> f;
    std::string c;
    int ssid;
    split(dst, c, ssid);
    auto a = address(c, ssid, false);
    f.insert(f.end(), a.begin(), a.end());
    split(src, c, ssid);
    a = address(c, ssid, digis.empty());
    f.insert(f.end(), a.begin(), a.end());
    for (size_t i = 0; i < digis.size(); i++) {
        split(digis[i], c, ssid);
        a = address(c, ssid, i + 1 == digis.size());
        f.insert(f.end(), a.begin(), a.end());
    }
    f.push_back(0x03);
    f.push_back(0xF0);
    f.insert(f.end(), info.begin(), info.end());
    if (withCrc) {
        const uint16_t x = crc(f);
        f.push_back(static_cast<uint8_t>(x & 0xFF));
        f.push_back(static_cast<uint8_t>(x >> 8));
    }
    return f;
}

// Flags, the stuffed frame, flags; returns the line bits before NRZI (1 = no change of tone)
inline std::vector<uint8_t> hdlcBits(const std::vector<uint8_t>& frame, int preambleFlags = 30, int tailFlags = 4) {
    std::vector<uint8_t> bits;
    auto flag = [&] {
        for (int i = 0; i < 8; i++) bits.push_back(static_cast<uint8_t>((0x7E >> i) & 1));
    };
    for (int i = 0; i < preambleFlags; i++) flag();
    int ones = 0;
    for (uint8_t b : frame)
        for (int i = 0; i < 8; i++) {
            const uint8_t bit = static_cast<uint8_t>((b >> i) & 1);
            bits.push_back(bit);
            if (bit) {
                if (++ones == 5) {
                    bits.push_back(0);
                    ones = 0;
                }
            }
            else ones = 0;
        }
    for (int i = 0; i < tailFlags; i++) flag();
    return bits;
}

// `ppm`: the transmitter's clock error. `spaceGain`: the 2200 Hz tone's level relative to the 1200 Hz tone (a
// pre-emphasised transmitter). Silence of `leadMs` before and after.
inline std::vector<float> afsk(const std::vector<uint8_t>& lineBits, double ppm = 0, double amp = 0.5, double spaceGain = 1.0,
                               double leadMs = 100, double noiseSigma = 0, unsigned seed = 1) {
    const double spb = kFs / 1200.0 / (1.0 + ppm * 1e-6);
    const size_t lead = static_cast<size_t>(leadMs * kFs / 1000.0);
    const size_t body = static_cast<size_t>(std::ceil(static_cast<double>(lineBits.size()) * spb));
    std::vector<float> out(lead + body + lead, 0.0f);
    uint32_t s = seed ? seed : 1;
    auto rnd = [&] {
        double a = 0;
        for (int k = 0; k < 4; k++) {
            s = s * 1664525u + 1013904223u;
            a += static_cast<double>(s >> 8) / 16777216.0 - 0.5;
        }
        return a * 1.7320508;
    };
    // NRZI: a 0 changes the tone, a 1 keeps it
    std::vector<uint8_t> tone(lineBits.size());
    uint8_t cur = 1;
    for (size_t i = 0; i < lineBits.size(); i++) {
        if (!lineBits[i]) cur ^= 1;
        tone[i] = cur;
    }
    double ph = 0;
    for (size_t n = 0; n < out.size(); n++) {
        double v = 0;
        if (n >= lead && n < lead + body) {
            const size_t bi = std::min(static_cast<size_t>(static_cast<double>(n - lead) / spb), tone.size() - 1);
            const bool mark = tone[bi] != 0;
            ph += 2 * kPi * (mark ? 1200.0 : 2200.0) / kFs;
            if (ph > 2 * kPi) ph -= 2 * kPi;
            v = amp * (mark ? 1.0 : spaceGain) * std::sin(ph);
        }
        if (noiseSigma > 0) v += noiseSigma * rnd();
        out[n] = static_cast<float>(v);
    }
    return out;
}

inline std::vector<float> packet(const std::string& dst, const std::string& src, const std::vector<std::string>& digis,
                                 const std::string& info, double ppm = 0, double noiseSigma = 0, unsigned seed = 1) {
    return afsk(hdlcBits(frameBytes(dst, src, digis, info)), ppm, 0.5, 1.0, 100, noiseSigma, seed);
}

// baseband IQ of an FM carrier at `offsetHz` modulated by `audio` (24 kS/s) with `devHz` peak deviation, at `fs` (a
// multiple of 24 000), plus optional complex noise
inline std::vector<std::complex<float>> fmModulate(const std::vector<float>& audio, double fs, double offsetHz, double devHz,
                                                   double noiseSigma = 0, unsigned seed = 1) {
    const int up = static_cast<int>(fs / kFs);
    std::vector<std::complex<float>> out;
    out.reserve(audio.size() * static_cast<size_t>(up));
    double ph = 0;
    uint32_t s = seed;
    auto rnd = [&] {
        double a = 0;
        for (int k = 0; k < 4; k++) {
            s = s * 1664525u + 1013904223u;
            a += static_cast<double>(s >> 8) / 16777216.0 - 0.5;
        }
        return a * 1.7320508;
    };
    for (float a : audio)
        for (int k = 0; k < up; k++) {
            ph += 2 * kPi * (offsetHz + devHz * a) / fs;
            if (ph > 2 * kPi) ph -= 2 * kPi;
            if (ph < -2 * kPi) ph += 2 * kPi;
            std::complex<float> z(static_cast<float>(0.5 * std::cos(ph)), static_cast<float>(0.5 * std::sin(ph)));
            if (noiseSigma > 0) z += std::complex<float>(static_cast<float>(rnd() * noiseSigma), static_cast<float>(rnd() * noiseSigma));
            out.push_back(z);
        }
    return out;
}

}  // namespace aprstest
