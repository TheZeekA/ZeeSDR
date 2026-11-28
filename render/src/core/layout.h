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
    std::vector<Rect> vfoChips;  // ABI v3: every VFO's chip, index-aligned with the VFO list (empty rect = not drawn)
    std::vector<Rect> bookmarkChips;
};

// Top to bottom: spectrum, freqAxis (20 DIP), bandStrip (16 DIP when enabled), waterfall.
// spectrum.h = split == 0 ? 0 : min(max(split * h, 48 DIP), max(0, h - axis - strip)); waterfall takes the rest.
// In a window shorter than axis + strip the axis and strip keep their heights (and may extend past the bottom)
// and the spectrum and waterfall are 0. splitterHit is +-4 DIP around the spectrum bottom (empty when split == 0).
Layout computeLayout(int widthPx, int heightPx, float dpiScale, float split, bool bandStrip);

// Bookmark chip placement (renderer ABI v2), pure. Chips are placed by priority (highest first), then by centre x
// (then index); each is clamped into [left, right] and takes the first of `rows` rows where it is at least `gap` away
// from every chip already placed in that row; a chip that fits no row, or is wider than right - left, hides (row -1).
// Returns one slot per chip, index-aligned with `chips`; x is the chip's left edge.
struct ChipBox {
    float centerX, width;
    int priority;
};
struct ChipSlot {
    int row;  // 0 .. rows - 1, or -1 when hidden
    float x;
};
std::vector<ChipSlot> placeChips(const std::vector<ChipBox>& chips, float left, float right, float gap, int rows);

// The same placement into caller-owned storage: with `scratch` and `out` kept between calls it allocates nothing once
// their capacity has grown (the renderer places the bookmark chips every frame).
struct ChipPlacerScratch {
    struct Span {
        float x0, x1;
        int row;
    };
    std::vector<size_t> order;
    std::vector<Span> spans;
};
void placeChips(const std::vector<ChipBox>& chips, float left, float right, float gap, int rows, ChipPlacerScratch& scratch,
                std::vector<ChipSlot>& out);

}  // namespace zsr
