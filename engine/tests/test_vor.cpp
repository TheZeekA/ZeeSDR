// SPDX-License-Identifier: GPL-3.0-or-later
// VOR receiver module (engine/sdrpp/decoder_modules/vor_receiver, Phase 4a Task 5) against the shared module engine,
// with a synthetic beacon played by the File source, and its pure readout helpers (vor_logic.h).
#include "module_env.h"
#include "support/iq_wav.h"
#include "vor_logic.h"
#include <signal_path/signal_path.h>
#include <zeesdr/engine.h>
#include <zeesdr/settings/lint.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/view/vfo_registry.h>
#include <cmath>
#include <complex>
#include <functional>

using namespace abitest;
using namespace std::chrono_literals;

namespace {

constexpr const char* kOwner = "VOR Receiver";
constexpr double kCenter = 100e6;
constexpr double kOffset = 10000;
constexpr uint32_t kRate = 50000;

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

bool waitUntil(const std::function<bool()>& pred, std::chrono::milliseconds timeout) {
    const auto end = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < end) {
        if (pred()) return true;
        std::this_thread::sleep_for(20ms);
    }
    return pred();
}

std::optional<nlohmann::json> testHook() {
    std::string buf(256, '\0');
    size_t needed = 0;
    if (zse_call(kOwner, "_test", "{}", buf.data(), buf.size(), &needed) != ZSE_OK) return std::nullopt;
    return nlohmann::json::parse(buf.c_str());
}

// A synthetic VOR beacon (ruling M9 naming): the carrier is amplitude-modulated by
//  - the 30 Hz VARIABLE signal, lagging by the radial: cos(2 pi 30 t - radial), and
//  - the 9960 Hz REFERENCE subcarrier, frequency-modulated by cos(2 pi 30 t) with 480 Hz deviation (fixed phase).
std::vector<std::complex<float>> beacon(double radialDeg, double seconds, double noise = 0) {
    uint32_t seed = 4242;
    auto uniform = [&] {
        seed = seed * 1664525u + 1013904223u;
        return (static_cast<double>(seed >> 8) + 0.5) / 16777216.0;
    };
    auto gauss = [&] { return std::sqrt(-2.0 * std::log(uniform())) * std::cos(6.283185307179586 * uniform()); };
    const double twoPi = 6.283185307179586, radial = radialDeg * twoPi / 360.0;
    std::vector<std::complex<float>> s(static_cast<size_t>(seconds * kRate));
    for (size_t i = 0; i < s.size(); i++) {
        const double t = static_cast<double>(i) / kRate;
        const double variable = std::cos(twoPi * 30 * t - radial);
        const double reference = std::cos(twoPi * 9960 * t + (480.0 / 30.0) * std::sin(twoPi * 30 * t));
        const double envelope = 1.0 + 0.3 * variable + 0.3 * reference;
        const std::complex<double> v = std::polar(0.3 * envelope, twoPi * kOffset * t) + std::complex<double>(noise * gauss(), noise * gauss());
        s[i] = std::complex<float>(static_cast<float>(v.real()), static_cast<float>(v.imag()));
    }
    return s;
}

std::string u8p(const fs::path& p) {
    std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

struct VorFixture {
    VorFixture(const std::string& tag, const std::vector<std::complex<float>>& iq, double tuneErrHz = 0) {
        const fs::path wav = moduletest::root() / (tag + "_100000000Hz.wav");
        zeesdr::test::writeIqWav(wav, iq, kRate, true);
        EXPECT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("source.File", "float32", "true"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("source.File", "path", nlohmann::json(u8p(wav)).dump().c_str()), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_start(), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_enable_instance(kOwner, 1), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_tune_vfo(kOwner, kCenter + kOffset + tuneErrHz), ZSE_OK) << zse_last_error();
    }
    ~VorFixture() {
        zse_enable_instance(kOwner, 0);
        zse_stop();
    }
};

// The activity log (one call with a big buffer: the log may grow between a size query and a fetch)
nlohmann::json activityRows() {
    std::string buf(1 << 16, '\0');
    size_t needed = 0;
    if (zse_call(kOwner, "rows", R"({"view":"activity","sinceSeq":0})", buf.data(), buf.size(), &needed) != ZSE_OK) return nlohmann::json::object();
    return nlohmann::json::parse(buf.c_str(), nullptr, false);
}

double angleDiff(double a, double b) {
    double d = std::fmod(a - b + 540.0, 360.0) - 180.0;
    return std::fabs(d);
}

}  // namespace

