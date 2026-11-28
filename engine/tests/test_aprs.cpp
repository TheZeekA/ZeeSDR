// SPDX-License-Identifier: GPL-3.0-or-later
// APRS decoder (engine/zeesdr_modules/aprs_decoder, Phase 4b Task 8). Two layers:
//  - the pure pieces (CRC, HDLC, AX.25, the APRS parser, the AFSK demodulator) on synthetic data from
//    support/aprs_encoder.h: reserved test callsigns only, frames built by the test, never a real recording;
//  - the module in the shared engine: the File source plays FM-modulated synthetic AFSK and the rows are read through
//    decoder protocol 1.
// Privacy: the module must never write decoded content anywhere but the table (checked by reading its sources and by
// recording every event the engine sends while a packet with a marker word is decoded).
#include "module_env.h"
#include "support/aprs_encoder.h"
#include "support/iq_wav.h"
#include <signal_path/signal_path.h>
#include <zeesdr/decoders/decoder_output.h>
#include <zeesdr/engine.h>
#include <zeesdr/settings/lint.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/view/vfo_registry.h>
#include <afsk.h>
#include <aprs_parse.h>
#include <ax25.h>
#include <hdlc.h>
#include <algorithm>
#include <fstream>
#include <functional>
#include <iterator>
#include <random>
#include <regex>
#include <set>

using namespace abitest;
using namespace std::chrono_literals;

namespace {

struct Heard {
    std::vector<aprs::Ax25Frame> frames;
    std::vector<aprs::AprsPacket> packets;
    aprs::HdlcStats stats;
};

Heard decode(const std::vector<float>& audio, size_t chunk = 1000) {
    Heard h;
    aprs::HdlcDecoder hdlc;
    hdlc.onFrame = [&](const uint8_t* f, size_t n) {
        aprs::Ax25Frame fr;
        if (!aprs::parseAx25(f, n, fr)) return;
        h.packets.push_back(aprs::parseAprs(fr));
        h.frames.push_back(std::move(fr));
    };
    aprs::AfskDemod demod([&](int b) { hdlc.bit(b); });
    for (size_t i = 0; i < audio.size(); i += chunk) demod.push(audio.data() + i, std::min(chunk, audio.size() - i));
    h.stats = hdlc.stats();
    return h;
}

aprs::Ax25Frame frameOf(const std::string& dst, const std::string& info, const std::string& src = "N0CALL") {
    aprs::Ax25Frame f;
    f.dst = dst;
    f.src = src;
    f.info = info;
    return f;
}

}  // namespace

TEST(Ax25, CrcCheckValue) {
    const std::string s = "123456789";
    EXPECT_EQ(aprs::crc16x25(reinterpret_cast<const uint8_t*>(s.data()), s.size()), 0x906E) << "the published CRC-16/X.25 check value";
    // the test encoder wrote its own CRC: both agree on a whole frame
    const auto f = aprstest::frameBytes("APRS", "N0CALL", {}, "!4903.50N/07201.75W-Test");
    EXPECT_EQ(aprs::crc16x25(f.data(), f.size() - 2), static_cast<uint16_t>(f[f.size() - 2] | (f.back() << 8)));
}

TEST(Ax25, ParsesAddressesAndRejectsTheRest) {
    const auto f = aprstest::frameBytes("APRS", "ZL0TST-7", { "WIDE1-1", "WIDE2-2" }, "!4903.50N/07201.75W-x", false);
    aprs::Ax25Frame fr;
    ASSERT_TRUE(aprs::parseAx25(f.data(), f.size(), fr));
    EXPECT_EQ(fr.dst, "APRS");
    EXPECT_EQ(fr.src, "ZL0TST-7");
    ASSERT_EQ(fr.digis.size(), 2u);
    EXPECT_EQ(fr.digis[0], "WIDE1-1");
    EXPECT_EQ(fr.digis[1], "WIDE2-2");
    EXPECT_EQ(fr.info, "!4903.50N/07201.75W-x");
    // nine digipeaters: more than AX.25 allows, dropped
    EXPECT_FALSE(aprs::parseAx25(aprstest::frameBytes("APRS", "N0CALL", std::vector<std::string>(9, "WIDE1-1"), "x", false).data(),
                                 aprstest::frameBytes("APRS", "N0CALL", std::vector<std::string>(9, "WIDE1-1"), "x", false).size(), fr));
    // a frame that ends inside the address block, one with another PID, one too short
    auto cut = aprstest::frameBytes("APRS", "N0CALL", { "WIDE1-1" }, "x", false);
    EXPECT_FALSE(aprs::parseAx25(cut.data(), 18, fr));
    auto pid = aprstest::frameBytes("APRS", "N0CALL", {}, "x", false);
    pid[15] = 0xCF;
    EXPECT_FALSE(aprs::parseAx25(pid.data(), pid.size(), fr));
    EXPECT_FALSE(aprs::parseAx25(pid.data(), 10, fr));
    // an unprintable callsign byte
    auto bad = aprstest::frameBytes("APRS", "N0CALL", {}, "x", false);
    bad[0] = 0x04;
    EXPECT_FALSE(aprs::parseAx25(bad.data(), bad.size(), fr));
}

