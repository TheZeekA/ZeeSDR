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
    // The new station's first segment only: no name at all (never partial, never the old station's characters)
    feed(d, psBits(0xD302, "NEWSTATN", 2, {0}));
    EXPECT_FALSE(d.PSNameValid());
    EXPECT_EQ(d.getPSName(true), "        ");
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
    EXPECT_FALSE(d.PSNameValid()) << "one segment is not a name";
    EXPECT_EQ(d.getPSName(true), "        ");
    EXPECT_EQ(d.getPICode(), 0xD302);
    feed(d, psBits(0xD302, "NEWSTATN", 2));
    EXPECT_EQ(d.getPSName(true), "NEWSTATN");
}

TEST(RdsDecoder, InjectForTestMakesANameValid) {
    rds::Decoder d;
    d.injectForTest(0xC201, "TESTNAME");
    ASSERT_TRUE(d.PSNameValid());
    EXPECT_EQ(d.getPSName(true), "TESTNAME");
    EXPECT_EQ(d.getPICode(), 0xC201);
}

// ---- garbage names (one-letter "RDS names" on stations that send no RDS) ----
namespace {
uint32_t rng = 12345;
uint32_t nextRand() { rng = rng * 1664525u + 1013904223u; return rng >> 8; }

// A group whose blocks carry valid checkwords but random data (the checkword makes them "clean")
void pushRandomGroup(std::vector<uint8_t>& bits) {
    pushBlock(bits, static_cast<uint16_t>(nextRand()), kOffA);
    pushBlock(bits, static_cast<uint16_t>(nextRand() & 0xFFE3), kOffB);  // group type 0
    pushBlock(bits, static_cast<uint16_t>(nextRand()), kOffC);
    pushBlock(bits, static_cast<uint16_t>(nextRand()), kOffD);
}

// Smash the last block pushed: nine spread bit flips, beyond any burst correction
void smashLastBlock(std::vector<uint8_t>& bits) {
    for (int k = 0; k < 26; k += 3) bits[bits.size() - 26 + k] ^= 1;
}
}  // namespace

TEST(RdsGarbage, NoiseBitsNeverPublishAName) {
    for (int trial = 0; trial < 20; trial++) {
        rds::Decoder d;
        std::vector<uint8_t> bits(200000);
        for (auto& b : bits) b = nextRand() & 1;
        feed(d, bits);
        EXPECT_FALSE(d.PSNameValid()) << "trial " << trial << " name=[" << d.getPSName(true) << "]";
        EXPECT_EQ(d.getPSName(true).find_first_not_of(' '), std::string::npos);
    }
}

TEST(RdsGarbage, RandomButWellFormedGroupsNeverPublishAName) {
    rds::Decoder d;
    std::vector<uint8_t> bits;
    for (int i = 0; i < 4000; i++) pushRandomGroup(bits);
    feed(d, bits);
    EXPECT_FALSE(d.PSNameValid()) << "name=[" << d.getPSName(true) << "]";
}

TEST(RdsGarbage, SingleSegmentIsNotAName) {
    rds::Decoder d;
    feed(d, psBits(0xC201, "bN      ", 6, {0}));
    EXPECT_FALSE(d.PSNameValid());
    EXPECT_EQ(d.getPSName(true), "        ");
}

TEST(RdsGarbage, MissingSegmentIsNotAName) {
    rds::Decoder d;
    feed(d, psBits(0xC201, "STATIONA", 6, {0, 1, 3}));
    EXPECT_FALSE(d.PSNameValid());
}

TEST(RdsGarbage, OneCompleteCycleIsNotEnoughButTwoAre) {
    rds::Decoder d;
    feed(d, psBits(0xC201, "STATIONA", 1));
    EXPECT_FALSE(d.PSNameValid()) << "a name must be seen twice";
    feed(d, psBits(0xC201, "STATIONA", 1));
    ASSERT_TRUE(d.PSNameValid());
    EXPECT_EQ(d.getPSName(true), "STATIONA");
}

TEST(RdsGarbage, InconsistentRepeatsAreNotPublished) {
    rds::Decoder d;
    for (const char* n : {"ALPHA   ", "BRAVO   ", "CHARLIE ", "DELTA   ", "ECHO    "}) feed(d, psBits(0xC201, n, 1));
    EXPECT_FALSE(d.PSNameValid()) << d.getPSName(true);
}

TEST(RdsGarbage, NonPrintableCharactersAreRefused) {
    rds::Decoder d;
    feed(d, psBits(0xC201, std::string("AB\x01\x02" "CDEF"), 4));
    EXPECT_FALSE(d.PSNameValid());
    rds::Decoder d2;
    feed(d2, psBits(0xC201, std::string("AB\xE9\xFF" "CDEF"), 4));
    EXPECT_FALSE(d2.PSNameValid());
}

TEST(RdsGarbage, BlankOneLetterAndLowEntropyNamesAreRefused) {
    for (const char* n : {"        ", "b       ", "N       ", " M      ", "aaaaaaaa", "ZZ      "}) {
        rds::Decoder d;
        feed(d, psBits(0xC201, n, 4));
        EXPECT_FALSE(d.PSNameValid()) << "[" << n << "] was published";
    }
    for (const char* n : {"ZM      ", "BBC R1  ", "2DAY FM ", "KISS 100"}) {
        rds::Decoder d;
        feed(d, psBits(0xC201, n, 3));
        EXPECT_TRUE(d.PSNameValid()) << "[" << n << "] was refused";
        EXPECT_EQ(d.getPSName(true), n);
    }
}

TEST(RdsGarbage, TwoStationsBackToBackNeverMix) {
    rds::Decoder d;
    feed(d, psBits(0xC201, "STATIONA", 3));
    ASSERT_EQ(d.getPSName(true), "STATIONA");
    // no explicit reset: the PI changed, so the name is relearned from scratch
    feed(d, psBits(0xD302, "NEWSTATN", 1, {0, 1}));
    EXPECT_NE(d.getPSName(true), "STATIONA") << "the old name must not survive a PI change";
    EXPECT_FALSE(d.PSNameValid());
    feed(d, psBits(0xD302, "NEWSTATN", 3));
    EXPECT_EQ(d.getPSName(true), "NEWSTATN");
    d.requestReset();
    settle();
    feed(d, psBits(0xE403, "OTHERSTN", 3));
    EXPECT_EQ(d.getPSName(true), "OTHERSTN");
}

TEST(RdsGarbage, UncorrectableBlockMidNameIsHandled) {
    rds::Decoder d;
    std::vector<uint8_t> bits;
    for (int cycle = 0; cycle < 4; cycle++)
        for (int s = 0; s < 4; s++) {
            pushPsGroup(bits, 0xC201, "STATIONA", s);
            if (cycle == 1 && s == 2) smashLastBlock(bits);
        }
    feed(d, bits);
    ASSERT_TRUE(d.PSNameValid());
    EXPECT_EQ(d.getPSName(true), "STATIONA");
}

TEST(RdsGarbage, ACharacterBlockAlwaysSmashedNeverCompletesTheName) {
    rds::Decoder d;
    std::vector<uint8_t> bits;
    for (int cycle = 0; cycle < 8; cycle++)
        for (int s = 0; s < 4; s++) {
            pushPsGroup(bits, 0xC201, "STATIONA", s);
            if (s == 2) smashLastBlock(bits);
        }
    feed(d, bits);
    EXPECT_FALSE(d.PSNameValid()) << d.getPSName(true);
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
