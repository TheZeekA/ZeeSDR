// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/format.h"

#include <gtest/gtest.h>

using namespace zsr;

TEST(Format, FrequencyTicksNice) {
    auto t = frequencyTicks(99e6, 101e6, 1000, 90);
    ASSERT_GE(t.size(), 2u);
    EXPECT_DOUBLE_EQ(t[0].value, 99.0e6);
    EXPECT_EQ(t[0].label, "99.0");
    EXPECT_DOUBLE_EQ(t[1].value - t[0].value, 200e3);
    EXPECT_EQ(t[1].label, "99.2");
    EXPECT_EQ(t.back().label, "101.0");
}

TEST(Format, FrequencyTicksDegenerate) {
    EXPECT_TRUE(frequencyTicks(10e6, 10e6, 1000, 90).empty());
    EXPECT_TRUE(frequencyTicks(10e6, 11e6, 0, 90).empty());
}

TEST(Format, DbTicks) {
    auto t = dbTicks(-120, -20, 200, 30);
    ASSERT_GE(t.size(), 2u);
    EXPECT_DOUBLE_EQ(t[1].value - t[0].value, 20.0);
    EXPECT_DOUBLE_EQ(t[0].value, -120.0);
}

TEST(Format, TimeTick) {
    EXPECT_DOUBLE_EQ(timeTickIntervalSec(0.05, 80), 5.0);
    EXPECT_DOUBLE_EQ(timeTickIntervalSec(1000.0, 80), 600.0);
}

TEST(Format, Chip) {
    EXPECT_EQ(formatChipFrequency(100300000), "100.300 MHz");
    EXPECT_EQ(formatChipFrequency(145012500), "145.012 500 MHz");
    EXPECT_EQ(formatBandwidth(12500), "12.5 kHz");
    EXPECT_EQ(formatBandwidth(2400000), "2.4 MHz");
    EXPECT_EQ(formatBandwidth(500), "500 Hz");
    EXPECT_EQ(formatBandwidth(200000), "200 kHz");
    EXPECT_EQ(formatChip("WFM", 100300000, 200000), "WFM \xC2\xB7 100.300 MHz \xC2\xB7 200 kHz");
    EXPECT_EQ(formatChip("", 100300000, 200000), "100.300 MHz \xC2\xB7 200 kHz");
}

TEST(Format, ReadoutFrequency) {
    EXPECT_EQ(formatReadoutFrequency(100300000, 1000), "100.300 MHz");
    EXPECT_EQ(formatReadoutFrequency(100312500, 1), "100.312 500 MHz");
    EXPECT_EQ(formatReadoutFrequency(100312500, 100), "100.312 5 MHz");
    EXPECT_EQ(formatReadoutFrequency(100300000, 10000), "100.30 MHz");
}

TEST(Format, SecondsAgo) {
    EXPECT_EQ(formatSecondsAgo(0.42), "0.4 s ago");
    EXPECT_EQ(formatSecondsAgo(12.3), "12 s ago");
    EXPECT_EQ(formatSecondsAgo(125), "2 min 05 s ago");
}

TEST(Format, DbTicksSmallSteps) {
    auto a = dbTicks(-30, -10, 200, 30);  // 5 dB is the smallest step >= 30 px
    ASSERT_GE(a.size(), 2u);
    EXPECT_DOUBLE_EQ(a[1].value - a[0].value, 5.0);
    EXPECT_DOUBLE_EQ(a[0].value, -30.0);
    auto b = dbTicks(-30, -10, 200, 15);  // 2 dB
    ASSERT_GE(b.size(), 2u);
    EXPECT_DOUBLE_EQ(b[1].value - b[0].value, 2.0);
}

TEST(Format, RoundingBoundaries) {
    EXPECT_EQ(formatBandwidth(999.6), "1 kHz");
    EXPECT_EQ(formatBandwidth(999.4), "999 Hz");
    EXPECT_EQ(formatBandwidth(999960), "1 MHz");
    EXPECT_EQ(formatSecondsAgo(9.96), "10 s ago");
    EXPECT_EQ(formatSecondsAgo(10), "10 s ago");
    EXPECT_EQ(formatSecondsAgo(59.6), "1 min 00 s ago");
    EXPECT_EQ(formatSecondsAgo(60), "1 min 00 s ago");
}

TEST(Format, AbsurdValuesDoNotOverflow) {
    EXPECT_FALSE(formatChipFrequency(1e300).empty());
    EXPECT_FALSE(formatChipFrequency(-1e300).empty());
    EXPECT_FALSE(formatReadoutFrequency(1e300, 1).empty());
    EXPECT_FALSE(formatSecondsAgo(1e300).empty());
    EXPECT_FALSE(formatBandwidth(1e300).empty());
}
