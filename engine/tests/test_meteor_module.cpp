// SPDX-License-Identifier: GPL-3.0-or-later
// Meteor decoder module (engine/sdrpp/decoder_modules/meteor_demodulator, Phase 4b Task 3) against the shared module
// engine. The File source plays synthetic LRPT baseband made by support/meteor_iq.h from the test encoder
// (support/lrpt_encoder.h): a small picture, convolutionally coded, QPSK modulated at 72 ksym/s with a carrier offset
// and noise. The File source does not pace playback, so the recording loops; tests look at what was decoded, never at
// how often. Every picture is synthetic. Every test turns the decoder off and stops the source when it ends.
#include "module_env.h"
#include "support/iq_wav.h"
#include "support/lrpt_encoder.h"
#include "support/meteor_iq.h"
#include <signal_path/signal_path.h>
#include <zeesdr/engine.h>
#include <zeesdr/settings/lint.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/view/vfo_registry.h>
#include <algorithm>
#include <functional>

using namespace abitest;
using namespace std::chrono_literals;

namespace {

constexpr const char* kOwner = "Meteor Decoder";
constexpr double kCenter = 137.9e6;
constexpr uint32_t kRate = 300000;  // the VFO (150 kHz) must sit inside the band, which is the sample rate wide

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
        std::this_thread::sleep_for(50ms);
    }
    return pred();
}

nlohmann::json callJson(const char* method, const nlohmann::json& params, zse_status* st = nullptr) {
    std::string buf(1 << 21, '\0');
    size_t needed = 0;
    const std::string p = params.dump();
    const zse_status s = zse_call(kOwner, method, p.c_str(), buf.data(), buf.size(), &needed);
    if (st) *st = s;
    return s == ZSE_OK ? nlohmann::json::parse(buf.c_str(), nullptr, false) : nlohmann::json();
}

std::vector<uint8_t> unbase64(const std::string& s) {
    static const std::string tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::vector<uint8_t> out;
    uint32_t acc = 0;
    int bits = 0;
    for (char c : s) {
        const auto p = tbl.find(c);
        if (p == std::string::npos) continue;
        acc = (acc << 6) | static_cast<uint32_t>(p);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<uint8_t>((acc >> bits) & 0xFF));
        }
    }
    return out;
}

struct Picture {
    int64_t generation = 0;
    int height = 0;
    std::vector<uint8_t> px;  // height x 1568
};
Picture fetch(const char* view) {
    Picture p;
    for (int from = 0;;) {
        nlohmann::json r = callJson("image", { { "view", view }, { "fromRow", from }, { "maxRows", 64 } });
        if (!r.is_object() || !r.contains("height")) break;
        p.generation = r["generation"].get<int64_t>();
        p.height = r["height"].get<int>();
        const int n = r["rowCount"].get<int>();
        if (n <= 0) break;
        const auto d = unbase64(r["data"].get<std::string>());
        p.px.insert(p.px.end(), d.begin(), d.end());
        from += n;
        if (from >= p.height) break;
    }
    return p;
}

std::optional<nlohmann::json> testHook(const nlohmann::json& params = nlohmann::json::object()) {
    std::string buf(1024, '\0');
    size_t needed = 0;
    const std::string p = params.dump();
    if (zse_call(kOwner, "_test", p.c_str(), buf.data(), buf.size(), &needed) != ZSE_OK) return std::nullopt;
    return nlohmann::json::parse(buf.c_str());
}

// ---- the synthetic pass ----
constexpr int kLines = 10;  // 80 rows
int level(int channel, int line, int column) { return 20 + 4 * line + 8 * column + 25 * channel; }  // at most 20 + 36 + 104 + 50

