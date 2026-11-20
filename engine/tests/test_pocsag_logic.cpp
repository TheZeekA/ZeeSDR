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
    // Review M-a: the numeric specials (here '-') still count as numbers
    m = decode(pocsagCodewords(1000, 2, "555-1234", true));
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(m[0].kind, Kind::Numeric);
    EXPECT_EQ(m[0].text, "555-1234");
    m = decode(pocsagCodewords(1000, 1, "PHONE 555 1234", false));
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(m[0].kind, Kind::Alphanumeric) << "text with digits on function 1 stays text";
    EXPECT_EQ(m[0].text, "PHONE 555 1234");
}

// A numeric codeword from an independent reference: ITU-R M.584 as multimon-ng decodes it (each BCD digit sent least
// significant bit first), with the check bits computed by hand (an independent long division over GF(2))
TEST(PocsagLogic, NumericCodewordLiteral) {
    EXPECT_EQ(zeesdr::test::pocsagPayloadsNumeric("12345")[0], 0x84C2Au) << "1000 0100 1100 0010 1010";
    EXPECT_EQ(encodeCodeword((1u << 20) | 0x84C2Au), 0xC261572Cu);
    EXPECT_EQ(decodeNumeric({(0xC261572Cu >> 11) & 0xFFFFF}), "12345");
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

// Review I1: noise that happens to contain a sync codeword is followed by random codewords. Those almost always include
// one that cannot be corrected, and the lock is never confirmed by a second sync, so nothing is shown.
TEST(PocsagLogic, RandomBatchesAfterSyncMakeNoMessages) {
    uint32_t s = 2024;
    auto rnd = [&] {
        s = s * 1664525u + 1013904223u;
        uint32_t hi = s & 0xFFFF0000u;
        s = s * 1664525u + 1013904223u;
        return hi | (s >> 16);
    };
    int n = 0;
    Decoder d;
    d.onMessage = [&](const Message&) { n++; };
    for (int trial = 0; trial < 10000; trial++) {
        std::vector<uint32_t> cws = {kSyncCodeword};
        for (int k = 0; k < kBatchCodewords + 2; k++) cws.push_back(rnd());
        const auto bits = pocsagBits(cws);
        d.process(bits.data(), static_cast<int>(bits.size()));
    }
    EXPECT_LE(n, 1) << "junk messages from 10 000 noise locks";
    // A near-sync (2 bits off) in noise is not a lock at all
    Decoder d2;
    int n2 = 0;
    d2.onMessage = [&](const Message&) { n2++; };
    auto good = pocsagCodewords(1234567, 3, "HELLO", false);
    good.erase(good.begin(), good.begin() + 18);  // no preamble
    good[0] ^= 0x00010001u;                       // the sync with 2 bits wrong
    const auto bits = pocsagBits(good);
    d2.process(bits.data(), static_cast<int>(bits.size()));
    EXPECT_EQ(n2, 0) << "a damaged sync without a preamble before it is ignored";
    // ... while after a preamble it is accepted
    auto withPreamble = pocsagCodewords(1234567, 3, "HELLO", false);
    withPreamble[18] ^= 0x00010001u;
    EXPECT_EQ(decode(withPreamble).size(), 1u);
}

// Review I2: one uncorrectable codeword inside a message keeps its raw bits, so the characters after it are right
TEST(PocsagLogic, OneBadCodewordKeepsAlignment) {
    const std::string text = "HELLO WORLD, THIS SYNTHETIC MESSAGE SPANS TWO BATCHES SO THE LOCK IS CONFIRMED 0123456789";
    auto cws = pocsagCodewords(1234560, 3, text, false);  // frame 0
    // The third message codeword (characters 5..8 roughly) gets 3 bit errors
    size_t idx = firstMessageCodeword(cws) + 2;
    cws[idx] ^= (1u << 4) | (1u << 17) | (1u << 25);
    auto m = decode(cws);
    ASSERT_EQ(m.size(), 1u);
    ASSERT_EQ(m[0].text.size(), text.size());
    // Codeword 3 carries bits 40..59 of the 7-bit stream: characters 5..8; everything from character 9 on is intact
    EXPECT_EQ(m[0].text.substr(9), text.substr(9));
    EXPECT_EQ(m[0].text.substr(0, 5), text.substr(0, 5));
    EXPECT_EQ(m[0].text.substr(5, 4), "????") << "second review I-3: the uncorrected characters are shown as unknown";
}

// Second review I-1: a page that fits in one batch, after a preamble, with one uncorrectable idle codeword, is shown
TEST(PocsagLogic, SingleBatchPageWithOneBadCodewordDelivered) {
    auto cws = pocsagCodewords(1234560, 3, "SHORT", false);  // frame 0: address, 2 message codewords, then idles
    // Damage an idle codeword after the message (3 bits: uncorrectable)
    const size_t idle = firstMessageCodeword(cws) + 3;
    ASSERT_EQ(cws[idle], kIdleCodeword);
    cws[idle] ^= (1u << 2) | (1u << 12) | (1u << 22);
    auto m = decode(cws);
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(m[0].text, "SHORT");
}

// Second review I-3: a raw codeword in a numeric page gives "?????" and does not make a function 1/2 text numeric
TEST(PocsagLogic, RawCodewordInNumericAndText) {
    auto cws = pocsagCodewords(1234560, 0, "0123456789012345", true);  // frame 0, 4 numeric codewords
    const size_t second = firstMessageCodeword(cws) + 1;
    cws[second] ^= (1u << 3) | (1u << 13) | (1u << 23);
    auto m = decode(cws);
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(m[0].kind, Kind::Numeric);
    EXPECT_EQ(m[0].text, "01234?????01234" "5");
    // A text page on function 2 with one raw codeword stays text, '?' for its characters
    const std::string text = "MEET AT GATE 7 AFTER LUNCH";
    auto t = pocsagCodewords(1234560, 2, text, false);
    t[firstMessageCodeword(t) + 1] ^= (1u << 3) | (1u << 13) | (1u << 23);
    m = decode(t);
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(m[0].kind, Kind::Alphanumeric);
    ASSERT_EQ(m[0].text.size(), text.size());
    EXPECT_NE(m[0].text.find('?'), std::string::npos);
    EXPECT_EQ(m[0].text.substr(9), text.substr(9)) << "characters after the raw codeword (chars 2..8) are intact";
}

// Second review I-2: digit strings on functions 1 and 2 are numbers; text with CR/LF stays text
TEST(PocsagLogic, NumericHeuristicDigitsAndCrLf) {
    const char* digits[] = {"555", "5551", "55512", "555123", "5551234", "55512345", "555123456", "5551234567"};
    for (int fn : {1, 2})
        for (const char* d : digits) {
            auto m = decode(pocsagCodewords(1000, fn, d, true));
            ASSERT_EQ(m.size(), 1u) << d;
            EXPECT_EQ(m[0].kind, Kind::Numeric) << "function " << fn << ": " << d;
            EXPECT_EQ(m[0].text, d);
        }
    for (int fn : {1, 2}) {
        auto m = decode(pocsagCodewords(1000, fn, "CALL 5551234\r\nTHANKS", false));
        ASSERT_EQ(m.size(), 1u);
        EXPECT_EQ(m[0].kind, Kind::Alphanumeric) << "function " << fn;
        EXPECT_EQ(m[0].text, "CALL 5551234\r\nTHANKS");
    }
}

// ---- Phase 3c review ----

namespace {
uint32_t lcg(uint32_t& s) {
    s = s * 1664525u + 1013904223u;
    const uint32_t hi = s & 0xFFFF0000u;
    s = s * 1664525u + 1013904223u;
    return hi | (s >> 16);
}
}  // namespace

// A fade inside a confirmed lock: a real page, then random codewords for the rest of the batch. No junk comes out.
TEST(PocsagLogic, FadeAfterRealPageMakesNoJunk) {
    int junk = 0;
    for (uint32_t seed = 1; seed <= 300; seed++) {
        auto cws = pocsagCodewords(1234560, 3, "REAL", false);  // frame 0: address, 2 message codewords, idles
        uint32_t s = seed;
        const size_t from = firstMessageCodeword(cws) + 2;  // after the message
        for (size_t i = from; i < 18 + 17; i++) cws[i] = lcg(s);
        for (const Message& m : decode(cws))
            if (m.text != "REAL") junk++;
    }
    EXPECT_EQ(junk, 0);
}

TEST(PocsagLogic, ToneOnlyThenDamagedIdle) {
    auto cws = pocsagCodewords(1234560, 1, "", false);  // frame 0: the address, then idles
    const size_t addr = 18 + 1;
    ASSERT_EQ(cws[addr] >> 31, 0u);
    ASSERT_EQ(cws[addr + 1], kIdleCodeword);
    cws[addr + 1] ^= (1u << 2) | (1u << 12) | (1u << 22);  // the idle after the address, uncorrectable
    auto m = decode(cws);
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(m[0].kind, Kind::ToneOnly);
    EXPECT_EQ(m[0].address, 1234560u);
}

TEST(PocsagLogic, AllRawPayloadDropped) {
    auto cws = pocsagCodewords(1234560, 3, "AB", false);  // frame 0: address, 1 message codeword, idles
    cws[firstMessageCodeword(cws)] ^= (1u << 2) | (1u << 12) | (1u << 22);
    const auto m = decode(cws);
    EXPECT_TRUE(m.empty()) << "a message made only of an uncorrected codeword is neither text nor a tone-only page: "
                           << (m.empty() ? "" : m[0].text);
}

// An uncorrectable codeword that looks like an address ends the message, marked as possibly cut
TEST(PocsagLogic, AddressLikeDamageCutsMessage) {
    const std::string text = "ONE TWO THREE FOUR FIVE";
    auto cws = pocsagCodewords(1234560, 3, text, false);
    const size_t third = firstMessageCodeword(cws) + 2;
    cws[third] = pocsag::encodeCodeword(((4000u >> 3) << 2) | 3u) ^ ((1u << 3) | (1u << 13) | (1u << 23));  // an address, damaged
    auto m = decode(cws);
    ASSERT_EQ(m.size(), 1u);
    const std::string cut = "\xE2\x80\xA6";
    ASSERT_GE(m[0].text.size(), cut.size());
    EXPECT_EQ(m[0].text.substr(m[0].text.size() - cut.size()), cut);
    EXPECT_EQ(m[0].text.substr(0, 5), text.substr(0, 5));
}

// Known limit (documented in pocsag.h): on function 1 or 2 a short text WITHOUT ETX/EOT whose bits, read as 4-bit
// characters, are all digits, spaces or '-' shows as Numbers. "HI" and "CALL" are such texts; with the ETX that real
// alphanumeric pages end with, they are clean text and show as Text.
TEST(PocsagLogic, EtxLessShortTextOnFunction2) {
    for (const char* t : {"HI", "CALL"}) {
        auto m = decode(pocsagCodewords(1000, 2, t, false));
        ASSERT_EQ(m.size(), 1u) << t;
        EXPECT_EQ(m[0].kind, Kind::Numeric) << t << ": the known limit (if this changes, update pocsag.h)";
        m = decode(pocsagCodewords(1000, 2, std::string(t) + "\x03", false));
        ASSERT_EQ(m.size(), 1u) << t;
        EXPECT_EQ(m[0].kind, Kind::Alphanumeric) << t << " with ETX";
        EXPECT_EQ(m[0].text, t);
    }
    for (const char* t : {"OK", "YES"}) {
        auto m = decode(pocsagCodewords(1000, 2, t, false));
        ASSERT_EQ(m.size(), 1u) << t;
        EXPECT_EQ(m[0].kind, Kind::Alphanumeric) << t;
        EXPECT_EQ(m[0].text, t);
    }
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
