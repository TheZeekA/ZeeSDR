// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 4b Task 1: the LRPT link layer (convolutional code, frame search, derandomiser, Reed-Solomon, VCDU). Pure
// functions on synthetic data, no devices, no sound. All inputs are generated here.
#include <gtest/gtest.h>
#include <random>
#include <set>
#include "support/lrpt_encoder.h"

using namespace lrpttest;

namespace {
std::vector<Vcdu> randomFrames(int n, uint32_t seed, uint32_t firstCounter = 100) {
    std::mt19937 rng(seed);
    std::vector<Vcdu> out;
    for (int i = 0; i < n; i++) {
        uint8_t zone[lrpt::kPacketZoneBytes];
        for (auto& b : zone) b = static_cast<uint8_t>(rng());
        out.push_back(makeVcdu(zone, 2047, firstCounter + i));
    }
    return out;
}
}  // namespace

// Hand computed: the impulse response of the code. Input 1 then zeros from state 0 gives G1 = 1111001 and
// G2 = 1011011 inverted (0100100), read as pairs.
TEST(LrptViterbi, ImpulseResponseIsThePublishedPolynomials) {
    const uint8_t bits[7] = { 1, 0, 0, 0, 0, 0, 0 };
    uint8_t coded[14];
    uint32_t st = 0;
    lrpt::convEncode(bits, 7, coded, st);
    const uint8_t expect[14] = { 1, 0, 1, 1, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0 };
    for (int i = 0; i < 14; i++) EXPECT_EQ(coded[i], expect[i]) << "coded bit " << i;
}

TEST(LrptViterbi, CorrectsInjectedErrors) {
    std::mt19937 rng(7);
    const size_t n = 6000, tail = 60;
    std::vector<uint8_t> bits(n + tail), coded(2 * (n + tail));
    for (auto& b : bits) b = static_cast<uint8_t>(rng() & 1);
    uint32_t st = 0;
    lrpt::convEncode(bits.data(), bits.size(), coded.data(), st);
    lrpt::Viterbi27 v;
    for (double rate : { 0.0, 0.01 }) {
        std::vector<int8_t> soft(coded.size());
        int flipped = 0;
        for (size_t i = 0; i < coded.size(); i++) {
            int bit = coded[i];
            if (rate > 0 && std::uniform_real_distribution<double>(0, 1)(rng) < rate) { bit ^= 1; flipped++; }
            soft[i] = bit ? 90 : -90;
        }
        std::vector<uint8_t> out(bits.size());
        v.decode(soft.data(), bits.size(), out.data());
        EXPECT_TRUE(std::equal(bits.begin(), bits.begin() + n, out.begin())) << "error rate " << rate << " flipped " << flipped;
    }
}

TEST(LrptDerand, KnownSequence) {
    const uint8_t* s = lrpt::derandSequence();
    const uint8_t expect[8] = { 0xFF, 0x48, 0x0E, 0xC0, 0x9A, 0x0D, 0x70, 0xBC };
    for (int i = 0; i < 8; i++) EXPECT_EQ(s[i], expect[i]) << i;
    std::vector<uint8_t> d(1020), copy;
    std::mt19937 rng(3);
    for (auto& b : d) b = static_cast<uint8_t>(rng());
    copy = d;
    lrpt::derandomise(d.data(), d.size());
    EXPECT_NE(d, copy);
    lrpt::derandomise(d.data(), d.size());
    EXPECT_EQ(d, copy);
    // the byte pattern repeats every 255 bytes
    std::vector<uint8_t> z(600, 0);
    lrpt::derandomise(z.data(), z.size());
    for (size_t i = 255; i < z.size(); i++) EXPECT_EQ(z[i], z[i - 255]);
}

