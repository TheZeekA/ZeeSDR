// SPDX-License-Identifier: GPL-3.0-or-later
// VOR receiver module (engine/sdrpp/decoder_modules/vor_receiver, Phase 4a Task 5) against the shared module engine,
// with a synthetic beacon played by the File source, and its pure readout helpers (vor_logic.h).
#include "module_env.h"
#include "support/iq_wav.h"
#include "vor_logic.h"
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
std::vector<std::complex<float>> beacon(double radialDeg, double seconds) {
    const double twoPi = 6.283185307179586, radial = radialDeg * twoPi / 360.0;
    std::vector<std::complex<float>> s(static_cast<size_t>(seconds * kRate));
    for (size_t i = 0; i < s.size(); i++) {
        const double t = static_cast<double>(i) / kRate;
        const double variable = std::cos(twoPi * 30 * t - radial);
        const double reference = std::cos(twoPi * 9960 * t + (480.0 / 30.0) * std::sin(twoPi * 30 * t));
        const double envelope = 1.0 + 0.3 * variable + 0.3 * reference;
        s[i] = std::polar(0.3 * envelope, twoPi * kOffset * t);
    }
    return s;
}

std::string u8p(const fs::path& p) {
    std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

struct VorFixture {
    VorFixture(const std::string& tag, const std::vector<std::complex<float>>& iq) {
        const fs::path wav = moduletest::root() / (tag + "_100000000Hz.wav");
        zeesdr::test::writeIqWav(wav, iq, kRate, true);
        EXPECT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("source.File", "float32", "true"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("source.File", "path", nlohmann::json(u8p(wav)).dump().c_str()), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_start(), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_enable_instance(kOwner, 1), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_tune_vfo(kOwner, kCenter + kOffset), ZSE_OK) << zse_last_error();
    }
    ~VorFixture() {
        zse_enable_instance(kOwner, 0);
        zse_stop();
    }
};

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
    EXPECT_EQ(vor::receivingStatus(135.2), "You are on the 135\xC2\xB0 radial: the beacon is to your north-west.");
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
            EXPECT_TRUE(waitUntil([] { return tel().value("status", std::string()) == "You are on the 135\xC2\xB0 radial: the beacon is to your north-west."; }, 3s))
                << tel().dump();
        auto act = fetchJson([](char* b, size_t c, size_t* n) {
            return zse_call(kOwner, "rows", R"({"view":"activity","sinceSeq":0})", b, c, n);
        });
        ASSERT_FALSE(act["rows"].empty());
        EXPECT_EQ(act["rows"][0]["cells"][0], "Beacon found.");
    }
}

TEST(Lint, VorOwnerClean) {
    REQUIRE_ENGINE();
    const auto descs = zeesdr::settings().descriptors(kOwner);
    ASSERT_FALSE(descs.empty());
    for (const auto& e : zeesdr::lintOwner(kOwner, descs)) ADD_FAILURE() << e.key << ": " << e.message;
    for (const auto& d : descs) EXPECT_EQ(d.tier, zeesdr::Tier::Advanced) << d.key;
}
