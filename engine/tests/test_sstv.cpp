// SPDX-License-Identifier: GPL-3.0-or-later
// Analogue SSTV decoder (engine/zeesdr_modules/sstv_decoder, Phase 4b Task 5). Two layers:
//  - the pure decoder (sstv_dsp.h) on synthetic audio from support/sstv_encoder.h: VIS detection, the five modes
//    round-tripped from a synthetic test card, noise, bad headers, a lost signal;
//  - the module in the shared engine: the File source plays FM-modulated synthetic audio (with a carrier offset for the
//    Doppler test) and the picture is read through decoder protocol 1.
// The encoder writes the mode tables itself (not from modes.h), and every picture is a generated test card. The File
// source does not pace playback, so the recording loops; tests look at what was decoded, never at how often.
#include "module_env.h"
#include "support/iq_wav.h"
#include "support/sstv_encoder.h"
#include <signal_path/signal_path.h>
#include <zeesdr/engine.h>
#include <zeesdr/settings/lint.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/view/vfo_registry.h>
#include <sstv_dsp.h>
#include <algorithm>
#include <functional>
#include <random>

using namespace abitest;
using namespace std::chrono_literals;

namespace {

struct Result {
    std::vector<std::string> started;
    std::vector<uint8_t> rgb;  // rows x 640 x 3
    int rows = 0;
    int unsupported = 0;
    std::vector<std::pair<int, bool>> ended;
};

Result decode(const std::vector<float>& audio, size_t chunk = 4096) {
    Result r;
    sstv::Callbacks cb;
    cb.pictureStarted = [&](const sstv::Mode& m) { r.started.push_back(m.name); };
    cb.rows = [&](const uint8_t* p, int n) {
        r.rgb.insert(r.rgb.end(), p, p + static_cast<size_t>(n) * sstv::kOutWidth * 3);
        r.rows += n;
    };
    cb.pictureEnded = [&](int lines, bool complete) { r.ended.push_back({ lines, complete }); };
    cb.unsupportedVis = [&] { r.unsupported++; };
    sstv::Decoder d(cb);
    for (size_t i = 0; i < audio.size(); i += chunk) d.push(audio.data() + i, std::min(chunk, audio.size() - i));
    return r;
}

// Mean absolute error of the decoded picture against the test card over its interior (rows in the middle of a band,
// columns away from the edges). `scale` is 2 for the 320-wide modes, which the decoder doubles in both directions.
// Returns the worst channel's mean error, or 1000 when too few rows came out.
double cardError(const Result& r, const sstvtest::Img& card, int scale, int firstRow, int lastRow) {
    double err[3] = { 0, 0, 0 };
    int n = 0;
    for (int y = firstRow; y < lastRow && y < card.h; y++) {
        if (y % 16 < 4 || y % 16 > 11) continue;
        const int oy = y * scale;
        if (oy >= r.rows) return 1000;
        for (int x = 10; x < card.w - 10; x += 3) {
            const uint8_t* want = card.px(x, y);
            const uint8_t* got = &r.rgb[(static_cast<size_t>(oy) * sstv::kOutWidth + static_cast<size_t>(x) * scale) * 3];
            for (int k = 0; k < 3; k++) err[k] += std::abs(static_cast<int>(want[k]) - static_cast<int>(got[k]));
            n++;
        }
    }
    if (n == 0) return 1000;
    return std::max({ err[0], err[1], err[2] }) / n;
}

}  // namespace

TEST(Sstv, VisDetectedAllModes) {
    const sstvtest::Img c320 = sstvtest::testCard(320, 256), c640 = sstvtest::testCard(640, 496);
    struct Case { std::vector<float> audio; const char* name; };
    // two lines of each: the header is what is checked here
    const Case cases[] = { { sstvtest::robot36(c320, 2), "Robot 36" },   { sstvtest::martinM1(c320, 2), "Martin M1" },
                           { sstvtest::scottieS1(c320, 2), "Scottie S1" }, { sstvtest::pd120(c640, 2), "PD120" },
                           { sstvtest::pd180(c640, 2), "PD180" } };
    for (const Case& c : cases) {
        const Result r = decode(c.audio);
        ASSERT_EQ(r.started.size(), 1u) << c.name;
        EXPECT_EQ(r.started[0], c.name);
    }
}

