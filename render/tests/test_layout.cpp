// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/layout.h"

#include <gtest/gtest.h>

#include <limits>

using namespace zsr;

TEST(Layout, DefaultSplit) {
    Layout l = computeLayout(1000, 800, 1.0f, 0.3f, true);
    EXPECT_FLOAT_EQ(l.spectrum.y, 0.f);
    EXPECT_FLOAT_EQ(l.spectrum.h, 240.f);
    EXPECT_FLOAT_EQ(l.freqAxis.y, 240.f);
    EXPECT_FLOAT_EQ(l.freqAxis.h, 20.f);
    EXPECT_FLOAT_EQ(l.bandStrip.y, 260.f);
    EXPECT_FLOAT_EQ(l.bandStrip.h, 16.f);
    EXPECT_FLOAT_EQ(l.waterfall.y, 276.f);
    EXPECT_FLOAT_EQ(l.waterfall.h, 524.f);
    EXPECT_FLOAT_EQ(l.waterfall.w, 1000.f);
    EXPECT_NEAR(l.splitterHit.y, 236.f, 1e-4);
    EXPECT_NEAR(l.splitterHit.h, 8.f, 1e-4);
}

TEST(Layout, NoBandStrip) {
    Layout l = computeLayout(1000, 800, 1.0f, 0.3f, false);
    EXPECT_FLOAT_EQ(l.bandStrip.h, 0.f);
    EXPECT_FLOAT_EQ(l.waterfall.y, 260.f);
    EXPECT_FLOAT_EQ(l.waterfall.h, 540.f);
}

TEST(Layout, HiddenSpectrum) {
    Layout l = computeLayout(1000, 800, 1.0f, 0.f, true);
    EXPECT_FLOAT_EQ(l.spectrum.h, 0.f);
    EXPECT_FLOAT_EQ(l.splitterHit.w, 0.f);
    EXPECT_FLOAT_EQ(l.splitterHit.h, 0.f);
    EXPECT_FALSE(l.splitterHit.contains(10.f, 0.f));
}

TEST(Layout, TinyWindowNeverNegative) {
    Layout a = computeLayout(10, 10, 1.0f, 0.3f, true);
    EXPECT_FLOAT_EQ(a.spectrum.h, 0.f);
    EXPECT_FLOAT_EQ(a.waterfall.h, 0.f);
    EXPECT_FLOAT_EQ(a.freqAxis.h, 20.f);
    EXPECT_FLOAT_EQ(a.bandStrip.h, 16.f);
    Layout b = computeLayout(1000, 100, 1.0f, 0.3f, true);
    // Brief text says 64, but its own formula min(max(30, 48), 100 - 36) is 48.
    EXPECT_FLOAT_EQ(b.spectrum.h, 48.f);
    EXPECT_FLOAT_EQ(b.waterfall.h, 16.f);
    Layout c = computeLayout(1000, 60, 1.0f, 0.3f, true);  // room 24 < 48: the spectrum takes all of it
    EXPECT_FLOAT_EQ(c.spectrum.h, 24.f);
    EXPECT_FLOAT_EQ(c.waterfall.h, 0.f);
}

TEST(Layout, DpiScales) {
    Layout l = computeLayout(1000, 800, 1.5f, 0.3f, true);
    EXPECT_FLOAT_EQ(l.freqAxis.h, 30.f);
    EXPECT_FLOAT_EQ(l.bandStrip.h, 24.f);
}

TEST(Layout, RectHelpers) {
    Rect r{10, 20, 30, 40};
    EXPECT_FLOAT_EQ(r.right(), 40.f);
    EXPECT_FLOAT_EQ(r.bottom(), 60.f);
    EXPECT_TRUE(r.contains(10, 20));
    EXPECT_FALSE(r.contains(40, 30));
}

TEST(Layout, DpiScalesSpectrumMinimum) {
    Layout l = computeLayout(1000, 800, 1.5f, 0.01f, true);  // 1% of 800 is below the minimum
    EXPECT_FLOAT_EQ(l.spectrum.h, 72.f);                      // 48 DIP * 1.5
    Layout m = computeLayout(1000, 800, 1.0f, 0.01f, true);
    EXPECT_FLOAT_EQ(m.spectrum.h, 48.f);
}

// Renderer ABI v2: bookmark chips are placed by priority (highest first), then by x; each takes the first row where it
// overlaps no chip placed before it (with `gap` between chips); the rest hide.
TEST(Layout, HigherPriorityChipWinsOverlap) {
    // Two 40 px chips whose centres are 5 px apart, one row: only one fits, and it is the priority-9 one, whichever
    // has the lower x.
    for (bool highFirst : {true, false}) {
        std::vector<ChipBox> chips = {{100.0f, 40.0f, highFirst ? 9 : 0}, {105.0f, 40.0f, highFirst ? 0 : 9}};
        const std::vector<ChipSlot> s = placeChips(chips, 0.0f, 640.0f, 2.0f, 1);
        ASSERT_EQ(s.size(), 2u);
        const size_t hi = highFirst ? 0 : 1, lo = 1 - hi;
        EXPECT_EQ(s[hi].row, 0) << "highFirst " << highFirst;
        EXPECT_EQ(s[lo].row, -1) << "highFirst " << highFirst;
        EXPECT_FLOAT_EQ(s[hi].x, chips[hi].centerX - 20.0f);
    }
}

