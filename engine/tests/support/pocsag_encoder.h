// SPDX-License-Identifier: GPL-3.0-or-later
// A synthetic POCSAG transmitter for tests (Phase 4a Task 2): codewords for one page, and FSK baseband for them.
// Everything it makes is synthetic; no real traffic is ever used in tests or fixtures.
//
// Pins (ruling I6): sync codeword 0x7CD215D8, idle codeword 0x7A89C197, BCH(31,21) with generator 0x769 plus even
// parity (pocsag::encodeCodeword; one hand-computed codeword literal pins it in PocsagLogic.*), and FSK as ITU-R
// M.584: binary 1 = the lower frequency (centre - deviation), binary 0 = the upper one.
#pragma once
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include "pocsag/pocsag.h"

namespace zeesdr::test {

constexpr uint32_t kPocsagPreambleWord = 0xAAAAAAAAu;  // 576 bits of 1010... = 18 words

inline std::vector<uint32_t> pocsagPayloadsAlpha(std::string_view text) {
    std::vector<uint8_t> bits;
    for (unsigned char c : text)
        for (int i = 0; i < 7; i++) bits.push_back((c >> i) & 1);  // LSB first
    std::vector<uint32_t> words;
    for (size_t i = 0; i < bits.size(); i += 20) {
        uint32_t w = 0;
        for (int k = 0; k < 20; k++) w = (w << 1) | (i + k < bits.size() ? bits[i + k] : 0u);  // zero padding = NUL
        words.push_back(w);
    }
    return words;
}

inline std::vector<uint32_t> pocsagPayloadsNumeric(std::string_view digits) {
    auto nibble = [](char c) -> uint32_t {
        if (c >= '0' && c <= '9') return static_cast<uint32_t>(c - '0');
        switch (c) {
            case '*': return 0xA;
            case 'U': return 0xB;
            case '-': return 0xD;
            case ']': return 0xE;
            case '[': return 0xF;
            default: return 0xC;  // space
        }
    };
    auto rev4 = [](uint32_t v) { return ((v & 1) << 3) | ((v & 2) << 1) | ((v & 4) >> 1) | ((v & 8) >> 3); };
    std::vector<uint32_t> words;
    for (size_t i = 0; i < digits.size(); i += 5) {
        uint32_t w = 0;
        for (size_t k = 0; k < 5; k++) w = (w << 4) | rev4(i + k < digits.size() ? nibble(digits[i + k]) : 0xC);
        words.push_back(w);
    }
    return words;
}

// The codewords of one page: the preamble, then batches (sync + 16 codewords) with the address in its frame, the
// message codewords after it and at least one idle codeword after the message. An empty text is a tone-only page.
inline std::vector<uint32_t> pocsagCodewords(uint32_t address, int function, std::string_view text, bool numeric) {
    std::vector<uint32_t> out(18, kPocsagPreambleWord);
    std::vector<uint32_t> page;
    const int frame = static_cast<int>(address & 7);
    for (int i = 0; i < frame * 2; i++) page.push_back(pocsag::kIdleCodeword);
    page.push_back(pocsag::encodeCodeword((((address >> 3) & 0x3FFFF) << 2) | static_cast<uint32_t>(function & 3)));
    if (!text.empty())
        for (uint32_t p : numeric ? pocsagPayloadsNumeric(text) : pocsagPayloadsAlpha(text))
            page.push_back(pocsag::encodeCodeword((1u << 20) | (p & 0xFFFFF)));
    page.push_back(pocsag::kIdleCodeword);
    while (page.size() % pocsag::kBatchCodewords) page.push_back(pocsag::kIdleCodeword);
    for (size_t i = 0; i < page.size(); i++) {
        if (i % pocsag::kBatchCodewords == 0) out.push_back(pocsag::kSyncCodeword);
        out.push_back(page[i]);
    }
    return out;
}

// A burst of `count` short text pages in one transmission (one preamble): page k goes to address base + k, placed in
// its own frame (8 pages per batch: an address codeword and one message codeword per frame), text "Pk" cut to 2
// characters. Addresses must stay unique, so base is a multiple of 8.
inline std::vector<uint32_t> pocsagBurst(int count, uint32_t base = 800000) {
    std::vector<uint32_t> out(18, kPocsagPreambleWord);
    for (int k = 0; k < count; k += 8) {
        out.push_back(pocsag::kSyncCodeword);
        for (int f = 0; f < 8; f++) {
            if (k + f >= count) {
                out.push_back(pocsag::kIdleCodeword);
                out.push_back(pocsag::kIdleCodeword);
                continue;
            }
            const uint32_t address = base + static_cast<uint32_t>(k + f);  // address & 7 == f
            out.push_back(pocsag::encodeCodeword((((address >> 3) & 0x3FFFF) << 2) | 3u));
            const std::string text = std::string("P") + static_cast<char>('A' + (k + f) % 26);
            out.push_back(pocsag::encodeCodeword((1u << 20) | (pocsagPayloadsAlpha(text)[0] & 0xFFFFF)));
        }
    }
    out.push_back(pocsag::kSyncCodeword);
    for (int i = 0; i < pocsag::kBatchCodewords; i++) out.push_back(pocsag::kIdleCodeword);
    return out;
}

// The bits of codewords, most significant first.
inline std::vector<uint8_t> pocsagBits(const std::vector<uint32_t>& codewords) {
    std::vector<uint8_t> bits;
    for (uint32_t cw : codewords)
        for (int i = 31; i >= 0; i--) bits.push_back((cw >> i) & 1u);
    return bits;
}

// Phase-continuous 2-FSK baseband (amplitude 0.5) of the codewords' bits at `offsetHz` from the centre, with
// `leadSeconds` of noise before and after, a clock error in ppm and white noise for snrDb (signal power over the noise
// power in the whole sample-rate bandwidth). invert swaps the tones.
inline std::vector<std::complex<float>> fskModulate(const std::vector<uint32_t>& codewords, double baud, double sampleRate,
                                                    double deviationHz, double clockPpm, double snrDb, uint32_t seed,
                                                    double offsetHz = 0, double leadSeconds = 0.25, bool invert = false) {
    const std::vector<uint8_t> bits = pocsagBits(codewords);
    const double samplesPerBit = sampleRate / (baud * (1.0 + clockPpm * 1e-6));
    const size_t lead = static_cast<size_t>(leadSeconds * sampleRate);
    const size_t body = static_cast<size_t>(std::ceil(bits.size() * samplesPerBit));
    std::vector<std::complex<float>> out(lead + body + lead);
    uint32_t state = seed ? seed : 1u;
    auto uniform = [&] {
        state = state * 1664525u + 1013904223u;
        return (static_cast<double>(state >> 8) + 0.5) / 16777216.0;
    };
    const double noisePower = 0.25 / std::pow(10.0, snrDb / 10.0);
    const double sigma = std::sqrt(noisePower / 2.0);
    auto gauss = [&] { return std::sqrt(-2.0 * std::log(uniform())) * std::cos(6.283185307179586 * uniform()); };
    double phase = 0;
    for (size_t n = 0; n < out.size(); n++) {
        std::complex<double> s(0, 0);
        if (n >= lead && n < lead + body) {
            const size_t bit = std::min(static_cast<size_t>((n - lead) / samplesPerBit), bits.size() - 1);
            const bool one = (bits[bit] != 0) != invert;
            const double f = offsetHz + (one ? -deviationHz : deviationHz);  // ITU-R M.584: binary 1 = lower frequency
            phase += 6.283185307179586 * f / sampleRate;
            if (phase > 6.283185307179586) phase -= 6.283185307179586;
            if (phase < -6.283185307179586) phase += 6.283185307179586;
            s = std::polar(0.5, phase);
        }
        s += std::complex<double>(sigma * gauss(), sigma * gauss());
        out[n] = std::complex<float>(static_cast<float>(s.real()), static_cast<float>(s.imag()));
    }
    return out;
}

}  // namespace zeesdr::test