TEST(Hdlc, UnstuffingAndFlags) {
    // an info field of 0xFF bytes needs a stuffed zero after every five 1s; one flag between two frames, none between others
    std::string info(40, '\xFF');
    std::vector<std::vector<uint8_t>> got;
    aprs::HdlcDecoder h;
    h.onFrame = [&](const uint8_t* f, size_t n) { got.emplace_back(f, f + n); };
    const auto fa = aprstest::frameBytes("APRS", "N0CALL", {}, info);
    const auto fb = aprstest::frameBytes("APRS", "ZL0TST", {}, "second");
    auto bits = aprstest::hdlcBits(fa, 3, 1);       // flags, frame A, one closing flag
    auto more = aprstest::hdlcBits(fb, 0, 3);       // frame B straight after that flag, then flags
    bits.insert(bits.end(), more.begin(), more.end());
    for (uint8_t b : bits) h.bit(b);
    ASSERT_EQ(got.size(), 2u);
    EXPECT_EQ(got[0].size(), fa.size() - 2) << "the CRC bytes are removed";
    EXPECT_EQ(std::string(got[0].end() - 40, got[0].end()), info) << "stuffing undone";
    EXPECT_EQ(std::string(got[1].end() - 6, got[1].end()), "second");
    EXPECT_EQ(h.stats().good, 2u);
    // a stuffed bit is never confused with a flag: the data itself contains 0x7E
    got.clear();
    const auto fc = aprstest::frameBytes("APRS", "N0CALL", {}, "\x7E\x7E\x7E~~~");
    for (uint8_t b : aprstest::hdlcBits(fc)) h.bit(b);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(std::string(got[0].end() - 6, got[0].end()), "\x7E\x7E\x7E~~~");
    // seven 1s abort the frame in progress
    got.clear();
    auto cutBits = aprstest::hdlcBits(fb, 3, 0);
    cutBits.resize(cutBits.size() - 30);
    for (int i = 0; i < 9; i++) cutBits.push_back(1);
    const uint64_t abortedBefore = h.stats().aborted;
    for (uint8_t b : cutBits) h.bit(b);
    for (int i = 0; i < 8; i++) h.bit(static_cast<int>((0x7E >> i) & 1));
    EXPECT_TRUE(got.empty());
    EXPECT_EQ(h.stats().aborted, abortedBefore + 1);
    // a flipped bit fails the CRC; too short and too long frames are counted, not delivered
    auto bad = aprstest::frameBytes("APRS", "N0CALL", {}, "payload");
    bad[16] ^= 1;
    got.clear();
    const uint64_t crcBefore = h.stats().badCrc;
    for (uint8_t b : aprstest::hdlcBits(bad)) h.bit(b);
    EXPECT_TRUE(got.empty());
    EXPECT_EQ(h.stats().badCrc, crcBefore + 1);
    const uint64_t shortBefore = h.stats().tooShort, longBefore = h.stats().tooLong;
    for (uint8_t b : aprstest::hdlcBits(std::vector<uint8_t>{ 1, 2, 3, 4, 5 })) h.bit(b);
    for (uint8_t b : aprstest::hdlcBits(aprstest::frameBytes("APRS", "N0CALL", {}, std::string(400, 'x')))) h.bit(b);
    EXPECT_TRUE(got.empty());
    EXPECT_EQ(h.stats().tooShort, shortBefore + 1);
    EXPECT_EQ(h.stats().tooLong, longBefore + 1);
}

