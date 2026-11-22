// SPDX-License-Identifier: GPL-3.0-or-later
#include "derand.h"
#include <array>

namespace lrpt {

namespace {
struct Seq {
    std::array<uint8_t, 255> bytes{};
    Seq() {
        // s[n+8] = s[n+7] ^ s[n+5] ^ s[n+3] ^ s[n], with s[0..7] = 1 (the all-ones seed)
        std::array<uint8_t, 255 * 8> s{};
        for (int i = 0; i < 8; i++) s[i] = 1;
        for (size_t n = 0; n + 8 < s.size(); n++) s[n + 8] = s[n + 7] ^ s[n + 5] ^ s[n + 3] ^ s[n];
        for (size_t i = 0; i < 255; i++) {
            uint8_t b = 0;
            for (int k = 0; k < 8; k++) b = static_cast<uint8_t>((b << 1) | s[i * 8 + k]);
            bytes[i] = b;
        }
    }
};
const Seq& seq() {
    static const Seq s;
    return s;
}
}  // namespace

const uint8_t* derandSequence() { return seq().bytes.data(); }

void derandomise(uint8_t* data, size_t n) {
    const uint8_t* s = seq().bytes.data();
    for (size_t i = 0; i < n; i++) data[i] ^= s[i % 255];
}

}  // namespace lrpt