TEST(Layout, ChipsOfEqualPriorityPlaceByXIntoTwoRows) {
    // Three overlapping chips, equal priority: the lowest x takes row 0, the next row 1, the third hides; a chip
    // far away takes row 0 again.
    std::vector<ChipBox> chips = {{130.0f, 40.0f, 0}, {100.0f, 40.0f, 0}, {115.0f, 40.0f, 0}, {400.0f, 40.0f, 0}};
    const std::vector<ChipSlot> s = placeChips(chips, 0.0f, 640.0f, 2.0f, 2);
    EXPECT_EQ(s[1].row, 0);
    EXPECT_EQ(s[2].row, 1);
    EXPECT_EQ(s[0].row, -1);
    EXPECT_EQ(s[3].row, 0);
}

TEST(Layout, ChipPriorityTakesRowZeroAndIsClampedIntoRange) {
    // A priority-9 chip with the highest x still gets row 0; lower ones fill around it. Chips are clamped into
    // [left, right]; a chip wider than the range is hidden.
    std::vector<ChipBox> chips = {{100.0f, 40.0f, 1}, {110.0f, 40.0f, 9}, {120.0f, 40.0f, 5}, {5.0f, 30.0f, 0},
                                  {320.0f, 700.0f, 9}};
    const std::vector<ChipSlot> s = placeChips(chips, 0.0f, 640.0f, 2.0f, 2);
    EXPECT_EQ(s[1].row, 0);
    EXPECT_EQ(s[2].row, 1);
    EXPECT_EQ(s[0].row, -1);
    EXPECT_EQ(s[3].row, 0);
    EXPECT_FLOAT_EQ(s[3].x, 0.0f) << "clamped against the left edge";
    EXPECT_EQ(s[4].row, -1) << "wider than the waterfall";
}

// Review M7/M8: non-finite chips are left out (never sorted), and rows = 0 places nothing.
TEST(Layout, ChipPlacementSkipsNonFiniteAndHonoursZeroRows) {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    std::vector<ChipBox> chips = {{nan, 40.0f, 9}, {100.0f, 40.0f, 0}, {200.0f, nan, 9}, {inf, 40.0f, 5}, {300.0f, 40.0f, 9}};
    const std::vector<ChipSlot> s = placeChips(chips, 0.0f, 640.0f, 2.0f, 2);
    ASSERT_EQ(s.size(), 5u);
    EXPECT_EQ(s[0].row, -1);
    EXPECT_EQ(s[2].row, -1);
    EXPECT_EQ(s[3].row, -1);
    EXPECT_EQ(s[1].row, 0);
    EXPECT_EQ(s[4].row, 0);
    for (const ChipSlot& slot : placeChips(chips, 0.0f, 640.0f, 2.0f, 0)) EXPECT_EQ(slot.row, -1);
    EXPECT_TRUE(placeChips({}, 0.0f, 640.0f, 2.0f, 2).empty());
}

// The scratch overload (used every frame by the renderer) agrees with the plain one, also when the same scratch is
// reused for different inputs, and identical chips keep list order (the in-place sort breaks ties by index).
TEST(Layout, ChipPlacementWithReusedScratchMatchesAndKeepsIndexOrderForTies) {
    ChipPlacerScratch scratch;
    std::vector<ChipSlot> out;
    const std::vector<ChipBox> a = {{130.0f, 40.0f, 0}, {100.0f, 40.0f, 0}, {115.0f, 40.0f, 0}, {400.0f, 40.0f, 0}};
    const std::vector<ChipBox> b = {{200.0f, 40.0f, 3}, {200.0f, 40.0f, 3}, {200.0f, 40.0f, 3}, {50.0f, 30.0f, 7}};
    for (const std::vector<ChipBox>* in : {&a, &b, &a}) {
        placeChips(*in, 0.0f, 640.0f, 2.0f, 2, scratch, out);
        const std::vector<ChipSlot> ref = placeChips(*in, 0.0f, 640.0f, 2.0f, 2);
        ASSERT_EQ(out.size(), ref.size());
        for (size_t i = 0; i < ref.size(); ++i) {
            EXPECT_EQ(out[i].row, ref[i].row);
            EXPECT_FLOAT_EQ(out[i].x, ref[i].x);
        }
    }
    placeChips(b, 0.0f, 640.0f, 2.0f, 2, scratch, out);
    EXPECT_EQ(out[3].row, 0);
    EXPECT_EQ(out[0].row, 0) << "the first of three identical chips takes row 0";
    EXPECT_EQ(out[1].row, 1);
    EXPECT_EQ(out[2].row, -1);
}