TEST(Sstv, Pd120RoundTrip) {  // about 2 minutes of audio; pure code, a few seconds
    const sstvtest::Img card = sstvtest::testCard(640, 496);
    const Result r = decode(sstvtest::pd120(card, 496));
    ASSERT_EQ(r.started.size(), 1u);
    EXPECT_EQ(r.started[0], "PD120");
    ASSERT_EQ(r.rows, 496);
    ASSERT_EQ(r.ended.size(), 1u);
    EXPECT_EQ(r.ended[0].first, 496);
    EXPECT_TRUE(r.ended[0].second) << "a complete picture";
    EXPECT_LT(cardError(r, card, 1, 0, 496), 6.0);
}

TEST(Sstv, Pd180RoundTrip) {
    const sstvtest::Img card = sstvtest::testCard(640, 496);
    const Result r = decode(sstvtest::pd180(card, 96));  // a part of the picture: the timing is what differs from PD120
    ASSERT_EQ(r.started.size(), 1u);
    EXPECT_EQ(r.started[0], "PD180");
    ASSERT_GE(r.rows, 90);
    EXPECT_LT(cardError(r, card, 1, 0, 90), 6.0);
}

TEST(Sstv, Robot36RoundTrip) {
    const sstvtest::Img card = sstvtest::testCard(320, 240);
    const Result r = decode(sstvtest::robot36(card, 240));
    ASSERT_EQ(r.started.size(), 1u);
    EXPECT_EQ(r.started[0], "Robot 36");
    ASSERT_EQ(r.rows, 480) << "240 lines, doubled";
    EXPECT_TRUE(r.ended.size() == 1 && r.ended[0].second);
    EXPECT_LT(cardError(r, card, 2, 0, 240), 8.0);
}

TEST(Sstv, MartinM1AndScottieS1RoundTrip) {
    const sstvtest::Img card = sstvtest::testCard(320, 256);
    {
        const Result r = decode(sstvtest::martinM1(card, 256));
        ASSERT_EQ(r.started.size(), 1u);
        EXPECT_EQ(r.started[0], "Martin M1");
        ASSERT_EQ(r.rows, 512);
        EXPECT_TRUE(r.ended.size() == 1 && r.ended[0].second);
        EXPECT_LT(cardError(r, card, 2, 0, 256), 6.0) << "Martin M1";
    }
    {
        const Result r = decode(sstvtest::scottieS1(card, 256));
        ASSERT_EQ(r.started.size(), 1u);
        EXPECT_EQ(r.started[0], "Scottie S1");
        ASSERT_EQ(r.rows, 512);
        EXPECT_TRUE(r.ended.size() == 1 && r.ended[0].second);
        EXPECT_LT(cardError(r, card, 2, 0, 256), 6.0) << "Scottie S1";
    }
}

// A sample clock that is 150 ppm off (a cheap sound card or RTL-SDR) slants nothing: each line is placed by its own sync
TEST(Sstv, ClockErrorFollowedByLineSync) {
    const sstvtest::Img card = sstvtest::testCard(320, 240);
    std::vector<float> a = sstvtest::robot36(card, 240), b;
    const double ratio = 1.0 - 150e-6;  // the receiver's clock runs fast: it sees fewer samples per second of signal
    b.reserve(a.size());
    for (double pos = 0; pos + 1 < static_cast<double>(a.size()); pos += ratio) {
        const size_t i = static_cast<size_t>(pos);
        const double f = pos - static_cast<double>(i);
        b.push_back(static_cast<float>(a[i] * (1 - f) + a[i + 1] * f));
    }
    const Result r = decode(b);
    ASSERT_EQ(r.started.size(), 1u);
    ASSERT_EQ(r.rows, 480);
    EXPECT_LT(cardError(r, card, 2, 0, 240), 10.0);
}