TEST(Vor, CompassWordOpposite) {
    EXPECT_STREQ(vor::beaconDirectionWord(0), "south") << "on the 0 degree radial you are north of the beacon";
    EXPECT_STREQ(vor::beaconDirectionWord(90), "west");
    EXPECT_STREQ(vor::beaconDirectionWord(225), "north-east");
    EXPECT_STREQ(vor::beaconDirectionWord(135), "north-west");
    EXPECT_STREQ(vor::beaconDirectionWord(359.9), "south");
    EXPECT_STREQ(vor::beaconDirectionWord(202), "north") << "202 + 180 = 22, still north";
    EXPECT_STREQ(vor::beaconDirectionWord(203), "north-east");
    EXPECT_NEAR(vor::bearingDegrees(3.14159265358979), 180.0, 1e-6);
    EXPECT_NEAR(vor::bearingDegrees(-0.5 * 3.14159265358979), 270.0, 1e-6);
    EXPECT_GE(vor::bearingDegrees(6.283185307179586), 0.0);
    EXPECT_LT(vor::bearingDegrees(6.283185307179586), 360.0);
    EXPECT_EQ(vor::receivingStatus(135.2), "You are on the 135\xC2\xB0 radial (from magnetic north): the beacon is to your north-west.");
    EXPECT_EQ(vor::receivingStatus(359.7), "You are on the 0\xC2\xB0 radial (from magnetic north): the beacon is to your south.");
    // Second review M-3: 359.96 rounds to 0.0, never 360.0
    EXPECT_EQ(vor::roundedBearing(359.96), 0.0);
    EXPECT_EQ(vor::roundedBearing(359.94), 359.9);
    // Second review M-1: found at 50 %, lost below 40 %
    EXPECT_FALSE(vor::beaconHeard(false, 45, 5));
    EXPECT_TRUE(vor::beaconHeard(false, 50, 2));
    EXPECT_FALSE(vor::beaconHeard(false, 90, 1)) << "one good reading is not enough (Phase 3c review)";
    EXPECT_TRUE(vor::beaconHeard(true, 45, 0));
    EXPECT_FALSE(vor::beaconHeard(true, 39.9, 0));
}

TEST(Vor, DisabledStartsNothing) {
    REQUIRE_ENGINE();
    ASSERT_TRUE(zeesdr::settings().hasOwner(kOwner)) << "vor_receiver.dll is not loaded from " << ZEESDR_TEST_MODULES_DIR;
    EXPECT_FALSE(zeesdr::vfos().get(kOwner).has_value());
    if (auto h = testHook()) EXPECT_EQ(*h, (nlohmann::json{{"runningBlocks", 0}, {"threads", 0}}));
    nlohmann::json mods = fetchJson([](char* b, size_t c, size_t* n) { return zse_list_modules(b, c, n); });
    for (const auto& m : mods)
        for (const auto& i : m.value("instanceInfo", nlohmann::json::array()))
            if (i.value("name", std::string()) == kOwner) EXPECT_FALSE(i.value("enabled", true));
    {
        VorFixture fx("vor_on", std::vector<std::complex<float>>(kRate / 2));
        auto v = zeesdr::vfos().get(kOwner);
        ASSERT_TRUE(v.has_value());
        EXPECT_FALSE(v->selectable);
        EXPECT_TRUE(v->bandwidthLocked);
        if (auto h = testHook()) EXPECT_EQ(*h, (nlohmann::json{{"runningBlocks", 3}, {"threads", 1}}));
    }
    EXPECT_FALSE(zeesdr::vfos().get(kOwner).has_value());
    EXPECT_EQ(tel().value("state", std::string()), "off");
    if (auto h = testHook()) EXPECT_EQ(*h, (nlohmann::json{{"runningBlocks", 0}, {"threads", 0}}));
}

