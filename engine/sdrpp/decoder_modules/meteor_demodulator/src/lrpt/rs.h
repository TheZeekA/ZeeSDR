// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 4b Task 1: Reed-Solomon (255,223) as in CCSDS 131.0-B section 4: GF(256) with field polynomial
// x^8 + x^7 + x^2 + x + 1 (0x187), generator roots (alpha^11)^j for j = 112..143, so 32 parity symbols and up to 16
// symbol errors per codeword. Meteor-M LRPT interleaves four codewords (depth 4) over the 1 020 bytes after the
// frame marker and sends them in the conventional representation (SatDump decodes Meteor with its dual-basis
// conversion switched off). The dual-basis conversion tables are provided for completeness and for the CCSDS
// reference check in the tests; the Meteor path does not use them.
#pragma once
#include <cstddef>
#include <cstdint>

namespace lrpt {

constexpr int kRsN = 255;
constexpr int kRsK = 223;
constexpr int kRsParity = 32;
constexpr int kRsMaxErrors = 16;
constexpr int kRsInterleave = 4;
constexpr size_t kVcduBytes = 1020;  // 4 codewords of 255 bytes

// Systematic encoder: `cw` holds 223 data bytes followed by room for 32 parity bytes.
void rsEncode(uint8_t* cw);

// Decodes one codeword of 255 bytes in place. Returns the number of corrected symbols (0-16), or -1 when the
// codeword has more errors than it can correct (the bytes are then left unchanged).
int rsDecode(uint8_t* cw);

// Interleaved: codeword b is the bytes b, b + 4, b + 8, ... of `vcdu` (1 020 bytes). Returns the total number of
// corrected symbols, or -1 if any codeword is uncorrectable (the caller drops the frame).
int rsDecodeInterleaved(uint8_t* vcdu);
void rsEncodeInterleaved(uint8_t* vcdu);  // data in the first 892 bytes; fills the last 128 with parity

// CCSDS dual basis (Berlekamp) conversion tables, 256 entries each. toDual maps the conventional representation to
// the dual basis.
const uint8_t* rsToDualBasis();
const uint8_t* rsFromDualBasis();
// GF helpers for tests
uint8_t gfExp(int i);  // alpha^i
int gfLog(uint8_t x);  // x != 0
// The 33 coefficients of the generator polynomial, highest degree first (it is palindromic).
const uint8_t* rsGenerator();

}  // namespace lrpt