TEST(Sstv, NoiseMakesNoPicture) {
    std::mt19937 rng(7);
    std::normal_distribution<float> g(0.f, 0.3f);
    std::vector<float> noise(12000 * 120);
    for (auto& s : noise) s = g(rng);
    const Result r = decode(noise);
    EXPECT_TRUE(r.started.empty());
    EXPECT_EQ(r.rows, 0);
    EXPECT_EQ(r.unsupported, 0);
    // a steady 1900 Hz tone (a leader with nothing after it) is no picture either
    std::vector<float> tone(12000 * 20);
    for (size_t i = 0; i < tone.size(); i++) tone[i] = 0.5f * std::sin(2 * 3.14159265 * 1900.0 * static_cast<double>(i) / 12000.0);
    const Result t = decode(tone);
    EXPECT_TRUE(t.started.empty());
    EXPECT_EQ(t.rows, 0);
}

TEST(Sstv, BadVisIgnored) {
    const sstvtest::Img card = sstvtest::testCard(320, 256);
    {  // a VIS code with the wrong parity bit
        sstvtest::Builder b;
        b.tone(0, 500);
        sstvtest::vis(b, 8, true);
        b.tone(0, 300);
        const Result r = decode(b.render());
        EXPECT_TRUE(r.started.empty());
        EXPECT_EQ(r.unsupported, 0) << "a bad parity bit is not a header at all";
    }
    {  // a code of a mode that is not supported (PD90 = 99): logged, no picture
        const Result r = decode(sstvtest::robot36(card, 4, 99));
        EXPECT_TRUE(r.started.empty());
        EXPECT_EQ(r.unsupported, 1);
        EXPECT_EQ(r.rows, 0);
    }
    {  // a well-formed header of a code that is no mode at all (12)
        sstvtest::Builder b;
        b.tone(0, 500);
        sstvtest::vis(b, 12);
        b.tone(0, 300);
        const Result r = decode(b.render());
        EXPECT_TRUE(r.started.empty());
        EXPECT_EQ(r.unsupported, 1);
    }
}

// The signal vanishes mid picture: the picture ends (not complete) after 15 s without sync pulses, keeping its rows
TEST(Sstv, LostSignalEndsPicture) {
    const sstvtest::Img card = sstvtest::testCard(320, 240);
    std::vector<float> a = sstvtest::robot36(card, 40);
    a.resize(a.size() + 12000 * 20, 0.0f);
    const Result r = decode(a);
    ASSERT_EQ(r.started.size(), 1u);
    ASSERT_EQ(r.ended.size(), 1u);
    EXPECT_FALSE(r.ended[0].second);
    EXPECT_GE(r.ended[0].first, 40) << "the rows that arrived are kept";
    EXPECT_LE(r.rows, 480);
}

// Two pictures one after the other (the second of another mode) both come out
TEST(Sstv, TwoPicturesInARow) {
    const sstvtest::Img c = sstvtest::testCard(320, 256);
    std::vector<float> a = sstvtest::martinM1(c, 20), b = sstvtest::scottieS1(c, 20);
    a.resize(a.size() + 12000 * 16, 0.0f);
    a.insert(a.end(), b.begin(), b.end());
    const Result r = decode(a);
    ASSERT_EQ(r.started.size(), 2u);
    EXPECT_EQ(r.started[0], "Martin M1");
    EXPECT_EQ(r.started[1], "Scottie S1");
}

