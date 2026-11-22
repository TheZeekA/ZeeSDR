// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 4b Task 1: LRPT link layer, convolutional code. CCSDS 131.0-B: constraint length 7, rate 1/2, generators
// G1 = 171 octal and G2 = 133 octal, with the G2 output inverted. Pure code: no SDR++ or engine includes.
//
// Soft symbol convention for the whole lrpt namespace: an int8 soft value above 0 means coded bit 1, below 0 means
// coded bit 0, and the magnitude is the confidence. A QPSK symbol carries two coded bits: the first is the G1
// output (I), the second the G2 output (Q).
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace lrpt {

// Encodes `nBits` data bits (one per byte, 0 or 1). Writes 2 * nBits coded bits (one per byte) to `out`. `state` is
// the six previous input bits and is updated, so a stream can be encoded in pieces; start it at 0.
void convEncode(const uint8_t* bits, size_t nBits, uint8_t* out, uint32_t& state);

// Whole-block hard-decision-free Viterbi decoder (soft input). `soft` holds 2 * nSyms values (G1 then G2 of every
// symbol); one data bit comes out per symbol (one per byte, 0 or 1) into `bitsOut` (nSyms bytes). The starting state
// is unknown (all states equally likely), the final state is the best one, and the traceback runs the whole block, so
// callers that need the last bits reliable append a few symbols of the following data and drop them afterwards.
class Viterbi27 {
public:
    Viterbi27();
    void decode(const int8_t* soft, size_t nSyms, uint8_t* bitsOut);

private:
    std::vector<uint64_t> decisions_;  // one word per step: bit s = survivor choice for new state s
};

}  // namespace lrpt
