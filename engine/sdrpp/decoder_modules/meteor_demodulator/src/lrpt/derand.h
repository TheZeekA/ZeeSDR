// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 4b Task 1: the CCSDS pseudo-randomiser (CCSDS 131.0-B section 5), h(x) = x^8 + x^7 + x^5 + x^3 + 1, seed all
// ones, period 255 bits (the byte pattern repeats every 255 bytes). The first bytes are FF 48 0E C0 9A 0D 70 BC.
#pragma once
#include <cstddef>
#include <cstdint>

namespace lrpt {

// The 255-byte period of the sequence.
const uint8_t* derandSequence();

// XORs `data` with the sequence starting at its first byte. Applying it twice gives the original data back.
void derandomise(uint8_t* data, size_t n);

}  // namespace lrpt