// ---- the module ----
namespace {

constexpr const char* kOwner = "SSTV Decoder";
constexpr double kCenter = 145.8e6;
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
    std::vector<uint8_t> px;  // height x 640 x 3
};
Picture fetch() {
    Picture p;
    for (int from = 0;;) {
        nlohmann::json r = callJson("image", { { "view", "picture" }, { "fromRow", from }, { "maxRows", 32 } });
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
std::optional<nlohmann::json> testHook() {
    std::string buf(1024, '\0');
    size_t needed = 0;
    if (zse_call(kOwner, "_test", "{}", buf.data(), buf.size(), &needed) != ZSE_OK) return std::nullopt;
    return nlohmann::json::parse(buf.c_str());
}

struct SstvFixture {
    SstvFixture(const std::string& tag, const std::vector<std::complex<float>>& iq, bool enable = true) {
        const fs::path wav = moduletest::root() / (tag + "_145800000Hz.wav");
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
    ~SstvFixture() {
        zse_enable_instance(kOwner, 0);
        zse_stop();
    }
};

// Compare the first `lines` card rows of a fetched picture (Robot 36: doubled)
double pictureError(const Picture& p, const sstvtest::Img& card, int lines) {
    Result r;
    r.rgb = p.px;
    r.rows = p.height;
    return cardError(r, card, 2, 0, lines);
}

}  // namespace

TEST(Sstv, DisabledCostsNothing) {
    REQUIRE_ENGINE();
    ASSERT_TRUE(zeesdr::settings().hasOwner(kOwner)) << "sstv_decoder.dll is not loaded from " << ZEESDR_TEST_MODULES_DIR;
    EXPECT_FALSE(zeesdr::vfos().get(kOwner).has_value()) << "no VFO while off";
    if (auto h = testHook()) {
        EXPECT_EQ((*h)["runningBlocks"], 0) << h->dump();
        EXPECT_EQ((*h)["threads"], 0);
    }
    nlohmann::json d = callJson("describe", nlohmann::json::object());
    EXPECT_EQ(d["protocol"], 1);
    ASSERT_GE(d["views"].size(), 2u);
    EXPECT_EQ(d["views"][0]["id"], "picture");
    EXPECT_EQ(d["views"][0]["kind"], "image");
    EXPECT_EQ(d["views"][0]["width"], 640);
    EXPECT_EQ(d["views"][0]["format"], "rgb8");
    EXPECT_EQ(telStr("state"), "off");
    {
        SstvFixture fx("sstv_on", std::vector<std::complex<float>>(kRate / 2, std::complex<float>(0.5f, 0)));
        auto v = zeesdr::vfos().get(kOwner);
        ASSERT_TRUE(v.has_value());
        EXPECT_EQ(v->bandwidthHz, 15000);
        EXPECT_TRUE(v->bandwidthLocked);
        EXPECT_FALSE(v->selectable) << "a decoder VFO is never selectable (ruling I3)";
        if (auto h = testHook()) {
            EXPECT_EQ((*h)["runningBlocks"], 2) << "discriminator + sink";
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

// The whole path: FM audio on a carrier -> VFO -> discriminator -> picture view
TEST(Sstv, ModuleDecodesRobot36Picture) {
    REQUIRE_ENGINE();
    const sstvtest::Img card = sstvtest::testCard(320, 240);
    std::vector<float> a = sstvtest::robot36(card, 70);
    a.resize(a.size() + 12000 * 3, 0.0f);
    SstvFixture fx("sstv_r36", sstvtest::fmModulate(a, kRate, 0.0, 3000.0, 0.01));
    ASSERT_TRUE(waitUntil([] { return fetch().height >= 120; }, 60s)) << tel().dump();
    Picture p;
    ASSERT_TRUE(waitUntil([&] {
        p = fetch();
        return p.height >= 120;
    }, 10s));
    EXPECT_LT(pictureError(p, card, 56), 12.0);
    EXPECT_TRUE(waitUntil([] { return telStr("mode") == "Robot 36"; }, 5s)) << tel().dump();
    auto act = callJson("rows", { { "view", "activity" }, { "sinceSeq", 0 } });
    bool heard = false;
    for (const auto& r : act["rows"]) heard |= r["cells"][0].get<std::string>() == "Heard mode Robot 36";
    EXPECT_TRUE(heard) << act.dump();
}

// A carrier 3.5 kHz off (the most Doppler an ISS pass adds) shifts the discriminator's output by a constant only
TEST(Sstv, DopplerShift3500HzStillDecodes) {
    REQUIRE_ENGINE();
    const sstvtest::Img card = sstvtest::testCard(320, 240);
    std::vector<float> a = sstvtest::robot36(card, 70);
    a.resize(a.size() + 12000 * 3, 0.0f);
    SstvFixture fx("sstv_dop", sstvtest::fmModulate(a, kRate, 3500.0, 3000.0, 0.01));
    Picture p;
    ASSERT_TRUE(waitUntil([&] {
        p = fetch();
        return p.height >= 120;
    }, 60s)) << tel().dump();
    EXPECT_LT(pictureError(p, card, 56), 12.0);
}

TEST(Sstv, ModuleNoiseMakesNoPicture) {
    REQUIRE_ENGINE();
    std::vector<std::complex<float>> iq(kRate * 3);
    std::mt19937 rng(3);
    std::normal_distribution<float> g(0.f, 0.2f);
    for (auto& s : iq) s = { g(rng), g(rng) };
    SstvFixture fx("sstv_noise", iq);
    std::this_thread::sleep_for(6s);
    EXPECT_EQ(fetch().height, 0);
    EXPECT_EQ(telStr("state"), "waiting");
}

// Turning the decoder on and off while the recording plays never deadlocks. Run it with --repeat until-fail:20.
TEST(Sstv, ToggleWhileStreamingNoDeadlock) {
    REQUIRE_ENGINE();
    const sstvtest::Img card = sstvtest::testCard(320, 240);
    SstvFixture fx("sstv_toggle", sstvtest::fmModulate(sstvtest::robot36(card, 30), kRate, 0.0, 3000.0, 0.05), false);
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

// After turn-off the picture stays readable (the shell saves it first); the next turn-on starts a new one
TEST(Sstv, DisableKeepsPictureReadable) {
    REQUIRE_ENGINE();
    const sstvtest::Img card = sstvtest::testCard(320, 240);
    SstvFixture fx("sstv_keep", sstvtest::fmModulate(sstvtest::robot36(card, 40), kRate, 0.0, 3000.0, 0.01));
    ASSERT_TRUE(waitUntil([] { return fetch().height >= 40; }, 60s)) << tel().dump();
    ASSERT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK);
    const Picture after = fetch();
    EXPECT_GE(after.height, 40) << "rows survive turn-off";
    ASSERT_EQ(zse_enable_instance(kOwner, 1), ZSE_OK);
    const Picture again = fetch();
    EXPECT_GT(again.generation, after.generation) << "turn-on starts a new picture";
    EXPECT_LT(again.height, after.height);
}

TEST(Lint, SstvOwnerClean) {
    REQUIRE_ENGINE();
    const auto descs = zeesdr::settings().descriptors(kOwner);
    ASSERT_FALSE(descs.empty());
    for (const auto& e : zeesdr::lintOwner(kOwner, descs)) ADD_FAILURE() << e.key << ": " << e.message;
    for (const auto& d : descs) EXPECT_EQ(d.tier, zeesdr::Tier::Advanced) << d.key;
}

// A noisy channel (noise about a fifth of the signal's amplitude) and a short drop-out inside the picture: the picture
// still comes out whole and recognisable, the lines being placed by their own sync pulses.
TEST(Sstv, NoisyChannelAndShortDropOutStillGiveThePicture) {
    const sstvtest::Img card = sstvtest::testCard(320, 240);
    std::vector<float> a = sstvtest::robot36(card, 240);
    std::mt19937 rng(99);
    std::normal_distribution<float> g(0.f, 0.08f);
    for (auto& s : a) s += g(rng);
    // 120 ms of silence (a fade) in the middle of the picture
    const size_t mid = a.size() / 2;
    for (size_t i = mid; i < mid + 12000 * 120 / 1000 && i < a.size(); i++) a[i] = g(rng);
    const Result r = decode(a);
    ASSERT_EQ(r.started.size(), 1u);
    EXPECT_EQ(r.started[0], "Robot 36");
    EXPECT_EQ(r.rows, 480) << "all 240 lines, doubled";
    // the top quarter, away from the fade, is close to the card despite the noise
    EXPECT_LT(cardError(r, card, 2, 0, 100), 25.0);
}

// A picture that begins after other signals: 20 s of noise with a steady tone, then a PD120 header.
TEST(Sstv, PictureAfterJunkIsStillFound) {
    std::mt19937 rng(5);
    std::normal_distribution<float> g(0.f, 0.15f);
    std::vector<float> a(12000 * 20);
    for (size_t i = 0; i < a.size(); i++) a[i] = g(rng) + 0.3f * std::sin(2 * 3.14159265 * 1500.0 * static_cast<double>(i) / 12000.0);
    const sstvtest::Img card = sstvtest::testCard(640, 496);
    const std::vector<float> pic = sstvtest::pd120(card, 40);
    a.insert(a.end(), pic.begin(), pic.end());
    const Result r = decode(a);
    ASSERT_EQ(r.started.size(), 1u) << "exactly one picture, none from the junk";
    EXPECT_EQ(r.started[0], "PD120");
    EXPECT_GE(r.rows, 36);
}