TEST(Afsk, SyntheticPacketsDecode) {
    // three packets with a clock 200 ppm slow, exact and 200 ppm fast, silence between
    std::vector<float> audio;
    auto add = [&](const std::vector<float>& a) { audio.insert(audio.end(), a.begin(), a.end()); };
    add(aprstest::packet("APRS", "N0CALL", { "WIDE1-1" }, "!4903.50N/07201.75W-First", 200, 0.0, 1));
    add(aprstest::packet("APRS", "ZL0TST-9", {}, ":N0CALL   :Second{1", 0, 0.0, 2));
    add(aprstest::packet("APRS", "N0CALL", { "WIDE1-1", "WIDE2-1" }, ">Third", -200, 0.0, 3));
    const Heard h = decode(audio);
    ASSERT_EQ(h.frames.size(), 3u) << "crc failures " << h.stats.badCrc;
    EXPECT_EQ(h.frames[0].src, "N0CALL");
    EXPECT_EQ(h.frames[0].info, "!4903.50N/07201.75W-First");
    EXPECT_EQ(h.frames[1].src, "ZL0TST-9");
    EXPECT_EQ(h.frames[2].digis.size(), 2u);
    EXPECT_EQ(h.packets[1].type, "Message");
    EXPECT_EQ(h.packets[1].to, "N0CALL");
    EXPECT_EQ(h.packets[2].type, "Status");
}

// A transmitter that pre-emphasises (the high tone 4 times louder, or 4 times weaker) and a noisy channel still decode
TEST(Afsk, ToneLevelsAndNoise) {
    for (double gain : { 0.25, 1.0, 4.0 }) {
        const auto bits = aprstest::hdlcBits(aprstest::frameBytes("APRS", "N0CALL", {}, "!4903.50N/07201.75W-level"));
        const auto audio = aprstest::afsk(bits, 100, 0.2, gain, 100, 0.01, 7);
        const Heard h = decode(audio);
        EXPECT_EQ(h.frames.size(), 1u) << "space gain " << gain;
    }
}

TEST(Afsk, NoiseMakesNoPackets) {
    std::mt19937 rng(11);
    std::normal_distribution<float> g(0.f, 0.3f);
    std::vector<float> noise(24000 * 120);
    for (auto& s : noise) s = g(rng);
    const Heard h = decode(noise);
    EXPECT_TRUE(h.frames.empty());
    EXPECT_EQ(h.stats.good, 0u) << "the CRC rejects what the bit slicer makes of noise";
    // a plain 1200 Hz tone (a carrier with no data) makes no frame either
    std::vector<float> tone(24000 * 10);
    for (size_t i = 0; i < tone.size(); i++) tone[i] = 0.5f * std::sin(2 * 3.14159265 * 1200.0 * static_cast<double>(i) / 24000.0);
    EXPECT_TRUE(decode(tone).frames.empty());
}