// Pins the sign convention to upstream (ruling M9): the radial is how far the 30 Hz AM variable signal lags the
// 9960 Hz FM reference.
TEST(Vor, SyntheticBeaconBearing) {
    REQUIRE_ENGINE();
    for (double radial : {135.0, 30.0}) {
        VorFixture fx("vor_beacon" + std::to_string(static_cast<int>(radial)), beacon(radial, 4.0));
        EXPECT_TRUE(waitUntil([] {
            auto t = tel();
            return t.value("state", std::string()) == "receiving" && t.contains("bearingDeg") && t.value("qualityPct", 0.0) >= 90.0;
        }, 20s)) << tel().dump();
        auto t = tel();
        ASSERT_TRUE(t.contains("bearingDeg")) << t.dump();
        EXPECT_LT(angleDiff(t["bearingDeg"].get<double>(), radial), 3.0) << "radial " << radial << ": " << t.dump();
        EXPECT_GE(t.value("qualityPct", 0.0), 50.0);
        // The status follows the reading on the next 500 ms tick
        if (radial == 135.0)
            EXPECT_TRUE(waitUntil([] { return tel().value("status", std::string()) == "You are on the 135\xC2\xB0 radial (from magnetic north): the beacon is to your north-west."; }, 3s))
                << tel().dump();
        auto act = activityRows();
        ASSERT_FALSE(act["rows"].empty());
        EXPECT_EQ(act["rows"][0]["cells"][0], "Beacon found.");
    }
}

// Second review I-4: near the 180 degree radial the readings straddle +-180; the circular mean keeps them together.
// 350 and 10 degrees (either side of north) are read right too. Noise makes the readings spread.
TEST(Vor, BearingAcrossTheWrap) {
    REQUIRE_ENGINE();
    for (double radial : {180.0, 350.0, 10.0}) {
        VorFixture fx("vor_wrap" + std::to_string(static_cast<int>(radial)), beacon(radial, 4.0, 0.05));
        EXPECT_TRUE(waitUntil([] {
            auto t = tel();
            return t.value("state", std::string()) == "receiving" && t.contains("bearingDeg") && t.value("qualityPct", 0.0) >= 80.0;
        }, 20s)) << "radial " << radial << ": " << tel().dump();
        auto t = tel();
        ASSERT_TRUE(t.contains("bearingDeg")) << t.dump();
        EXPECT_LT(angleDiff(t["bearingDeg"].get<double>(), radial), 3.0) << "radial " << radial << ": " << t.dump();
        EXPECT_LT(t["bearingDeg"].get<double>(), 360.0);
    }
}

// "Beacon lost." when the signal goes, the readouts cleared on turning off and back after turning on again
TEST(Vor, LostAndReadoutsAfterReEnable) {
    REQUIRE_ENGINE();
    VorFixture fx("vor_lost", beacon(60.0, 4.0));
    ASSERT_TRUE(waitUntil([] { return tel().value("state", std::string()) == "receiving"; }, 20s)) << tel().dump();
    ASSERT_EQ(zse_stop(), ZSE_OK);  // the signal is gone
    auto activity = [] {
        return activityRows();
    };
    EXPECT_TRUE(waitUntil([&] {
        auto a = activity();
        return !a["rows"].empty() && a["rows"].back()["cells"][0] == "Beacon lost.";
    }, 5s)) << activity().dump();
    ASSERT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK);
    EXPECT_FALSE(tel().contains("bearingDeg")) << "turning off clears the readouts: " << tel().dump();
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_enable_instance(kOwner, 1), ZSE_OK);
    ASSERT_EQ(zse_tune_vfo(kOwner, kCenter + kOffset), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(waitUntil([] {
        auto t = tel();
        return t.contains("bearingDeg") && angleDiff(t["bearingDeg"].get<double>(), 60.0) < 3.0;
    }, 20s)) << "readouts come back after turning on again: " << tel().dump();
}

// The VFO moved outside the band behind the engine's back (the API always clamps)
TEST(Vor, OutOfBandState) {
    REQUIRE_ENGINE();
    VorFixture fx("vor_oob", beacon(60.0, 2.0));
    {
        std::lock_guard<std::recursive_mutex> api(zeesdr::Engine::apiMutex());
        sigpath::vfoManager.setOffset(kOwner, 200000);  // the band is +-25 kHz
    }
    EXPECT_TRUE(waitUntil([] { return tel().value("state", std::string()) == "outOfBand"; }, 5s)) << tel().dump();
    EXPECT_EQ(tel().value("status", std::string()), "The decoder's frequency is outside what the radio is receiving.");
}

