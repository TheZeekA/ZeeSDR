// SPDX-License-Identifier: GPL-3.0-or-later
// Golden-image support (P18): BGRA images, tolerant comparison and reference PNGs under ZSR_GOLDEN_DIR.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core/layout.h"

namespace zsr_test {

struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> bgra;  // top-down, rows of w*4 bytes
};

struct CompareResult {
    double fractionOver;  // fraction of pixels with any channel differing by more than the tolerance
    int maxDelta;         // largest channel difference
};

// Images of different sizes compare as {1.0, 255}.
CompareResult compareImages(const Image& actual, const Image& expected, int channelTolerance);

// P18: matches when at most 0.5 % of pixels differ by more than 6 in any channel and no channel differs by more
// than 48. ZSR_UPDATE_GOLDENS=1 writes <ZSR_GOLDEN_DIR>/<name>.png and passes. A missing reference fails. On a
// mismatch <ZSR_GOLDEN_OUT_DIR>/<name>.actual.png and <name>.diff.png are written.
void expectMatchesGolden(const Image& actual, const std::string& name);

// The pixels of r (rounded to whole pixels, clipped to the image).
Image crop(const Image& img, const zsr::Rect& r);

}  // namespace zsr_test