TEST(LrptRs, TablesAndGenerator) {
    // the generator polynomial of the CCSDS code is palindromic and monic
    const uint8_t* g = lrpt::rsGenerator();
    EXPECT_EQ(g[0], 1);
    for (int i = 0; i <= 32; i++) EXPECT_EQ(g[i], g[32 - i]) << i;
    // the published CCSDS conversion table (Berlekamp dual basis), first entries as in libfec / SatDump
    const uint8_t* to = lrpt::rsToDualBasis();
    const uint8_t expect[8] = { 0x00, 0x7b, 0xaf, 0xd4, 0x99, 0xe2, 0x36, 0x4d };
    for (int i = 0; i < 8; i++) EXPECT_EQ(to[i], expect[i]) << i;
    const uint8_t* from = lrpt::rsFromDualBasis();
    for (int i = 0; i < 256; i++) EXPECT_EQ(from[to[i]], i);
    EXPECT_EQ(from[1], 0xcc);  // and the inverse of the published ToDualBasis / FromDualBasis pair
    EXPECT_EQ(from[2], 0xac);
    EXPECT_EQ(from[4], 0x79);
    EXPECT_EQ(lrpt::gfExp(0), 1);
    EXPECT_EQ(lrpt::gfExp(8), 0x87);  // alpha^8 = alpha^7 + alpha^2 + alpha + 1
}

TEST(LrptRs, CorrectsUpTo16) {
    std::mt19937 rng(11);
    for (int nerr : { 0, 1, 5, 16 }) {
        uint8_t cw[255];
        for (int i = 0; i < 223; i++) cw[i] = static_cast<uint8_t>(rng());
        lrpt::rsEncode(cw);
        uint8_t orig[255];
        std::copy(cw, cw + 255, orig);
        std::set<int> pos;
        while (static_cast<int>(pos.size()) < nerr) pos.insert(static_cast<int>(rng() % 255));
        for (int p : pos) cw[p] ^= static_cast<uint8_t>(1 + rng() % 255);
        EXPECT_EQ(lrpt::rsDecode(cw), nerr);
        EXPECT_TRUE(std::equal(cw, cw + 255, orig)) << nerr << " errors";
    }
}

TEST(LrptRs, InterleavedSixteenPerCodeword) {
    std::mt19937 rng(5);
    auto frames = randomFrames(1, 21);
    Vcdu v = frames[0], orig = v;
    for (int b = 0; b < 4; b++) {
        std::set<int> pos;
        while (pos.size() < 16) pos.insert(static_cast<int>(rng() % 255));
        for (int p : pos) v[p * 4 + b] ^= static_cast<uint8_t>(1 + rng() % 255);
    }
    EXPECT_EQ(lrpt::rsDecodeInterleaved(v.data()), 64);
    EXPECT_EQ(v, orig);
}

TEST(LrptRs, UncorrectableDropped) {
    std::mt19937 rng(9);
    auto frames = randomFrames(1, 22);
    Vcdu v = frames[0], orig = v;
    std::set<int> pos;
    while (pos.size() < 17) pos.insert(static_cast<int>(rng() % 255));
    for (int p : pos) v[p * 4] ^= static_cast<uint8_t>(1 + rng() % 255);  // 17 errors in codeword 0
    EXPECT_EQ(lrpt::rsDecodeInterleaved(v.data()), -1);
    // total garbage is never "corrected" into a frame either
    std::vector<uint8_t> garbage(1020);
    int accepted = 0;
    for (int i = 0; i < 50; i++) {
        for (auto& b : garbage) b = static_cast<uint8_t>(rng());
        if (lrpt::rsDecodeInterleaved(garbage.data()) >= 0) accepted++;
    }
    EXPECT_EQ(accepted, 0);
}

