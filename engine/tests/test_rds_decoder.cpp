// SPDX-License-Identifier: GPL-3.0-or-later
// The WFM RDS decoder (engine/sdrpp/decoder_modules/radio/src/rds.cpp) fed synthetic RDS groups: the reset on a retune.
#include <gtest/gtest.h>
#include <rds.h>
#include <cmath>
#include <string>
#include <vector>

namespace {

// RDS offset words (IEC 62106) for blocks A, B, C, D
constexpr uint16_t kOffA = 0x0FC, kOffB = 0x198, kOffC = 0x168, kOffD = 0x1B4;

// The 10-bit checkword of a 16-bit word: remainder of data * x^10 modulo g(x) = x^10+x^8+x^7+x^5+x^4+x^3+1
uint16_t checkword(uint16_t data) {
    uint32_t reg = static_cast<uint32_t>(data) << 10;
    for (int bit = 25; bit >= 10; bit--)
        if (reg & (1u << bit)) reg ^= 0x5B9u << (bit - 10);
    return static_cast<uint16_t>(reg & 0x3FF);
}

void pushBlock(std::vector<uint8_t>& bits, uint16_t data, uint16_t offset) {
    const uint32_t block = (static_cast<uint32_t>(data) << 10) | (checkword(data) ^ offset);
    for (int i = 25; i >= 0; i--) bits.push_back(static_cast<uint8_t>((block >> i) & 1));
}

// One group 0A carrying PS segment `seg` (two characters) of `ps` for programme `pi`
void pushPsGroup(std::vector<uint8_t>& bits, uint16_t pi, const std::string& ps, int seg) {
    pushBlock(bits, pi, kOffA);
    pushBlock(bits, static_cast<uint16_t>(seg & 3), kOffB);  // group type 0, version A, segment address
    pushBlock(bits, 0xE0CD, kOffC);                          // alternative frequencies (unused)
    pushBlock(bits, static_cast<uint16_t>((static_cast<uint8_t>(ps[seg * 2]) << 8) | static_cast<uint8_t>(ps[seg * 2 + 1])), kOffD);
}

std::vector<uint8_t> psBits(uint16_t pi, const std::string& ps, int repeats, std::vector<int> segments = {0, 1, 2, 3}) {
    std::vector<uint8_t> bits;
    for (int r = 0; r < repeats; r++)
        for (int s : segments) pushPsGroup(bits, pi, ps, s);
    return bits;
}

void feed(rds::Decoder& d, std::vector<uint8_t> bits) { d.process(bits.data(), static_cast<int>(bits.size())); }

}  // namespace

TEST(RdsDecoder, DecodesSyntheticStationName) {
    rds::Decoder d;
    feed(d, psBits(0xC201, "STATIONA", 3));
    ASSERT_TRUE(d.PSNameValid()) << "the synthetic groups are not decoded";
    EXPECT_EQ(d.getPSName(true), "STATIONA");
    EXPECT_EQ(d.getPSName(false), "STATIONA");
    ASSERT_TRUE(d.piCodeValid());
    EXPECT_EQ(d.getPICode(), 0xC201);
}

TEST(RdsDecoder, ResetClearsReadoutsAtOnce) {
    rds::Decoder d;
    feed(d, psBits(0xC201, "STATIONA", 3));
    ASSERT_TRUE(d.PSNameValid());
    d.requestReset();  // a retune: nothing decoded yet from the new station
    EXPECT_FALSE(d.PSNameValid()) << "the old name must not outlive the retune";
    EXPECT_FALSE(d.piCodeValid());
    EXPECT_FALSE(d.programTypeValid());
    EXPECT_FALSE(d.radioTextValid());
}

TEST(RdsDecoder, NewNameAfterResetIsNotMixedWithTheOld) {
    rds::Decoder d;
    feed(d, psBits(0xC201, "STATIONA", 3));
    ASSERT_EQ(d.getPSName(true), "STATIONA");
    d.requestReset();
    // The new station's first segment only: the rest of the name is blank, not the old station's characters
    feed(d, psBits(0xD302, "NEWSTATN", 2, {0}));
    ASSERT_TRUE(d.PSNameValid());
    EXPECT_EQ(d.getPSName(true), "NE      ");
    EXPECT_EQ(d.getPSName(false), "        ") << "the complete name waits for the last segment";
    EXPECT_EQ(d.getPICode(), 0xD302);
    feed(d, psBits(0xD302, "NEWSTATN", 2));
    EXPECT_EQ(d.getPSName(true), "NEWSTATN");
    EXPECT_EQ(d.getPSName(false), "NEWSTATN");
}

TEST(RdsDecoder, ResetsRequestedTogetherAreAllConsumed) {
    rds::Decoder d;
    d.requestReset();
    d.requestReset();
    feed(d, psBits(0xC201, "STATIONA", 2));
    EXPECT_TRUE(d.PSNameValid()) << "one process() call consumes every pending request";
    EXPECT_EQ(d.getPSName(true), "STATIONA");
}

TEST(RdsDecoder, RetuneWatchSeesFrequencyChanges) {
    rds::RetuneWatch w;
    EXPECT_FALSE(w.changed(100e6)) << "the first frequency is not a retune";
    EXPECT_FALSE(w.changed(100e6 + 0.5)) << "under 1 Hz is jitter";
    EXPECT_TRUE(w.changed(100.1e6));
    EXPECT_FALSE(w.changed(100.1e6));
    EXPECT_FALSE(w.changed(NAN)) << "an unknown frequency is ignored";
    EXPECT_TRUE(w.changed(99.9e6));
}