TEST(Aprs, ParsesPositionMessageStatusMicE) {
    // plain position (the APRS101 chapter 8 example)
    auto p = aprs::parseAprs(frameOf("APRS", "!4903.50N/07201.75W-Test /A=001234"));
    EXPECT_EQ(p.type, "Position");
    EXPECT_EQ(p.position, "49.0583 N, 72.0292 W");
    EXPECT_EQ(p.text, "Test /A=001234");
    // southern and eastern hemisphere, with a timestamp
    p = aprs::parseAprs(frameOf("APRS", "@092345z3652.20S/17446.20E>ZL test"));
    EXPECT_EQ(p.type, "Position");
    EXPECT_EQ(p.position, "36.8700 S, 174.7700 E");
    EXPECT_EQ(p.text, "ZL test");
    // lost precision (spaces) still reads
    p = aprs::parseAprs(frameOf("APRS", "!49  .  N/072  .  W-"));
    EXPECT_EQ(p.type, "Position");
    EXPECT_EQ(p.position, "49.0000 N, 72.0000 W");
    // compressed position (the APRS101 chapter 9 example: 49 degrees 30 minutes north, 72 degrees 45 minutes west)
    p = aprs::parseAprs(frameOf("APRS", "=/5L!!<*e7>7P[ comment"));
    EXPECT_EQ(p.type, "Position");
    EXPECT_EQ(p.position, "49.5000 N, 72.7500 W");
    // a message with its number removed
    p = aprs::parseAprs(frameOf("APRS", ":ZL0TST   :Hello there{123"));
    EXPECT_EQ(p.type, "Message");
    EXPECT_EQ(p.to, "ZL0TST");
    EXPECT_EQ(p.text, "Hello there");
    EXPECT_TRUE(p.position.empty());
    // status
    p = aprs::parseAprs(frameOf("APRS", ">Net control"));
    EXPECT_EQ(p.type, "Status");
    EXPECT_EQ(p.text, "Net control");
    // object
    p = aprs::parseAprs(frameOf("APRS", ";LEADER   *092345z4903.50N/07201.75W>Walk"));
    EXPECT_EQ(p.type, "Object");
    EXPECT_EQ(p.position, "49.0583 N, 72.0292 W");
    EXPECT_EQ(p.text, "LEADER: Walk");
    // weather without a position and telemetry stay plain text
    EXPECT_EQ(aprs::parseAprs(frameOf("APRS", "_10090556c220s004g005t077")).type, "Weather");
    EXPECT_EQ(aprs::parseAprs(frameOf("APRS", "T#005,199,000,255,073,123,01101001")).type, "Telemetry");
    // Mic-E, built by hand from the chapter 10 rules: destination "S32UVT" = latitude 33 25.64 north (digits 3 3 2 5 6 4,
    // the fourth character 'U' says north, the fifth 'V' adds 100 to the longitude degrees, the sixth 'T' says west);
    // payload: longitude 112 degrees (12 + 28 = '('), 07 minutes (7 + 28 = '#'), 47 hundredths (47 + 28 = 'K')
    p = aprs::parseAprs(frameOf("S32UVT", std::string("`") + "(#K" + "   " + ">/ in the car"));
    EXPECT_EQ(p.type, "Mic-E");
    EXPECT_EQ(p.position, "33.4273 N, 112.1245 W");
    EXPECT_EQ(p.text, " in the car");
    // damaged input never throws and is shown as Other or dropped
    for (const char* bad : { "!49", "!4903.50X/07201.75W-", "!9903.50N/07201.75W-", "=/5L!!<*e", ":SHORT", ";x", "`short", "@12", "" }) {
        p = aprs::parseAprs(frameOf("APRS", bad));
        EXPECT_EQ(p.type, "Other") << bad;
    }
    p = aprs::parseAprs(frameOf("!!!!!!", "`(#K   >/"));  // a destination that is no Mic-E position
    EXPECT_EQ(p.type, "Other");
}

TEST(Aprs, BurstStaysBounded) {
    aprs::RowLimiter lim;  // 20 a second, a burst of 60
    int shown = 0;
    for (int i = 0; i < 1000; i++) shown += lim.allow(1000 + i);  // 1000 packets in one second
    EXPECT_LE(shown, 85);
    EXPECT_GE(shown, 60);
    EXPECT_EQ(lim.dropped(), static_cast<uint64_t>(1000 - shown));
    // after a quiet spell packets show again
    EXPECT_TRUE(lim.allow(20000));
}

TEST(Aprs, HostileTextCleaned) {
    std::string hostile = "Hi\x1b[31mRED\x1b[0m \xE2\x80\xAE" "desrever\xE2\x80\xAC bell\x07 nul";
    hostile += std::string(1, '\0') + "pad \xC3\x28 invalid";
    hostile += std::string(300, 'x');
    const std::string clean = zeesdr::decoders::cleanText(hostile, 1024);
    EXPECT_EQ(clean.find('\x1b'), std::string::npos);
    EXPECT_EQ(clean.find('\x07'), std::string::npos);
    EXPECT_EQ(clean.find('\0'), std::string::npos);
    EXPECT_EQ(clean.find("\xE2\x80\xAE"), std::string::npos) << "the bidi override is removed";
    EXPECT_NE(clean.find("desrever"), std::string::npos);
    EXPECT_NE(clean.find("\xEF\xBF\xBD"), std::string::npos) << "invalid UTF-8 becomes U+FFFD";
}