// Phase 3c review: dead air never makes a "found" (it needs 2 readings in a row at 50 % or more)
TEST(Vor, NoiseNeverFound) {
    REQUIRE_ENGINE();
    std::vector<std::complex<float>> noise(4 * kRate);
    uint32_t s = 99;
    for (auto& v : noise) {
        s = s * 1664525u + 1013904223u;
        const float a = (static_cast<float>(s >> 8) / 16777216.0f - 0.5f) * 0.4f;
        s = s * 1664525u + 1013904223u;
        const float b = (static_cast<float>(s >> 8) / 16777216.0f - 0.5f) * 0.4f;
        v = {a, b};
    }
    VorFixture fx("vor_noise", noise);
    // The file plays faster than real time: a few seconds are many 1 s readings of noise
    bool everReceiving = false;
    int readings = 0;
    const auto end = std::chrono::steady_clock::now() + 4s;
    while (std::chrono::steady_clock::now() < end) {
        auto t = tel();
        everReceiving |= t.value("state", std::string()) == "receiving";
        readings += t.contains("qualityPct") ? 1 : 0;
        std::this_thread::sleep_for(50ms);
    }
    EXPECT_FALSE(everReceiving) << tel().dump();
    EXPECT_GT(readings, 0) << "the receiver produced readings on the noise";
    auto act = activityRows();
    for (const auto& row : act["rows"]) EXPECT_NE(row["cells"][0], "Beacon found.");
}

// Owner bug (beta.6): clicking a beacon on the waterfall lands a kHz or so off its carrier and the compass swung
// around. The radial must settle on the truth, and be shown only while locked.
TEST(Vor, ClickedOffCentreStillSettles) {
    REQUIRE_ENGINE();
    for (double err : {-1500.0, 1500.0}) {
        VorFixture fx("vor_off" + std::to_string(static_cast<int>(err)), beacon(137.0, 8.0, 0.03), err);
        EXPECT_TRUE(waitUntil([] {
            auto t = tel();
            return t.value("state", std::string()) == "receiving" && t.contains("bearingDeg");
        }, 20s)) << "error " << err << ": " << tel().dump();
        const auto end = std::chrono::steady_clock::now() + 2s;
        int seen = 0;
        while (std::chrono::steady_clock::now() < end) {
            auto t = tel();
            if (t.contains("bearingDeg") && t["bearingDeg"].is_number()) {
                seen++;
                EXPECT_LT(angleDiff(t["bearingDeg"].get<double>(), 137.0), 5.0) << "error " << err << ": " << t.dump();
            }
            std::this_thread::sleep_for(50ms);
        }
        EXPECT_GT(seen, 0);
        EXPECT_EQ(tel().value("locked", false), true) << tel().dump();
    }
}

// Owner bug: with no beacon the compass showed a random radial. Without a lock there is no bearing at all.
TEST(Vor, NoLockShowsNoBearing) {
    REQUIRE_ENGINE();
    std::vector<std::complex<float>> noise(6 * kRate);
    uint32_t s = 7;
    for (auto& v : noise) {
        s = s * 1664525u + 1013904223u;
        const float a = (static_cast<float>(s >> 8) / 16777216.0f - 0.5f) * 0.4f;
        s = s * 1664525u + 1013904223u;
        const float b = (static_cast<float>(s >> 8) / 16777216.0f - 0.5f) * 0.4f;
        v = {a, b};
    }
    VorFixture fx("vor_nolock", noise);
    int readings = 0;
    const auto end = std::chrono::steady_clock::now() + 5s;
    while (std::chrono::steady_clock::now() < end) {
        auto t = tel();
        if (t.contains("qualityPct")) readings++;
        EXPECT_FALSE(t.contains("bearingDeg") && t["bearingDeg"].is_number()) << "a bearing without a lock: " << t.dump();
        EXPECT_NE(t.value("locked", false), true) << t.dump();
        std::this_thread::sleep_for(50ms);
    }
    EXPECT_GT(readings, 0);
}

TEST(Lint, VorOwnerClean) {
    REQUIRE_ENGINE();
    const auto descs = zeesdr::settings().descriptors(kOwner);
    ASSERT_FALSE(descs.empty());
    for (const auto& e : zeesdr::lintOwner(kOwner, descs)) ADD_FAILURE() << e.key << ": " << e.message;
    for (const auto& d : descs) EXPECT_EQ(d.tier, zeesdr::Tier::Advanced) << d.key;
}
