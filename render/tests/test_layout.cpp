// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/layout.h"

#include <gtest/gtest.h>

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