// ---- the module ----
namespace {

constexpr const char* kOwner = "APRS Decoder";
constexpr double kCenter = 144.575e6;
constexpr uint32_t kRate = 48000;

std::string u8p(const fs::path& p) {
    std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}
nlohmann::json tel() {
    std::string buf(1024, '\0');
    for (int i = 0; i < 10; i++) {
        size_t needed = 0;
        const zse_status s = zse_get_telemetry(kOwner, buf.data(), buf.size(), &needed);
        if (s == ZSE_OK) return nlohmann::json::parse(buf.c_str(), nullptr, false);
        if (s != ZSE_ERR_BUFFER_TOO_SMALL) break;
        buf.assign(needed + 64, '\0');
    }
    return nlohmann::json::object();
}
std::string telStr(const char* key) {
    auto t = tel();
    return t.contains(key) && t[key].is_string() ? t[key].get<std::string>() : std::string();
}
bool waitUntil(const std::function<bool()>& pred, std::chrono::milliseconds timeout = 15s) {
    const auto end = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < end) {
        if (pred()) return true;
        std::this_thread::sleep_for(20ms);
    }
    return pred();
}
nlohmann::json callJson(const char* method, const nlohmann::json& params) {
    std::string buf(1 << 20, '\0');
    size_t needed = 0;
    const std::string p = params.dump();
    const zse_status s = zse_call(kOwner, method, p.c_str(), buf.data(), buf.size(), &needed);
    return s == ZSE_OK ? nlohmann::json::parse(buf.c_str(), nullptr, false) : nlohmann::json();
}
nlohmann::json rows() { return callJson("rows", { { "view", "messages" }, { "sinceSeq", 0 }, { "max", 500 } }); }
std::optional<nlohmann::json> testHook() {
    std::string buf(512, '\0');
    size_t needed = 0;
    if (zse_call(kOwner, "_test", "{}", buf.data(), buf.size(), &needed) != ZSE_OK) return std::nullopt;
    return nlohmann::json::parse(buf.c_str());
}

struct AprsFixture {
    AprsFixture(const std::string& tag, const std::vector<std::complex<float>>& iq, bool enable = true) {
        const fs::path wav = moduletest::root() / (tag + "_144575000Hz.wav");
        zeesdr::test::writeIqWav(wav, iq, kRate, true);
        EXPECT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("source.File", "float32", "true"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("source.File", "path", nlohmann::json(u8p(wav)).dump().c_str()), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_start(), ZSE_OK) << zse_last_error();
        if (enable) on();
    }
    void on() {
        EXPECT_EQ(zse_enable_instance(kOwner, 1), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_tune_vfo(kOwner, kCenter), ZSE_OK) << zse_last_error();
    }
    ~AprsFixture() {
        zse_enable_instance(kOwner, 0);
        zse_stop();
    }
};

std::vector<float> twoPackets() {
    std::vector<float> a = aprstest::packet("APRS", "N0CALL", { "WIDE1-1" }, "!3652.20S/17446.20E>Marker SECRETWORD", 100, 0.02, 1);
    const auto b = aprstest::packet("APRS", "ZL0TST-9", {}, ":N0CALL   :Private SECRETWORD{7", -100, 0.02, 2);
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

}  // namespace

TEST(Aprs, DisabledCostsNothing) {
    REQUIRE_ENGINE();
    ASSERT_TRUE(zeesdr::settings().hasOwner(kOwner)) << "aprs_decoder.dll is not loaded from " << ZEESDR_TEST_MODULES_DIR;
    EXPECT_FALSE(zeesdr::vfos().get(kOwner).has_value()) << "no VFO while off";
    if (auto h = testHook()) {
        EXPECT_EQ((*h)["runningBlocks"], 0) << h->dump();
        EXPECT_EQ((*h)["threads"], 0);
    }
    nlohmann::json d = callJson("describe", nlohmann::json::object());
    EXPECT_EQ(d["protocol"], 1);
    EXPECT_EQ(d["views"][0]["id"], "messages");
    EXPECT_EQ(d["views"][0]["kind"], "table");
    EXPECT_EQ(d["views"][0]["sensitive"], true) << "APRS packets are sensitive: no Copy, Save or Export";
    EXPECT_EQ(telStr("state"), "off");
    {
        AprsFixture fx("aprs_on", std::vector<std::complex<float>>(kRate / 2, std::complex<float>(0.5f, 0)));
        auto v = zeesdr::vfos().get(kOwner);
        ASSERT_TRUE(v.has_value());
        EXPECT_EQ(v->bandwidthHz, 12500);
        EXPECT_TRUE(v->bandwidthLocked);
        EXPECT_FALSE(v->selectable) << "a decoder VFO is never selectable (ruling I3)";
        if (auto h = testHook()) {
            EXPECT_EQ((*h)["runningBlocks"], 2) << "discriminator + sink";
            EXPECT_EQ((*h)["threads"], 1) << "tick";
        }
        EXPECT_TRUE(waitUntil([] { return telStr("state") == "waiting"; }, 5s)) << tel().dump();
        const int64_t gen = rows()["generation"].get<int64_t>();
        ASSERT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK);
        EXPECT_FALSE(zeesdr::vfos().get(kOwner).has_value());
        EXPECT_EQ(telStr("state"), "off");
        EXPECT_GT(rows()["generation"].get<int64_t>(), gen) << "turning off clears the table";
        if (auto h = testHook()) {
            EXPECT_EQ((*h)["runningBlocks"], 0);
            EXPECT_EQ((*h)["threads"], 0);
        }
    }
}

