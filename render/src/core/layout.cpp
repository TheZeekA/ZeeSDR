// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/layout.h"

#include <algorithm>

namespace zsr {

Layout computeLayout(int widthPx, int heightPx, float dpiScale, float split, bool bandStrip) {
    const float s = dpiScale > 0.f ? dpiScale : 1.f;
    const float w = static_cast<float>(std::max(widthPx, 0));
    const float h = static_cast<float>(std::max(heightPx, 0));
    const float axis = 20.f * s;
    const float strip = bandStrip ? 16.f * s : 0.f;
    const float room = std::max(0.f, h - axis - strip);

    float spectrumH = 0.f;
    if (split > 0.f) spectrumH = std::min(std::max(split * h, 48.f * s), room);

    Layout l{};
    l.spectrum = {0.f, 0.f, w, spectrumH};
    l.freqAxis = {0.f, spectrumH, w, axis};
    l.bandStrip = {0.f, spectrumH + axis, w, strip};
    const float wfY = spectrumH + axis + strip;
    l.waterfall = {0.f, wfY, w, std::max(0.f, h - wfY)};
    if (split > 0.f) l.splitterHit = {0.f, spectrumH - 4.f * s, w, 8.f * s};
    return l;
}

}  // namespace zsr
