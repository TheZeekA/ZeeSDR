// SPDX-License-Identifier: GPL-3.0-or-later
// POCSAG decode logic (pager_decoder/src/pocsag, Phase 4a Task 2, ruling B1) fed codewords from the synthetic encoder.
// Every message here is synthetic.
#include <gtest/gtest.h>
#include "pocsag/dedupe.h"
#include "pocsag/pocsag.h"
#include "support/pocsag_encoder.h"
#include <bit>
#include <vector>

using namespace pocsag;
using zeesdr::test::pocsagBits;
using zeesdr::test::pocsagCodewords;

namespace {

std::vector<Message> decode(const std::vector<uint32_t>& codewords, std::vector<uint8_t> trailing = {}) {
    std::vector<Message> got;
    Decoder d;
    d.onMessage = [&](const Message& m) { got.push_back(m); };
    std::vector<uint8_t> bits = pocsagBits(codewords);
    bits.insert(bits.end(), trailing.begin(), trailing.end());
    // A few noise-like bits before and after (alternating, no sync in them)
    std::vector<uint8_t> all(64, 0);
    for (size_t i = 0; i < all.size(); i++) all[i] = static_cast<uint8_t>(i % 3 == 0);
    all.insert(all.end(), bits.begin(), bits.end());
    for (int i = 0; i < 64; i++) all.push_back(static_cast<uint8_t>(i % 3 == 0));
    d.process(all.data(), static_cast<int>(all.size()));
    return got;
}

// Index of the first message codeword after the address (skips preamble, sync and the idle codewords before the frame)
size_t firstMessageCodeword(const std::vector<uint32_t>& cws) {
    for (size_t i = 0; i < cws.size(); i++)
        if (cws[i] != kSyncCodeword && (cws[i] >> 31) == 1 && cws[i] != zeesdr::test::kPocsagPreambleWord) return i;
    return cws.size();
}

}  // namespace

// Ruling I6: the encoder's pins, against values computed by hand (an independent long division over GF(2))
TEST(PocsagLogic, EncoderPins) {
    EXPECT_EQ(kSyncCodeword, 0x7CD215D8u);
    EXPECT_EQ(kIdleCodeword, 0x7A89C197u);
    EXPECT_EQ(encodeCodeword(0x7A89C197u >> 11), 0x7A89C197u) << "the idle codeword is a valid codeword";
    EXPECT_EQ(encodeCodeword((((1234567u >> 3) & 0x3FFFF) << 2) | 3u), 0x4B5A1A25u) << "address 1234567, function 3";
    // "ZE" + the first 6 bits of "E", 7-bit characters LSB first: payload 0x5B468
    EXPECT_EQ(zeesdr::test::pocsagPayloadsAlpha("ZEE")[0], 0x5B468u);
    EXPECT_EQ(encodeCodeword((1u << 20) | 0x5B468u), 0xADA34009u) << "a hand-computed alphanumeric codeword";
    EXPECT_EQ(bchSyndrome(0xADA34009u), 0u);
    EXPECT_EQ(std::popcount(0xADA34009u) % 2, 0) << "even parity";
}

TEST(PocsagLogic, EncoderDecoderRoundTrip) {
    auto m = decode(pocsagCodewords(1234567, 3, "HELLO", false));
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(m[0].address, 1234567u);
    EXPECT_EQ(m[0].function, 3);
    EXPECT_EQ(m[0].kind, Kind::Alphanumeric);
    EXPECT_EQ(m[0].text, "HELLO");

    m = decode(pocsagCodewords(200005, 0, "0123456789", true));
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(m[0].address, 200005u);
    EXPECT_EQ(m[0].function, 0);
    EXPECT_EQ(m[0].kind, Kind::Numeric);
    EXPECT_EQ(m[0].text, "0123456789");

    m = decode(pocsagCodewords(77, 1, "", false));
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(m[0].address, 77u);
    EXPECT_EQ(m[0].function, 1);
    EXPECT_EQ(m[0].kind, Kind::ToneOnly);
    EXPECT_TRUE(m[0].text.empty());

    // A long message spans batches
    const std::string longText = "THIS SYNTHETIC TEST MESSAGE IS LONG ENOUGH TO NEED MORE THAN ONE BATCH OF CODEWORDS 123";
    m = decode(pocsagCodewords(1048575, 3, longText, false));
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(m[0].text, longText);
}

// The function bits decide the kind; 1 and 2 are text unless the payload is valid BCD (documented heuristic)
TEST(PocsagLogic, KindFromFunctionBits) {
    auto m = decode(pocsagCodewords(1000, 2, "555 1234", true));
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(m[0].kind, Kind::Numeric);
    EXPECT_EQ(m[0].text, "555 1234");
    m = decode(pocsagCodewords(1000, 2, "CALL ME", false));
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(m[0].kind, Kind::Alphanumeric);
    EXPECT_EQ(m[0].text, "CALL ME");
    m = decode(pocsagCodewords(1000, 3, "12345", true));
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(m[0].kind, Kind::Alphanumeric) << "function 3 is always text";
}