// The whole path: FM audio on a carrier -> VFO -> discriminator -> AFSK -> HDLC -> AX.25 -> table; and the privacy rule:
// no event the engine sends carries the marker word
TEST(Aprs, ModuleDecodesPacketsAndNeverLogsThem) {
    REQUIRE_ENGINE();
    Recorder rec;
    AprsFixture fx("aprs_two", aprstest::fmModulate(twoPackets(), kRate, 0.0, 3000.0, 0.01));
    ASSERT_TRUE(waitUntil([] {
        auto r = rows();
        return r.is_object() && r["rows"].size() >= 2;
    }, 30s)) << rows().dump();
    auto r = rows();
    std::set<std::string> kinds;
    for (const auto& row : r["rows"]) {
        const auto& c = row["cells"];
        if (c[1] == "N0CALL") {
            EXPECT_EQ(c[2], "APRS");
            EXPECT_EQ(c[3], "Position");
            EXPECT_EQ(c[4], "36.8700 S, 174.7700 E");
            EXPECT_EQ(c[5], "Marker SECRETWORD");
        }
        else if (c[1] == "ZL0TST-9") {
            EXPECT_EQ(c[2], "N0CALL");
            EXPECT_EQ(c[3], "Message");
            EXPECT_EQ(c[5], "Private SECRETWORD");
        }
        else ADD_FAILURE() << "unexpected row " << row.dump();
        kinds.insert(c[3].get<std::string>());
    }
    EXPECT_EQ(kinds.size(), 2u);
    EXPECT_TRUE(waitUntil([] { return telStr("state") == "receiving"; }, 5s)) << tel().dump();
    auto act = callJson("rows", { { "view", "activity" }, { "sinceSeq", 0 } });
    int received = 0;
    for (const auto& ar : act["rows"]) {
        const std::string line = ar["cells"][0].get<std::string>();
        EXPECT_EQ(line.find("SECRETWORD"), std::string::npos) << "the activity log never carries content";
        received += line == "Packet received";
    }
    EXPECT_GE(received, 2);
    // no log line, telemetry or other event carries a callsign or the marker
    for (const auto& e : rec.snapshot()) {
        const std::string s = e.payload.dump();
        EXPECT_EQ(s.find("SECRETWORD"), std::string::npos) << e.type << " " << s;
        EXPECT_EQ(s.find("ZL0TST"), std::string::npos) << e.type << " " << s;
    }
    const auto t = tel().dump();
    EXPECT_EQ(t.find("SECRETWORD"), std::string::npos);
    EXPECT_EQ(t.find("N0CALL"), std::string::npos);
    // turning it off removes every row
    ASSERT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK);
    EXPECT_TRUE(rows()["rows"].empty());
}

// Hostile text from the air arrives in the table cleaned: no ANSI escape, no bidi override, no control byte
TEST(Aprs, ModuleCleansHostileComment) {
    REQUIRE_ENGINE();
    const std::string info = std::string("!4903.50N/07201.75W-") + "A\x1b[31mB\x1b[0m\xE2\x80\xAE" + "C\x07" + "D\xC3\x28" + "E";
    AprsFixture fx("aprs_evil", aprstest::fmModulate(aprstest::packet("APRS", "N0CALL", {}, info, 0, 0.02, 4), kRate, 0.0, 3000.0, 0.01));
    ASSERT_TRUE(waitUntil([] {
        auto r = rows();
        return r.is_object() && !r["rows"].empty();
    }, 30s)) << rows().dump();
    const std::string text = rows()["rows"][0]["cells"][5].get<std::string>();
    EXPECT_EQ(text.find('\x1b'), std::string::npos) << text;
    EXPECT_EQ(text.find('\x07'), std::string::npos);
    EXPECT_EQ(text.find("\xE2\x80\xAE"), std::string::npos);
    EXPECT_NE(text.find("ABCD"), std::string::npos) << "the readable letters stay: " << text;
}

