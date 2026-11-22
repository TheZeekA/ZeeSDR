// SPDX-License-Identifier: GPL-3.0-or-later
#include "viterbi.h"
#include <algorithm>
#include <array>

namespace lrpt {

namespace {

constexpr uint32_t kG1 = 0x79;  // 171 octal, 1111001: bit 6 is the newest input bit
constexpr uint32_t kG2 = 0x5B;  // 133 octal, 1011011

int parity(uint32_t x) {
    x ^= x >> 4;
    x ^= x >> 2;
    x ^= x >> 1;
    return static_cast<int>(x & 1);
}

// Expected coded bits for the 7-bit window w = (newest << 6) | previous six bits
struct Table {
    std::array<uint8_t, 128> g1{}, g2{};
    Table() {
        for (uint32_t w = 0; w < 128; w++) {
            g1[w] = static_cast<uint8_t>(parity(w & kG1));
            g2[w] = static_cast<uint8_t>(parity(w & kG2) ^ 1);  // CCSDS: the G2 branch is inverted
        }
    }
};
const Table& table() {
    static const Table t;
    return t;
}

}  // namespace

void convEncode(const uint8_t* bits, size_t nBits, uint8_t* out, uint32_t& state) {
    const Table& t = table();
    for (size_t i = 0; i < nBits; i++) {
        const uint32_t w = ((bits[i] & 1u) << 6) | (state & 0x3Fu);
        out[2 * i] = t.g1[w];
        out[2 * i + 1] = t.g2[w];
        state = w >> 1;
    }
}

Viterbi27::Viterbi27() = default;

void Viterbi27::decode(const int8_t* soft, size_t nSyms, uint8_t* bitsOut) {
    if (nSyms == 0) return;
    const Table& t = table();
    decisions_.assign(nSyms, 0);
    int32_t metric[64] = {}, next[64];
    for (size_t n = 0; n < nSyms; n++) {
        const int a = soft[2 * n], b = soft[2 * n + 1];
        uint64_t dec = 0;
        for (uint32_t ns = 0; ns < 64; ns++) {
            // new state ns = (input << 5) | (old state >> 1); the old state's oldest bit d was shifted out
            const uint32_t input = ns >> 5;
            int32_t best = INT32_MIN;
            uint32_t bestD = 0;
            for (uint32_t d = 0; d < 2; d++) {
                const uint32_t old = ((ns & 0x1Fu) << 1) | d;
                const uint32_t w = (input << 6) | old;
                const int32_t m = metric[old] + (t.g1[w] ? a : -a) + (t.g2[w] ? b : -b);
                if (m > best) {
                    best = m;
                    bestD = d;
                }
            }
            next[ns] = best;
            dec |= static_cast<uint64_t>(bestD) << ns;
        }
        decisions_[n] = dec;
        std::copy(next, next + 64, metric);
    }
    uint32_t state = 0;
    for (uint32_t s = 1; s < 64; s++)
        if (metric[s] > metric[state]) state = s;
    for (size_t n = nSyms; n-- > 0;) {
        bitsOut[n] = static_cast<uint8_t>(state >> 5);
        const uint32_t d = static_cast<uint32_t>((decisions_[n] >> state) & 1u);
        state = ((state & 0x1Fu) << 1) | d;
    }
}

}  // namespace lrpt
