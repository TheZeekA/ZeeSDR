// SPDX-License-Identifier: GPL-3.0-or-later
// The palette-inverse level metric used by the waterfall level assertions (never luma): the dB whose LUT entry (CPU
// buildLut of a built-in palette) is nearest to the pixel in RGB, as lo + (hi - lo) * t over the display range.
#pragma once
#include <array>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/palette.h"
#include "gpu/constants.h"
#include "support/golden.h"

namespace zsr_test {

inline double levelAt(const Image& img, int x, int y, size_t paletteIndex = 0, double lo = zsr::gpu::kDefaultMinDb,
                      double hi = zsr::gpu::kDefaultMaxDb) {
    static const std::vector<std::array<uint32_t, 256>> luts = [] {
        std::vector<std::array<uint32_t, 256>> v;
        for (const zsr::Palette& p : zsr::builtinPalettes()) v.push_back(zsr::buildLut(p));
        return v;
    }();
    const std::array<uint32_t, 256>& lut = luts[paletteIndex];
    if (x < 0 || y < 0 || x >= img.w || y >= img.h) return lo;
    const uint8_t* p = &img.bgra[(static_cast<size_t>(y) * img.w + x) * 4];
    int best = 0;
    long bestD = LONG_MAX;
    for (int i = 0; i < 256; ++i) {
        const long dr = long(p[2]) - long(lut[i] & 0xFFu), dg = long(p[1]) - long((lut[i] >> 8) & 0xFFu),
                   db = long(p[0]) - long((lut[i] >> 16) & 0xFFu);
        const long d = dr * dr + dg * dg + db * db;
        if (d < bestD) {
            bestD = d;
            best = i;
        }
    }
    return lo + (hi - lo) * best / 255.0;
}

}  // namespace zsr_test