TEST(Aprs, ModuleNoiseMakesNoPackets) {
    REQUIRE_ENGINE();
    std::vector<std::complex<float>> iq(kRate * 3);
    std::mt19937 rng(5);
    std::normal_distribution<float> g(0.f, 0.2f);
    for (auto& s : iq) s = { g(rng), g(rng) };
    AprsFixture fx("aprs_noise", iq);
    std::this_thread::sleep_for(6s);
    EXPECT_TRUE(rows()["rows"].empty()) << rows().dump();
    EXPECT_EQ(telStr("state"), "waiting");
}

// Turning the decoder on and off while the recording plays never deadlocks. Run it with --repeat until-fail:20.
TEST(Aprs, ToggleWhileStreamingNoDeadlock) {
    REQUIRE_ENGINE();
    AprsFixture fx("aprs_toggle", aprstest::fmModulate(twoPackets(), kRate, 0.0, 3000.0, 0.05), false);
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 20; i++) {
        ASSERT_EQ(zse_enable_instance(kOwner, 1), ZSE_OK);
        std::this_thread::sleep_for(std::chrono::milliseconds(20 + (i % 7) * 30));
        ASSERT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK);
    }
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 60s);
    EXPECT_FALSE(zeesdr::vfos().get(kOwner).has_value());
    EXPECT_EQ(telStr("state"), "off");
}

// The instance is deleted and created again while it decodes (the hard rule: join, unregister, cancel tasks)
TEST(Aprs, DeleteWhilePostingHardRule) {
    REQUIRE_ENGINE();
    {
        AprsFixture fx("aprs_delete", aprstest::fmModulate(twoPackets(), kRate, 0.0, 3000.0, 0.02));
        for (int i = 0; i < 5; i++) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20 * i));
            ASSERT_EQ(zse_delete_instance(kOwner), ZSE_OK) << zse_last_error();
            EXPECT_FALSE(zeesdr::vfos().get(kOwner).has_value());
            ASSERT_EQ(zse_create_instance("aprs_decoder", kOwner), ZSE_OK) << zse_last_error();
            fx.on();
        }
    }
    ASSERT_TRUE(zeesdr::settings().hasOwner(kOwner));
}

TEST(Lint, AprsOwnerClean) {
    REQUIRE_ENGINE();
    const auto descs = zeesdr::settings().descriptors(kOwner);
    ASSERT_FALSE(descs.empty());
    for (const auto& e : zeesdr::lintOwner(kOwner, descs)) ADD_FAILURE() << e.key << ": " << e.message;
    for (const auto& d : descs) EXPECT_EQ(d.tier, zeesdr::Tier::Advanced) << d.key;
}

// Privacy: a future flog of decoded content must fail a test. The APRS sources may not write text out at all.
TEST(Aprs, SourcesNeverLog) {
    const fs::path src = fs::path(ZEESDR_TEST_DATA_DIR) / ".." / "engine" / "zeesdr_modules" / "aprs_decoder" / "src";
    int files = 0;
    for (const auto& e : fs::recursive_directory_iterator(src)) {
        const auto ext = e.path().extension();
        if (!e.is_regular_file() || (ext != ".cpp" && ext != ".h")) continue;
        std::ifstream f(e.path(), std::ios::binary);
        ASSERT_TRUE(f.good()) << e.path();
        const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        // comments and string literals are not code
        std::string code;
        for (size_t i = 0; i < text.size();) {
            const char ch = text[i];
            if (ch == '"' || ch == '\'') {
                size_t j = i + 1;
                while (j < text.size() && text[j] != ch && text[j] != '\n') j += text[j] == '\\' ? 2 : 1;
                code += ch;
                code += ch;
                i = std::min(j + 1, text.size());
            }
            else if (text.compare(i, 2, "//") == 0) {
                const size_t nl = text.find('\n', i);
                i = nl == std::string::npos ? text.size() : nl;
            }
            else if (text.compare(i, 2, "/*") == 0) {
                const size_t end = text.find("*/", i + 2);
                i = end == std::string::npos ? text.size() : end + 2;
            }
            else {
                code += ch;
                i++;
            }
        }
        files++;
        static const std::regex kOutput(
            R"(\bprintf\s*\(|snprintf\s*\(\s*stdout|fprintf\s*\(\s*std(out|err)|\bputs\s*\(|\bfwrite\s*\(|std::cout|std::cerr|std::clog|OutputDebugString|flog::|\.log\s*\(\s*[a-z]+\.)");
        std::smatch hit;
        EXPECT_FALSE(std::regex_search(code, hit, kOutput)) << e.path().filename().string() << " writes text out (" << hit.str()
                                                             << "): decoded content must never be logged";
    }
    EXPECT_GE(files, 5) << "main.cpp, afsk.h, hdlc.h, ax25.h, aprs_parse.h";
}