std::vector<lrpttest::Pkt> pictureLines(int lines, int qf = 90) {
    std::vector<lrpttest::Pkt> out;
    for (int line = 0; line < lines; line++) {
        for (int s = 0; s < 3; s++)
            for (int m = 0; m < 14; m++) {
                uint8_t px[lrpt::kStripPixels];
                std::fill(px, px + lrpt::kStripPixels, static_cast<uint8_t>(level(s, line, m)));
                lrpttest::Pkt p;
                p.apid = static_cast<uint16_t>(64 + s);
                p.seq = static_cast<uint16_t>((43u * line + 14u * s + m) & 0x3FFF);
                p.data = lrpttest::encodeStripData(px, m, qf);
                out.push_back(std::move(p));
            }
        lrpttest::Pkt tlm;
        tlm.apid = 70;
        tlm.seq = static_cast<uint16_t>((43u * line + 42) & 0x3FFF);
        tlm.data.assign(20, 0);
        out.push_back(std::move(tlm));
    }
    return out;
}

std::vector<std::complex<float>> passIq(bool oqpsk = false, double noise = 0.05) {
    const auto frames = lrpttest::makeVcdus(pictureLines(kLines), 1000);
    lrpttest::Channel ch;
    ch.noise = 0;  // hard +-100: the noise is added at baseband below
    ch.leadSyms = 6000;
    ch.tailSyms = 2000;
    ch.seed = 5;
    return zeesdr::test::lrptQpskIq(lrpttest::encodeCadus(frames, ch), 72000.0, kRate, 1500.0, noise, 11, oqpsk);
}

struct MeteorFixture {
    explicit MeteorFixture(const std::string& tag, const std::vector<std::complex<float>>& iq, bool enable = true) {
        const fs::path wav = moduletest::root() / (tag + "_137900000Hz.wav");
        zeesdr::test::writeIqWav(wav, iq, kRate, true);
        EXPECT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("source.File", "float32", "true"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("source.File", "path", nlohmann::json(u8p(wav)).dump().c_str()), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value(kOwner, "modulation", "\"qpsk\""), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value(kOwner, "symbolRate", "\"72000\""), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_start(), ZSE_OK) << zse_last_error();
        if (enable) on();
    }
    void on() {
        EXPECT_EQ(zse_enable_instance(kOwner, 1), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_tune_vfo(kOwner, kCenter), ZSE_OK) << zse_last_error();
    }
    ~MeteorFixture() {
        zse_enable_instance(kOwner, 0);
        zse_stop();
        zse_set_value(kOwner, "modulation", "\"auto\"");
    }
};

// The decoded picture must be a run of consecutive synthetic lines (the first one may be a later line than 0 if the
// demodulator was still settling at the start): returns the line number of row 0, or -1.
std::string g_why;
int checkPicture(const Picture& p, int channel, int minLines) {
    g_why.clear();
    if (p.height < minLines * 8 || p.px.size() < static_cast<size_t>(p.height) * lrpt::kImageWidth) return -1;
    const int first = (p.px[4 * lrpt::kImageWidth + 10] - level(channel, 0, 0) + 2) / 4;  // level(c, line, 0) = 20 + 25c + 4 line
    if (first < 0 || first > kLines) {
        g_why = "row 0 looks like line " + std::to_string(first);
        return -1;
    }
    int checked = 0;
    for (int line = 0; line < p.height / 8; line++) {
        if (first + line >= kLines) break;
        for (int col = 0; col < 14; col++) {
            const int v = p.px[(line * 8 + 4) * lrpt::kImageWidth + col * 112 + 50];
            if (std::abs(v - level(channel, first + line, col)) > 3) {
                g_why = "first line " + std::to_string(first) + ", picture line " + std::to_string(line) + " column " + std::to_string(col) + " has " + std::to_string(v) + ", expected " + std::to_string(level(channel, first + line, col));
                return -1;
            }
        }
        checked++;
    }
    return checked >= minLines ? first : -1;
}

}  // namespace