TEST(LrptCadu, CounterGapCounted) {
    lrpt::VcduTracker t;
    EXPECT_EQ(t.onFrame(10), 0u);
    EXPECT_EQ(t.onFrame(11), 0u);
    EXPECT_EQ(t.onFrame(15), 3u);
    EXPECT_EQ(t.lost(), 3u);
    EXPECT_EQ(t.onFrame(0xFFFFFF), 0xFFFFFFu - 16u);  // a wild jump counts, bounded by the 24-bit counter
    // wrap-around is not a gap
    lrpt::VcduTracker w;
    w.onFrame(0xFFFFFF);
    EXPECT_EQ(w.onFrame(0), 0u);
    // header fields round trip
    auto f = makeVcdu(std::vector<uint8_t>(882, 0).data(), 123, 0x123456, 5, 0x2B);
    const auto h = lrpt::parseVcdu(f.data());
    EXPECT_TRUE(h.valid);
    EXPECT_EQ(h.vcid, 5);
    EXPECT_EQ(h.scid, 0x2B);
    EXPECT_EQ(h.counter, 0x123456u);
    EXPECT_EQ(h.firstHeaderPointer, 123);
}

TEST(LrptLink, NoiseNeverLocks) {
    std::mt19937 rng(77);
    std::vector<int8_t> noise(2 * 300000);
    for (auto& b : noise) b = static_cast<int8_t>(static_cast<int>(rng() % 255) - 127);
    int frames = 0;
    lrpt::LinkDecoder dec([&](const lrpt::LinkDecoder::Frame&) { frames++; });
    for (size_t i = 0; i < noise.size(); i += 20000) dec.push(noise.data() + i, std::min<size_t>(20000, noise.size() - i));
    EXPECT_EQ(frames, 0);
    EXPECT_FALSE(dec.locked());
    EXPECT_EQ(dec.stats().locks, 0u);
}

TEST(LrptLink, AmbiguitySearchFindsAllEight) {
    const auto frames = randomFrames(7, 31);
    std::set<int> reported;
    for (int h = 0; h < 8; h++) {
        Channel ch;
        ch.hypothesis = h;
        ch.leadSyms = 1234 + h * 37;  // the first marker is not at the start
        ch.noise = 20;
        ch.seed = 100 + h;
        const auto soft = encodeCadus(frames, ch);
        std::vector<lrpt::LinkDecoder::Frame> got;
        lrpt::LinkDecoder dec([&](const lrpt::LinkDecoder::Frame& f) { got.push_back(f); });
        for (size_t i = 0; i < soft.size(); i += 5000) dec.push(soft.data() + i, std::min<size_t>(5000, soft.size() - i));
        ASSERT_GE(got.size(), 5u) << "hypothesis " << h;
        for (size_t i = 0; i < got.size(); i++) {
            ASSERT_LT(i, frames.size());
            EXPECT_TRUE(std::equal(frames[i].begin(), frames[i].end(), got[i].vcdu)) << "hyp " << h << " frame " << i;
        }
        EXPECT_TRUE(dec.locked());
        reported.insert(got[0].hypothesis);
    }
    EXPECT_EQ(reported.size(), 8u);
}

TEST(LrptLink, RecoversFromLostFramesAndRelocks) {
    // 5 good frames, 12 frames of noise, 6 good frames: the lock drops in the noise and comes back
    auto a = randomFrames(5, 41, 0), b = randomFrames(6, 42, 100);
    Channel ch;
    ch.tailSyms = 0;
    auto s1 = encodeCadus(a, ch);
    std::mt19937 rng(5);
    std::vector<int8_t> noise(2 * 8192 * 12);
    for (auto& v : noise) v = static_cast<int8_t>(static_cast<int>(rng() % 255) - 127);
    Channel ch2;
    ch2.seed = 9;
    auto s2 = encodeCadus(b, ch2);
    std::vector<int8_t> all = s1;
    all.insert(all.end(), noise.begin(), noise.end());
    all.insert(all.end(), s2.begin(), s2.end());
    int frames = 0;
    lrpt::LinkDecoder dec([&](const lrpt::LinkDecoder::Frame&) { frames++; });
    for (size_t i = 0; i < all.size(); i += 7000) dec.push(all.data() + i, std::min<size_t>(7000, all.size() - i));
    EXPECT_GE(frames, 8);
    EXPECT_GE(dec.stats().locks, 2u);
    EXPECT_GE(dec.stats().losses, 1u);
}