namespace {
// The audio resampled by `ratio` (> 1 stretches it): baud rate and both tones move together, as a transmitter or a
// receiver whose clock or deviation is off by a few percent does.
std::vector<float> stretched(const std::vector<float>& a, double ratio) {
    std::vector<float> b;
    b.reserve(static_cast<size_t>(static_cast<double>(a.size()) * ratio) + 2);
    for (double pos = 0; pos + 1 < static_cast<double>(a.size()); pos += 1.0 / ratio) {
        const size_t i = static_cast<size_t>(pos);
        const double f = pos - static_cast<double>(i);
        b.push_back(static_cast<float>(a[i] * (1 - f) + a[i + 1] * f));
    }
    return b;
}
}  // namespace

// A busy channel: 40 different packets, each from a transmitter with its own clock error (up to +-1000 ppm, a cheap
// crystal) over noise at about 12 dB below the tone. The decoder must get nearly all of them and never invent one.
TEST(Afsk, ManyPacketsOverANoisyChannelMostDecode) {
    std::mt19937 rng(2026);
    std::uniform_real_distribution<double> ppm(-1000.0, 1000.0);
    int heard = 0, wrong = 0;
    constexpr int kPackets = 40;
    for (int i = 0; i < kPackets; i++) {
        const std::string info = "!4903.50N/07201.75W-Test packet " + std::to_string(i);
        const auto audio = aprstest::packet("APRS", "ZL0TST-" + std::to_string(1 + i % 9), i % 3 ? std::vector<std::string>{ "WIDE1-1" } : std::vector<std::string>{},
                                            info, ppm(rng), 0.09, 100 + static_cast<unsigned>(i));
        const Heard h = decode(audio);
        for (const auto& f : h.frames) (f.info == info ? heard : wrong)++;
    }
    EXPECT_GE(heard, 38) << "packets decoded out of " << kPackets;
    EXPECT_EQ(wrong, 0) << "the CRC lets no corrupted packet through";
}

// Tones and baud rate off together by up to 2 % (a receiver or transmitter with the wrong deviation). A skew of 3 % is
// beyond what the demodulator follows today (measured: 0.97 and 1.03 give nothing), so it is not claimed here.
TEST(Afsk, TonesAndBaudRateAFewPercentOffStillDecode) {
    const std::string info = "!4903.50N/07201.75W-skew";
    for (double ratio : { 0.98, 0.99, 1.01, 1.02 }) {
        const auto base = aprstest::packet("APRS", "N0CALL", { "WIDE1-1" }, info, 0, 0.0, 5);
        const Heard h = decode(stretched(base, ratio));
        EXPECT_EQ(h.frames.size(), 1u) << "stretch " << ratio;
    }
}

// Packets with the shortest preamble and gap an AX.25 sender may use (one flag, a few ms of silence), one straight after
// the other: both decode.
TEST(Afsk, BackToBackPacketsWithShortPreambles) {
    std::vector<float> audio;
    for (int i = 0; i < 4; i++) {
        const std::string info = ">back to back " + std::to_string(i);
        const auto a = aprstest::afsk(aprstest::hdlcBits(aprstest::frameBytes("APRS", "ZL0TST", {}, info), 4, 1), 0, 0.5, 1.0, 5, 0.0, 1);
        audio.insert(audio.end(), a.begin(), a.end());
    }
    const Heard h = decode(audio);
    ASSERT_EQ(h.frames.size(), 4u) << "bad CRC " << h.stats.badCrc;
    for (size_t i = 0; i < 4; i++) EXPECT_EQ(h.frames[i].info, ">back to back " + std::to_string(i));
}