TEST(PocsagLogic, BchCorrectsTwoBitErrors) {
    const uint32_t good = 0xADA34009u;
    for (int i = 0; i < 32; i++) {
        uint32_t out = 0;
        int fixed = 0;
        ASSERT_TRUE(correctCodeword(good ^ (1u << i), out, &fixed)) << i;
        EXPECT_EQ(out, good);
        EXPECT_EQ(fixed, 1);
        for (int j = i + 1; j < 32; j++) {
            ASSERT_TRUE(correctCodeword(good ^ (1u << i) ^ (1u << j), out, &fixed)) << i << "," << j;
            EXPECT_EQ(out, good) << i << "," << j;
            EXPECT_EQ(fixed, 2);
        }
    }
    // Two errors in each message codeword still give the right text
    auto cws = pocsagCodewords(1234567, 3, "HELLO WORLD", false);
    const size_t first = firstMessageCodeword(cws);
    for (size_t i = first; i < cws.size(); i++)
        if (cws[i] != kSyncCodeword && cws[i] != kIdleCodeword) cws[i] ^= (1u << 5) | (1u << 27);
    auto m = decode(cws);
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(m[0].text, "HELLO WORLD");
}

TEST(PocsagLogic, ThreeBitErrorsDropMessage) {
    const uint32_t good = 0xADA34009u;
    int accepted = 0;
    for (int i = 0; i < 32; i++)
        for (int j = i + 1; j < 32; j++)
            for (int k = j + 1; k < 32; k++) {
                uint32_t out;
                if (correctCodeword(good ^ (1u << i) ^ (1u << j) ^ (1u << k), out)) accepted++;
            }
    EXPECT_EQ(accepted, 0) << "the extended code detects every 3-bit error";
    // Three errors in every message codeword: no wrong text is ever emitted
    auto cws = pocsagCodewords(1234567, 3, "HELLO WORLD", false);
    const size_t first = firstMessageCodeword(cws);
    for (size_t i = first; i < cws.size(); i++)
        if (cws[i] != kSyncCodeword && cws[i] != kIdleCodeword) cws[i] ^= (1u << 3) | (1u << 14) | (1u << 29);
    for (const Message& m : decode(cws)) EXPECT_NE(m.kind, Kind::Alphanumeric) << "text from corrupt codewords: " << m.text;
}

TEST(PocsagLogic, DesyncFlushesMessage) {
    // Address 4240 is in frame 0, and 42 characters fill the other 15 codewords of the batch exactly (15 x 20 bits).
    // The stream is cut after that batch: no idle codeword ends the message, the next sync never comes, and the lost
    // sync flushes it.
    const std::string text = "SYNC LOST AFTER THIS FULL BATCH OF TEXT 42";
    ASSERT_EQ(text.size(), 42u);
    auto cws = pocsagCodewords(4240, 3, text, false);
    ASSERT_GE(cws.size(), 18u + 17u);
    std::vector<uint32_t> cut(cws.begin(), cws.begin() + 18 + 17);
    ASSERT_EQ(cut.back() >> 31, 1u) << "the batch ends with a message codeword";
    auto m = decode(cut);
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(m[0].text, text);
}

TEST(PocsagLogic, NoiseBitsMakeNoMessages) {
    std::vector<uint8_t> bits(200000);
    uint32_t s = 99;
    for (auto& b : bits) {
        s = s * 1664525u + 1013904223u;
        b = static_cast<uint8_t>((s >> 16) & 1);
    }
    int n = 0;
    Decoder d;
    d.onMessage = [&](const Message&) { n++; };
    d.process(bits.data(), static_cast<int>(bits.size()));
    EXPECT_EQ(n, 0);
}

TEST(PocsagLogic, DedupeAcrossChains) {
    Dedupe dd;
    const auto t0 = Dedupe::Clock::now();
    EXPECT_TRUE(dd.accept(1, 3, "A", t0));
    EXPECT_FALSE(dd.accept(1, 3, "A", t0 + std::chrono::milliseconds(1900)));
    EXPECT_TRUE(dd.accept(1, 3, "B", t0 + std::chrono::milliseconds(1900))) << "other text";
    EXPECT_TRUE(dd.accept(2, 3, "A", t0 + std::chrono::milliseconds(1900))) << "other address";
    EXPECT_TRUE(dd.accept(1, 3, "A", t0 + std::chrono::milliseconds(2100))) << "after the window";
}