TEST(Meteor, DisabledCostsNothing) {
    REQUIRE_ENGINE();
    ASSERT_TRUE(zeesdr::settings().hasOwner(kOwner)) << "meteor_demodulator.dll is not loaded from " << ZEESDR_TEST_MODULES_DIR;
    EXPECT_FALSE(zeesdr::vfos().get(kOwner).has_value()) << "no VFO while off";
    if (auto h = testHook()) EXPECT_EQ((*h)["runningBlocks"], 0) << h->dump();
    if (auto h = testHook()) EXPECT_EQ((*h)["threads"], 0);
    nlohmann::json d = callJson("describe", nlohmann::json::object());
    EXPECT_EQ(d["protocol"], 1);
    ASSERT_GE(d["views"].size(), 7u);
    EXPECT_EQ(d["views"][0]["id"], "ch1");
    EXPECT_EQ(d["views"][0]["kind"], "image");
    EXPECT_EQ(d["views"][0]["width"], 1568);
    EXPECT_EQ(d["views"][0]["format"], "gray8");
    EXPECT_EQ(d["views"][5]["id"], "ch6");
    EXPECT_EQ(d["views"][6]["id"], "activity");
    EXPECT_EQ(telStr("state"), "off");
    {
        MeteorFixture fx("mt_on", std::vector<std::complex<float>>(kRate / 2));
        auto v = zeesdr::vfos().get(kOwner);
        ASSERT_TRUE(v.has_value());
        EXPECT_EQ(v->bandwidthHz, 150000);
        EXPECT_TRUE(v->bandwidthLocked);
        EXPECT_FALSE(v->selectable) << "a decoder VFO is never selectable (ruling I3)";
        if (auto h = testHook()) {
            EXPECT_EQ((*h)["runningBlocks"], 2) << "demodulator + sink";
            EXPECT_EQ((*h)["threads"], 1) << "tick";
        }
        EXPECT_TRUE(waitUntil([] { return telStr("state") == "waiting"; }, 5s)) << tel().dump();
        ASSERT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK);
        EXPECT_FALSE(zeesdr::vfos().get(kOwner).has_value());
        EXPECT_EQ(telStr("state"), "off");
        if (auto h = testHook()) {
            EXPECT_EQ((*h)["runningBlocks"], 0);
            EXPECT_EQ((*h)["threads"], 0);
        }
    }
}

// The whole path: synthetic LRPT baseband -> upstream demodulator -> link layer -> packets -> picture views.
TEST(Meteor, SyntheticPassDecodesPicture) {
    REQUIRE_ENGINE();
    MeteorFixture fx("mt_pass", passIq());
    ASSERT_TRUE(waitUntil([] { return telStr("state") == "receiving" || fetch("ch1").height >= 8 * 8; }, 90s)) << tel().dump();
    ASSERT_TRUE(waitUntil([] { return fetch("ch3").height >= 7 * 8; }, 60s)) << tel().dump();
    for (int c = 0; c < 3; c++) {
        const Picture p = fetch(("ch" + std::to_string(c + 1)).c_str());
        EXPECT_GE(checkPicture(p, c, 6), 0) << "channel " << c + 1 << " height " << p.height << ": " << g_why;
    }
    const Picture quiet = fetch("ch4");
    EXPECT_EQ(quiet.height, 0) << "channels that never arrived stay empty";
    EXPECT_TRUE(waitUntil([] { return tel().value("channels", std::string()) == "1, 2, 3"; }, 10s)) << tel().dump();
    auto act = callJson("rows", { { "view", "activity" }, { "sinceSeq", 0 } });
    bool locked = false;
    for (const auto& r : act["rows"]) locked |= r["cells"][0].get<std::string>() == "Locked on the satellite signal";
    EXPECT_TRUE(locked) << act.dump();
}

TEST(Meteor, NoiseOnlyNoPicture) {
    REQUIRE_ENGINE();
    // 4 s of noise, looped for several seconds
    std::vector<std::complex<float>> iq(kRate * 4);
    std::mt19937 rng(3);
    std::normal_distribution<float> g(0.f, 0.1f);
    for (auto& s : iq) s = { g(rng), g(rng) };
    MeteorFixture fx("mt_noise", iq);
    std::this_thread::sleep_for(8s);
    for (int c = 1; c <= 6; c++) EXPECT_EQ(fetch(("ch" + std::to_string(c)).c_str()).height, 0) << c;
    EXPECT_EQ(telStr("state"), "waiting");
    if (auto h = testHook()) EXPECT_EQ((*h)["framesGood"], 0);
}

