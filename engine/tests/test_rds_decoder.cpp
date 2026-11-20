// SPDX-License-Identifier: GPL-3.0-or-later
// The WFM RDS decoder (engine/sdrpp/decoder_modules/radio/src/rds.cpp) fed synthetic RDS groups: the reset on a retune.
#include <gtest/gtest.h>
#include <rds.h>
#include <chrono>
#include <cmath>
#include <string>
#include <thread>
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

// Waits out the decoder's settle window after a reset request
void settle() { std::this_thread::sleep_for(std::chrono::milliseconds(rds::Decoder::kResetSettleMs + 50)); }

TEST(RdsDecoder, NewNameAfterResetIsNotMixedWithTheOld) {
    rds::Decoder d;
    feed(d, psBits(0xC201, "STATIONA", 3));
    ASSERT_EQ(d.getPSName(true), "STATIONA");
    d.requestReset();
    settle();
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
    settle();
    feed(d, psBits(0xC201, "STATIONA", 2));
    EXPECT_TRUE(d.PSNameValid()) << "one process() call consumes every pending request";
    EXPECT_EQ(d.getPSName(true), "STATIONA");
}

// Review I2: the old station's samples still in the DSP chain right after the retune are discarded, not decoded
TEST(RdsDecoder, InFlightSamplesAfterResetAreDiscarded) {
    rds::Decoder d;
    feed(d, psBits(0xC201, "STATIONA", 3));
    ASSERT_TRUE(d.PSNameValid());
    d.requestReset();
    feed(d, psBits(0xC201, "STATIONA", 3));  // in flight: the old station again
    EXPECT_FALSE(d.PSNameValid()) << "the settle window must not let the old name back in";
    EXPECT_FALSE(d.piCodeValid());
    settle();
    EXPECT_FALSE(d.PSNameValid()) << "nothing was decoded during the window";
    feed(d, psBits(0xD302, "NEWSTATN", 2, {1}));
    ASSERT_TRUE(d.PSNameValid());
    EXPECT_EQ(d.getPSName(true), "  WS    ") << "only the new station's characters";
    EXPECT_EQ(d.getPICode(), 0xD302);
}

TEST(RdsDecoder, InjectForTestMakesANameValid) {
    rds::Decoder d;
    d.injectForTest(0xC201, "TESTNAME");
    ASSERT_TRUE(d.PSNameValid());
    EXPECT_EQ(d.getPSName(true), "TESTNAME");
    EXPECT_EQ(d.getPICode(), 0xC201);
}

TEST(RdsDecoder, RetuneWatchNeedsTwoAgreeingSamples) {
    rds::RetuneWatch w;
    EXPECT_FALSE(w.changed(100e6)) << "the first frequency is not a retune";
    EXPECT_FALSE(w.changed(100e6 + 0.5)) << "under 1 Hz is jitter";
    EXPECT_FALSE(w.changed(100.1e6)) << "one sample is not enough";
    EXPECT_TRUE(w.changed(100.1e6)) << "the second agreeing sample is the retune";
    EXPECT_FALSE(w.changed(100.1e6));
    EXPECT_FALSE(w.changed(NAN)) << "an unknown frequency is ignored";
    // Review M5: a centre move whose compensating offset lands one sample later keeps the frequency: no retune
    EXPECT_FALSE(w.changed(100.6e6));
    EXPECT_FALSE(w.changed(100.1e6));
    EXPECT_FALSE(w.changed(100.1e6));
    // Two different new frequencies in a row: only the one that holds counts
    EXPECT_FALSE(w.changed(99.9e6));
    EXPECT_FALSE(w.changed(99.8e6));
    EXPECT_TRUE(w.changed(99.8e6));
}

// Owner request (beta.6): the RDS region defaults from the Windows region: RBDS ("na") in the US, Canada and Mexico,
// RDS ("eu", "Most of the world") everywhere else, New Zealand included.
#include "rds_region.h"
TEST(RdsRegion, DefaultFollowsTheCountry) {
    using zeesdr::rds_region::forCountry;
    for (const char* c : {"US", "CA", "MX", "us", "Ca"}) EXPECT_EQ(forCountry(c), "na") << c;
    for (const char* c : {"NZ", "AU", "GB", "DE", "JP", "BR", "", "XX"}) EXPECT_EQ(forCountry(c), "eu") << c;
    const std::string sys = zeesdr::rds_region::windowsCountry();
    EXPECT_TRUE(sys.empty() || sys.size() == 2) << sys;
}
