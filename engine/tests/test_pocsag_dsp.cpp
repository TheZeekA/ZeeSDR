// SPDX-License-Identifier: GPL-3.0-or-later
// The POCSAG demodulator chain on synthetic baseband (headless, no audio, no radio): a real transmitter is never exactly
// on the channel centre (a cheap RTL-SDR is tens of ppm off, which is several kHz at 153 MHz; a click-to-tune lands
// within a channel step), so the chain has to cope with a constant frequency offset, either tone polarity, every speed.
#include <gtest/gtest.h>
#include <set>
#include <string>
#include <vector>
#include "pocsag/decoder.h"
#include "pocsag/dsp.h"
#include "support/pocsag_encoder.h"

namespace {

constexpr double kRate = kPocsagSampleRate;

std::set<std::string> run(double baud, double offsetHz, bool invertSignal, bool invertDecoder, double snrDb = 20, bool numeric = false,
                          const char* text = "HELLO PAGER 42") {
    auto iq = zeesdr::test::fskModulate(zeesdr::test::pocsagCodewords(1234567, numeric ? 0 : 3, text, numeric), baud, kRate, 4500, 150, snrDb, 11,
                                        offsetHz, 0.25, invertSignal);
    POCSAGDSP dsp;
    dsp.init(nullptr, kRate, baud, invertDecoder);
    pocsag::Decoder dec;
    std::set<std::string> out;
    dec.onMessage = [&](const pocsag::Message& m) { out.insert(m.text); };
    std::vector<uint8_t> bits(8192);
    for (size_t i = 0; i < iq.size(); i += 4096) {
        const int n = static_cast<int>(std::min<size_t>(4096, iq.size() - i));
        std::vector<dsp::complex_t> block(n);
        for (int k = 0; k < n; k++) block[k] = { iq[i + k].real(), iq[i + k].imag() };
        const int c = dsp.process(n, block.data(), bits.data());
        dec.process(bits.data(), c);
    }
    return out;
}

}  // namespace

TEST(PocsagDsp, DecodesOnCentre) {
    for (double baud : { 512.0, 1200.0, 2400.0 }) EXPECT_EQ(run(baud, 0, false, false).count("HELLO PAGER 42"), 1u) << baud;
}

TEST(PocsagDsp, ToleratesFrequencyOffset) {
    for (double baud : { 512.0, 1200.0, 2400.0 })
        for (double off : { -4000.0, -2500.0, -1000.0, 1000.0, 2500.0, 4000.0 })
            EXPECT_EQ(run(baud, off, false, false).count("HELLO PAGER 42"), 1u) << baud << " baud, offset " << off << " Hz";
}

TEST(PocsagDsp, ToleratesOffsetAtModerateNoise) {
    for (double off : { -3000.0, 3000.0 })
        EXPECT_EQ(run(1200, off, false, false, 14).count("HELLO PAGER 42"), 1u) << off;
}

TEST(PocsagDsp, NumericWithOffset) {
    EXPECT_EQ(run(1200, 3000, false, false, 20, true, "0212345678").count("0212345678"), 1u);
}

TEST(PocsagDsp, TriesBothPolarities) {
    // A signal with the tones the other way round decodes with no setting at all
    for (double baud : { 512.0, 1200.0, 2400.0 }) {
        auto iq = zeesdr::test::fskModulate(zeesdr::test::pocsagCodewords(1234567, 3, "SWAPPED", false), baud, kRate, 4500, 0, 20, 5, 1500,
                                            0.25, true);
        POCSAGDSP dsp;
        dsp.init(nullptr, kRate, baud, false);
        PocsagBitDecoder both;
        std::set<std::string> got;
        both.onMessage = [&](const pocsag::Message& m, bool swapped) {
            got.insert(m.text);
            EXPECT_TRUE(swapped);
        };
        std::vector<uint8_t> bits(8192);
        for (size_t i = 0; i < iq.size(); i += 4096) {
            const int n = static_cast<int>(std::min<size_t>(4096, iq.size() - i));
            std::vector<dsp::complex_t> block(n);
            for (int k = 0; k < n; k++) block[k] = { iq[i + k].real(), iq[i + k].imag() };
            both.process(bits.data(), dsp.process(n, block.data(), bits.data()));
        }
        EXPECT_EQ(got.count("SWAPPED"), 1u) << baud;
    }
}

TEST(PocsagDsp, NoiseOnlyMakesNothing) {
    EXPECT_TRUE(zeesdr::test::fskModulate({}, 1200, kRate, 4500, 0, 20, 3, 0, 2.0).size() > 0);
    POCSAGDSP dsp;
    dsp.init(nullptr, kRate, 1200, false);
    PocsagBitDecoder both;
    int n = 0;
    both.onMessage = [&](const pocsag::Message&, bool) { n++; };
    auto iq = zeesdr::test::fskModulate({}, 1200, kRate, 4500, 0, 6, 9, 2000, 30.0);
    std::vector<uint8_t> bits(8192);
    for (size_t i = 0; i + 4096 <= iq.size(); i += 4096) {
        std::vector<dsp::complex_t> block(4096);
        for (int k = 0; k < 4096; k++) block[k] = { iq[i + k].real(), iq[i + k].imag() };
        both.process(bits.data(), dsp.process(4096, block.data(), bits.data()));
    }
    EXPECT_EQ(n, 0);
}

#include "status.h"

TEST(PagerStatus, SaysWhatIsHappening) {
    pagerstatus::Snapshot s;
    EXPECT_NE(pagerstatus::describe(s).find("Looking for pager signals"), std::string::npos);

    s.msSinceCarrier = 2000;
    const std::string notPocsag = pagerstatus::describe(s);
    EXPECT_NE(notPocsag.find("FLEX"), std::string::npos) << notPocsag;
    EXPECT_NE(notPocsag.find("encrypted"), std::string::npos);

    s.locks = 3;
    s.lockBaud = 1200;
    s.msSinceLock = 1000;
    s.codewordsFailed = 40;
    s.codewordsCorrected = 2;
    const std::string heard = pagerstatus::describe(s);
    EXPECT_NE(heard.find("POCSAG at 1200 baud"), std::string::npos) << heard;
    EXPECT_NE(heard.find("no message"), std::string::npos);
    EXPECT_NE(heard.find("Tone-only pages are hidden"), std::string::npos);
    EXPECT_NE(heard.find("too weak"), std::string::npos);

    s.messages = 4;
    s.msSinceMessage = 500;
    s.lockSwapped = true;
    const std::string rx = pagerstatus::describe(s);
    EXPECT_NE(rx.find("Receiving pager messages (POCSAG at 1200 baud). 4 so far."), std::string::npos) << rx;
    EXPECT_NE(rx.find("other way round"), std::string::npos);
    EXPECT_LT(rx.size(), 200u) << "the shell cuts status text at 200 characters";
    EXPECT_LT(heard.size(), 260u);
}

TEST(PagerStatus, CarrierTracker) {
    pagerstatus::CarrierTracker t;
    for (int i = 0; i < 20; i++) EXPECT_FALSE(t.update(-70.0 + (i % 2) * 0.5)) << "a quiet channel";
    EXPECT_TRUE(t.update(-50.0)) << "a burst well above the floor";
    bool stillOn = true;
    for (int i = 0; i < 400 && stillOn; i++) stillOn = t.update(-50.0);
    EXPECT_FALSE(stillOn) << "a constant level becomes the floor in the end";
}