// After turn-off the rows stay readable (the shell saves them first); the next turn-on starts a new picture.
TEST(Meteor, DisableSavesNothingButKeepsRowsReadable) {
    REQUIRE_ENGINE();
    MeteorFixture fx("mt_keep", passIq());
    ASSERT_TRUE(waitUntil([] { return fetch("ch1").height >= 6 * 8; }, 120s)) << tel().dump();
    ASSERT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK);
    const Picture after = fetch("ch1");
    EXPECT_GE(after.height, 6 * 8) << "rows survive turn-off";
    EXPECT_EQ(telStr("state"), "off");
    ASSERT_EQ(zse_enable_instance(kOwner, 1), ZSE_OK);
    const Picture again = fetch("ch1");
    EXPECT_GT(again.generation, after.generation) << "turn-on starts a new picture";
    EXPECT_LT(again.height, after.height);
}

// A picture that reaches the decoder's row cap ends and a new one starts on every channel
TEST(Meteor, CapStartsNewPicture) {
    REQUIRE_ENGINE();
    MeteorFixture fx("mt_cap", passIq(), false);
    if (!testHook({ { "maxRows", 32 } })) GTEST_SKIP() << "the _test method exists only in Debug builds";
    fx.on();
    const int64_t gen0 = fetch("ch1").generation;
    ASSERT_TRUE(waitUntil([&] { return fetch("ch1").generation > gen0 && fetch("ch2").generation > gen0; }, 120s)) << tel().dump();
    const Picture p = fetch("ch1");
    EXPECT_LE(p.height, 32);
}

// Turning the decoder on and off while the recording plays never deadlocks. Run it with --repeat until-fail:20.
TEST(Meteor, ToggleWhileStreamingNoDeadlock) {
    REQUIRE_ENGINE();
    MeteorFixture fx("mt_toggle", passIq(false, 0.2), false);
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 20; i++) {
        ASSERT_EQ(zse_enable_instance(kOwner, 1), ZSE_OK);
        if (i % 4 == 0) ASSERT_EQ(zse_set_value(kOwner, "symbolRate", i % 8 ? "\"72000\"" : "\"80000\""), ZSE_OK);
        std::this_thread::sleep_for(std::chrono::milliseconds(20 + (i % 7) * 30));
        ASSERT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK);
    }
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 60s);
    EXPECT_FALSE(zeesdr::vfos().get(kOwner).has_value());
    EXPECT_EQ(telStr("state"), "off");
    zse_set_value(kOwner, "symbolRate", "\"72000\"");
}

TEST(Lint, MeteorOwnerClean) {
    REQUIRE_ENGINE();
    const auto descs = zeesdr::settings().descriptors(kOwner);
    ASSERT_FALSE(descs.empty());
    for (const auto& e : zeesdr::lintOwner(kOwner, descs)) ADD_FAILURE() << e.key << ": " << e.message;
    for (const auto& d : descs) EXPECT_EQ(d.tier, zeesdr::Tier::Advanced) << d.key;
}

// 80 000 symbols/s is the interleaved layout, which is not decoded: the status says so instead of waiting silently
TEST(Meteor, EightyThousandSaysNotDecoded) {
    REQUIRE_ENGINE();
    MeteorFixture fx("mt_80k", std::vector<std::complex<float>>(kRate / 2), false);
    ASSERT_EQ(zse_set_value(kOwner, "symbolRate", "\"80000\""), ZSE_OK) << zse_last_error();
    fx.on();
    EXPECT_TRUE(waitUntil([] { return telStr("status").find("80 000") != std::string::npos; }, 5s)) << tel().dump();
    ASSERT_EQ(zse_set_value(kOwner, "symbolRate", "\"72000\""), ZSE_OK);
    EXPECT_TRUE(waitUntil([] { return telStr("status").find("80 000") == std::string::npos && telStr("state") == "waiting"; }, 5s)) << tel().dump();
}
