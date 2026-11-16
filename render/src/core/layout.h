// SPDX-License-Identifier: GPL-3.0-or-later
// Window layout: spectrum on top, then the frequency axis, the optional band strip and the waterfall. Pure C++.
#pragma once
#include <vector>

namespace zsr {

struct Rect {
    float x, y, w, h;
    bool contains(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
    float right() const { return x + w; }
    float bottom() const { return y + h; }
};

struct Layout {
    Rect spectrum, freqAxis, bandStrip, waterfall, splitterHit;
};

// Rectangles the text layer places each frame; read by Interaction for hit testing.
struct PlacedRects {
    Rect vfoChip{}, hoverCard{}, tuneButton{};
    std::vector<Rect> bookmarkChips;
};

// Top to bottom: spectrum, freqAxis (20 DIP), bandStrip (16 DIP when enabled), waterfall.
// spectrum.h = split == 0 ? 0 : min(max(split * h, 48 DIP), max(0, h - axis - strip)); waterfall takes the rest.
// In a window shorter than axis + strip the axis and strip keep their heights (and may extend past the bottom)
// and the spectrum and waterfall are 0. splitterHit is +-4 DIP around the spectrum bottom (empty when split == 0).
Layout computeLayout(int widthPx, int heightPx, float dpiScale, float split, bool bandStrip);

}  // namespace zsr
