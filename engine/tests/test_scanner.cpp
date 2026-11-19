// SPDX-License-Identifier: GPL-3.0-or-later
// Scanner module (engine/sdrpp/misc_modules/scanner, Phase 3a Task 10, range mode) against the shared module engine.
// The File source plays a synthetic recording at 100 MHz, 1.024 MS/s, with steady carriers at +100 kHz and +300 kHz and
// faint noise elsewhere; its centre is fixed, so only frequencies inside the recording can be reached. Every test stops
// the scan and the source when it ends.
#include "module_env.h"
#include "support/iq_wav.h"
#include <zeesdr/settings/lint.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/view/vfo_registry.h>
#include <cmath>
#include <complex>
#include <fstream>
#include <functional>
#include <iterator>

using namespace abitest;
using namespace std::chrono_literals;

namespace {

constexpr const char* kOwner = "Scanner";
constexpr double kCenter = 100e6;

// The scanner registers its test-only "_test" method when this is set before zse_init.
const bool g_hooks = moduletest::onPreInit([](const fs::path&) { SetEnvironmentVariableA("ZEESDR_SCANNER_TEST_HOOKS", "1"); });

const fs::path& recording() {
    static const fs::path p = [] {
        const fs::path path = moduletest::root() / "scan_100000000Hz.wav";
        const uint32_t sr = 1024000;
        std::vector<std::complex<float>> s(sr * 2);
        uint32_t seed = 12345;
        auto noise = [&] {
            seed = seed * 1664525u + 1013904223u;
            return (static_cast<float>(seed >> 8) / 16777216.0f - 0.5f) * 0.004f;
        };
        for (size_t i = 0; i < s.size(); i++) {
            const double t = static_cast<double>(i) / sr;
            const double twoPi = 6.283185307179586, a = twoPi * 100000 * t, b = twoPi * 300000 * t;
            s[i] = {static_cast<float>(0.25 * std::cos(a) + 0.25 * std::cos(b)) + noise(),
                    static_cast<float>(0.25 * std::sin(a) + 0.25 * std::sin(b)) + noise()};
        }
        zeesdr::test::writeIqWav(path, s, sr, false);
        return path;
    }();
    return p;
}

zse_status set(const char* key, const nlohmann::json& v) { return zse_set_value(kOwner, key, v.dump().c_str()); }
zse_status act(const char* key) { return zse_invoke_action(kOwner, key); }

// The scanner's telemetry snapshot. It can grow between the size query and the fetch while the scan runs: loop.
nlohmann::json tel() {
    std::string buf(256, '\0');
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
double telNum(const char* key) {
    auto t = tel();
    return t.contains(key) && t[key].is_number() ? t[key].get<double>() : NAN;
}

bool waitUntil(const std::function<bool()>& pred, std::chrono::milliseconds timeout = 8s) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(20ms);
    }
    return pred();
}

nlohmann::json hits(int64_t since) {
    const std::string params = nlohmann::json{{"sinceSeq", since}}.dump();
    char buf[1 << 16];
    size_t needed = 0;
    const zse_status s = zse_call(kOwner, "hits", params.c_str(), buf, sizeof buf, &needed);
    EXPECT_EQ(s, ZSE_OK) << zse_last_error();
    return s == ZSE_OK ? nlohmann::json::parse(buf) : nlohmann::json();
}

// Waits for a hit with seq > since; returns it (null on timeout).
nlohmann::json nextHit(int64_t since, std::chrono::milliseconds timeout = 8s) {
    nlohmann::json found;
    waitUntil([&] {
        auto h = hits(since);
        if (!h.is_object() || h["hits"].empty()) return false;
        found = h["hits"].back();
        return true;
    }, timeout);
    return found;
}

int64_t lastSeq() {
    auto h = hits(0);
    return h.is_object() ? h["lastSeq"].get<int64_t>() : -1;
}

// Plays the recording and sets a quick scan over the recording's band.
struct ScanFixture {
    ScanFixture(double startHz = 99.6e6, double stopHz = 100.4e6) {
        EXPECT_EQ(act("stop"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("source.File", "float32", "false"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("source.File", "path", nlohmann::json(u8(recording())).dump().c_str()), ZSE_OK) << zse_last_error();
        EXPECT_EQ(set("vfo", ""), ZSE_OK) << zse_last_error();
        EXPECT_EQ(set("startHz", startHz), ZSE_OK) << zse_last_error();
        EXPECT_EQ(set("stopHz", stopHz), ZSE_OK) << zse_last_error();
        EXPECT_EQ(set("stepHz", 10000.0), ZSE_OK) << zse_last_error();
        EXPECT_EQ(set("dwellMs", 50), ZSE_OK) << zse_last_error();
        EXPECT_EQ(set("lingerMs", 0), ZSE_OK) << zse_last_error();
        EXPECT_EQ(set("levelMode", "auto"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(set("marginDb", 10.0), ZSE_OK) << zse_last_error();
        EXPECT_EQ(set("passbandRatio", 10.0), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_call(kOwner, "clearLockouts", nullptr, nullptr, 0, &needed), ZSE_ERR_BUFFER_TOO_SMALL);
        EXPECT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    }
    ~ScanFixture() {
        act("stop");
        zse_stop();
        set("levelMode", "auto");
    }
    size_t needed = 0;
};

}  // namespace

TEST(Scanner, SchemaAdvancedWithHelp) {
    REQUIRE_ENGINE();
    ASSERT_TRUE(zeesdr::settings().hasOwner(kOwner)) << "scanner.dll is not loaded from " << ZEESDR_TEST_MODULES_DIR;
    const auto descs = zeesdr::settings().descriptors(kOwner);
    for (const auto& err : zeesdr::lintOwner(kOwner, descs)) ADD_FAILURE() << err.key << ": " << err.message;
    std::vector<std::string> keys;
    for (const auto& d : descs) {
        keys.push_back(d.key);
        EXPECT_EQ(d.tier, zeesdr::Tier::Advanced) << d.key << " must be advanced (the Simple count stays 10)";
        EXPECT_FALSE(d.help.shortText.empty()) << d.key;
        if (d.readOnly) continue;
        EXPECT_FALSE(d.help.detail.empty()) << d.key;
        EXPECT_FALSE(d.help.effect.empty()) << d.key;
        EXPECT_FALSE(d.help.whenToChange.empty()) << d.key;
    }
    EXPECT_EQ(keys, (std::vector<std::string>{"target", "startHz", "stopHz", "stepHz", "vfo", "levelMode", "marginDb", "level",
                                              "dwellMs", "lingerMs", "passbandRatio", "start", "stop", "skip", "lockout",
                                              "state", "currentHz", "hitSeq", "passes", "notice"}));
    // The receiver list follows the VFOs
    for (const auto& d : descs) {
        if (d.key != "vfo") continue;
        bool hasRadio = false;
        for (const auto& o : d.options) hasRadio |= o.value == "Radio";
        EXPECT_TRUE(hasRadio) << "the Radio VFO is not offered";
    }
}

TEST(Scanner, StartRefusedWhileStopped) {
    REQUIRE_ENGINE();
    ASSERT_EQ(zse_stop(), ZSE_OK);
    EXPECT_EQ(act("start"), ZSE_ERR_REJECTED);
    EXPECT_STREQ(zse_last_error(), "Press Start first: the scanner listens through the radio, so the radio must be running.");
    EXPECT_EQ(telStr("state"), "idle");
}

TEST(Scanner, RangeFindsCarriers) {
    REQUIRE_ENGINE();
    ScanFixture fx;
    const int64_t before = lastSeq();
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    auto h1 = nextHit(before);
    ASSERT_TRUE(h1.is_object()) << "no hit; state " << telStr("state") << ", notice " << telStr("notice");
    EXPECT_NEAR(h1["hz"].get<double>(), kCenter + 100000, 1.0);
    EXPECT_TRUE(waitUntil([] { return telStr("state") == "listening"; }));
    EXPECT_NEAR(telNum("currentHz"), kCenter + 100000, 1.0);
    EXPECT_EQ(telNum("hitSeq"), h1["seq"].get<double>()) << "hitSeq rings the doorbell for the newest hit";
    EXPECT_GT(h1["dbfs"].get<double>(), -60.0);
    EXPECT_EQ(h1["index"].get<int64_t>(), 50) << "(100.1 - 99.6) MHz / 10 kHz";
    // The receiver sits on the carrier
    auto radio = zeesdr::vfos().get("Radio");
    ASSERT_TRUE(radio.has_value());
    EXPECT_NEAR(kCenter + radio->offsetHz, kCenter + 100000, 1.0);

    ASSERT_EQ(act("skip"), ZSE_OK);
    auto h2 = nextHit(h1["seq"].get<int64_t>());
    ASSERT_TRUE(h2.is_object()) << "no second hit";
    EXPECT_NEAR(h2["hz"].get<double>(), kCenter + 300000, 1.0);
    const double passesBefore = telNum("passes");
    ASSERT_EQ(act("skip"), ZSE_OK);
    auto h3 = nextHit(h2["seq"].get<int64_t>());
    ASSERT_TRUE(h3.is_object()) << "no hit after the wrap";
    EXPECT_NEAR(h3["hz"].get<double>(), kCenter + 100000, 1.0);
    EXPECT_GT(telNum("passes"), passesBefore) << "the wrap counts a pass";
}

TEST(Scanner, SkipMovesOnAndLockoutSticks) {
    REQUIRE_ENGINE();
    ScanFixture fx;
    EXPECT_EQ(act("lockout"), ZSE_ERR_REJECTED) << "nothing to lock out while idle";
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    auto h1 = nextHit(lastSeq());
    ASSERT_TRUE(h1.is_object());
    ASSERT_NEAR(h1["hz"].get<double>(), kCenter + 100000, 1.0);
    ASSERT_TRUE(waitUntil([] { return telStr("state") == "listening"; }));
    ASSERT_EQ(act("lockout"), ZSE_OK) << zse_last_error();
    auto h2 = nextHit(h1["seq"].get<int64_t>());
    ASSERT_TRUE(h2.is_object());
    EXPECT_NEAR(h2["hz"].get<double>(), kCenter + 300000, 1.0);
    // A whole pass later it stops at +300 kHz again, never at the locked-out +100 kHz
    ASSERT_TRUE(waitUntil([] { return telStr("state") == "listening"; }));
    ASSERT_EQ(act("skip"), ZSE_OK);
    auto h3 = nextHit(h2["seq"].get<int64_t>());
    ASSERT_TRUE(h3.is_object());
    EXPECT_NEAR(h3["hz"].get<double>(), kCenter + 300000, 1.0) << "the locked-out frequency stopped the scan";
    // clearLockouts: +100 kHz counts again
    size_t needed = 0;
    char buf[16];
    ASSERT_EQ(zse_call(kOwner, "clearLockouts", "{}", buf, sizeof buf, &needed), ZSE_OK) << zse_last_error();
    EXPECT_STREQ(buf, "null");
    ASSERT_TRUE(waitUntil([] { return telStr("state") == "listening"; }));
    ASSERT_EQ(act("skip"), ZSE_OK);
    auto h4 = nextHit(h3["seq"].get<int64_t>());
    ASSERT_TRUE(h4.is_object());
    EXPECT_NEAR(h4["hz"].get<double>(), kCenter + 100000, 1.0);
}

TEST(Scanner, ManualTuneStopsScan) {
    REQUIRE_ENGINE();
    ScanFixture fx;
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    ASSERT_TRUE(waitUntil([] { return telStr("state") == "listening"; })) << "notice " << telStr("notice");
    ASSERT_EQ(zse_tune_vfo("Radio", kCenter + 200000), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(waitUntil([] { return telStr("state") == "idle"; }, 3s));
    EXPECT_EQ(telStr("notice"), "Scan stopped because you tuned by hand.");
    auto radio = zeesdr::vfos().get("Radio");
    ASSERT_TRUE(radio.has_value());
    EXPECT_NEAR(kCenter + radio->offsetHz, kCenter + 200000, 1.0) << "the scanner must not move the receiver afterwards";
}

TEST(Scanner, SourceStopStopsScan) {
    REQUIRE_ENGINE();
    ScanFixture fx;
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    ASSERT_TRUE(waitUntil([] { return telStr("state") != "idle"; }));
    ASSERT_EQ(zse_stop(), ZSE_OK);
    EXPECT_TRUE(waitUntil([] { return telStr("state") == "idle"; }, 3s));
    EXPECT_EQ(telStr("notice"), "Scan stopped because the radio stopped.");
}

TEST(Scanner, AllBusyPassReportsNotice) {
    REQUIRE_ENGINE();
    ScanFixture fx;
    ASSERT_EQ(set("stepHz", 100000.0), ZSE_OK);  // 9 positions: 99.6 .. 100.4 MHz
    ASSERT_EQ(set("levelMode", "manual"), ZSE_OK);
    ASSERT_EQ(set("level", -150.0), ZSE_OK);
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    const std::string busy = "Every channel is busy \xE2\x80\x94 raise the level.";
    // Review M3: the notice needs a full pass in which every position was active. Every position stops the scan, so
    // the test skips through the range; the notice must not appear before the pass is complete.
    int skips = 0;
    for (; skips < 40 && telStr("notice") != busy; skips++) {
        ASSERT_TRUE(waitUntil([] { return telStr("state") == "listening"; })) << "notice " << telStr("notice");
        if (skips < 8) EXPECT_NE(telStr("notice"), busy) << "the busy notice came before a full pass (skip " << skips << ")";
        ASSERT_EQ(act("skip"), ZSE_OK);
        waitUntil([] { return telStr("state") != "listening"; }, 2s);
    }
    EXPECT_TRUE(waitUntil([&] { return telStr("notice") == busy; })) << "notice: " << telStr("notice");
    EXPECT_GE(skips, 8) << "a pass has 9 positions";
    EXPECT_NE(telStr("state"), "idle") << "the busy notice keeps the scan going";
}

// Review I2: skip while scanning is ignored (it does not skip the next hit), and lock-out is refused.
TEST(Scanner, SkipWhileScanningIsIgnored) {
    REQUIRE_ENGINE();
    ScanFixture fx;
    ASSERT_EQ(set("levelMode", "manual"), ZSE_OK);
    ASSERT_EQ(set("level", 0.0), ZSE_OK);  // nothing stops the scan
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    ASSERT_TRUE(waitUntil([] { return telStr("state") == "scanning"; }));
    for (int i = 0; i < 5; i++) EXPECT_EQ(act("skip"), ZSE_OK);
    EXPECT_EQ(act("lockout"), ZSE_ERR_REJECTED);
    EXPECT_EQ(telStr("state"), "scanning");
    const int64_t before = lastSeq();
    ASSERT_EQ(set("levelMode", "auto"), ZSE_OK);  // now the carriers count
    auto h = nextHit(before);
    ASSERT_TRUE(h.is_object());
    // The earlier skips did not move the scan off its first hit after the change (it may be either carrier, depending on
    // where the scan was; it must stay there until skipped now)
    ASSERT_TRUE(waitUntil([] { return telStr("state") == "listening"; }));
    std::this_thread::sleep_for(300ms);
    EXPECT_EQ(telStr("state"), "listening") << "a stale skip moved the scan on";
    EXPECT_EQ(lastSeq(), h["seq"].get<int64_t>());
}

// Review I1: a grid whose every position lies outside what the radio can reach ends the scan after one pass.
TEST(Scanner, UnreachableGridStops) {
    REQUIRE_ENGINE();
    ScanFixture fx(99.4e6, 100.7e6);  // positions 99.4 and 100.6 MHz; the recording covers 99.488 .. 100.512 MHz
    ASSERT_EQ(set("stepHz", 1200000.0), ZSE_OK);
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(waitUntil([] { return telStr("state") == "idle"; }, 5s));
    EXPECT_EQ(telStr("notice"), "Scan stopped: none of the range is inside what the radio receives now.");
}

// Review I4: lock-outs last until the scan stops.
TEST(Scanner, LockoutsClearedAcrossScans) {
    REQUIRE_ENGINE();
    ScanFixture fx;
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    auto h1 = nextHit(lastSeq());
    ASSERT_TRUE(h1.is_object());
    ASSERT_NEAR(h1["hz"].get<double>(), kCenter + 100000, 1.0);
    ASSERT_TRUE(waitUntil([] { return telStr("state") == "listening"; }));
    ASSERT_EQ(act("lockout"), ZSE_OK);
    ASSERT_TRUE(nextHit(h1["seq"].get<int64_t>()).is_object());
    ASSERT_EQ(act("stop"), ZSE_OK);
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    auto h3 = nextHit(lastSeq());
    ASSERT_TRUE(h3.is_object());
    EXPECT_NEAR(h3["hz"].get<double>(), kCenter + 100000, 1.0) << "the lock-out outlived its scan";
}

TEST(Scanner, DisableMidScanStopsAndRefusesStart) {
    REQUIRE_ENGINE();
    ScanFixture fx;
    struct ReEnable {
        ~ReEnable() { zse_enable_instance(kOwner, 1); }
    } reEnable;
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    ASSERT_TRUE(waitUntil([] { return telStr("state") != "idle"; }));
    ASSERT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK) << zse_last_error();
    EXPECT_EQ(telStr("state"), "idle");
    EXPECT_EQ(act("start"), ZSE_ERR_REJECTED);
    EXPECT_STREQ(zse_last_error(), "The scanner is turned off. Turn it on first.");
    ASSERT_EQ(zse_enable_instance(kOwner, 1), ZSE_OK);
    EXPECT_EQ(act("start"), ZSE_OK) << zse_last_error();
}

// Review M1: a sample-rate change (decimation) re-clamps the receiver; that is not a manual tune.
TEST(Scanner, SampleRateChangeMidScanIsNotAManualTune) {
    REQUIRE_ENGINE();
    ScanFixture fx;
    struct RestoreDecimation {
        ~RestoreDecimation() { zse_set_value("core", "iq.decimation", "\"1\""); }
    } restore;
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    auto h1 = nextHit(lastSeq());
    ASSERT_TRUE(h1.is_object());
    ASSERT_TRUE(waitUntil([] { return telStr("state") == "listening"; }));
    ASSERT_EQ(act("skip"), ZSE_OK);
    auto h2 = nextHit(h1["seq"].get<int64_t>());
    ASSERT_TRUE(h2.is_object());
    ASSERT_NEAR(h2["hz"].get<double>(), kCenter + 300000, 1.0);
    ASSERT_TRUE(waitUntil([] { return telStr("state") == "listening"; }));
    // Decimation 2 halves the band to +-256 kHz: the receiver at +300 kHz is pulled back inside it
    ASSERT_EQ(zse_set_value("core", "iq.decimation", "\"2\""), ZSE_OK) << zse_last_error();
    std::this_thread::sleep_for(1500ms);
    EXPECT_NE(telStr("notice"), "Scan stopped because you tuned by hand.");
    EXPECT_NE(telStr("state"), "idle") << "notice: " << telStr("notice");
}

// Review M4: a recreated instance restarts its seqs; lastSeq < sinceSeq tells the reader to poll again from 0.
TEST(Scanner, HitsRepolledAfterInstanceRecreated) {
    REQUIRE_ENGINE();
    int64_t seen = 0;
    {
        ScanFixture fx;
        ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
        auto h = nextHit(lastSeq());
        ASSERT_TRUE(h.is_object());
        seen = h["seq"].get<int64_t>();
        ASSERT_GT(seen, 0);
        ASSERT_EQ(zse_delete_instance(kOwner), ZSE_OK) << zse_last_error();
        ASSERT_EQ(zse_create_instance("scanner", kOwner), ZSE_OK) << zse_last_error();
    }
    auto r = hits(seen);
    ASSERT_TRUE(r.is_object());
    EXPECT_LT(r["lastSeq"].get<int64_t>(), seen) << "the reset rule: lastSeq below what was seen";
    auto again = hits(0);
    EXPECT_TRUE(again["hits"].empty());
    EXPECT_EQ(again["firstSeq"], 0);
}

TEST(Scanner, OutOfBandFrequenciesSkippedAndCounted) {
    REQUIRE_ENGINE();
    ScanFixture fx(99.0e6, 100.4e6);
    ASSERT_EQ(set("stepHz", 100000.0), ZSE_OK);
    ASSERT_EQ(set("levelMode", "manual"), ZSE_OK);
    ASSERT_EQ(set("level", 0.0), ZSE_OK);  // nothing reaches it: the scan keeps wrapping
    // Positions below the lowest reachable frequency (the recording's lower edge, 99.488 MHz, plus half the receiver's
    // bandwidth, which depends on its mode) are skipped and counted once per pass
    auto radio = zeesdr::vfos().get("Radio");
    ASSERT_TRUE(radio.has_value());
    const double lowest = kCenter - 512000 + radio->bandwidthHz / 2;
    const int expected = static_cast<int>(std::ceil((lowest - 99.0e6) / 100000.0));
    ASSERT_GT(expected, 0);
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    const std::string want = "Skipped " + std::to_string(expected) + " frequencies";
    EXPECT_TRUE(waitUntil([&] { return telStr("notice").find(want) == 0; })) << "notice: " << telStr("notice") << ", want " << want;
    EXPECT_GE(telNum("passes"), 1.0);
    radio = zeesdr::vfos().get("Radio");
    ASSERT_TRUE(radio.has_value());
    EXPECT_GE(kCenter + radio->offsetHz, lowest - 1.0) << "an unreachable frequency was tuned";
}

TEST(Scanner, GeometryChangeWhileScanningRefused) {
    REQUIRE_ENGINE();
    ScanFixture fx;
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(set("stepHz", 25000.0), ZSE_ERR_REJECTED);
    EXPECT_STREQ(zse_last_error(), "Stop the scan before changing what it scans.");
    EXPECT_EQ(set("marginDb", 12.0), ZSE_OK) << "the level may change while scanning";
    ASSERT_EQ(act("stop"), ZSE_OK);
    EXPECT_EQ(telStr("state"), "idle");
    EXPECT_EQ(set("stopHz", 100.5e6), ZSE_OK);
    EXPECT_EQ(set("startHz", 100.5e6), ZSE_OK);
    EXPECT_EQ(act("start"), ZSE_ERR_REJECTED);
    EXPECT_STREQ(zse_last_error(), "The start of the range must be below its end.");
}

TEST(Scanner, HitsMethodValidates) {
    REQUIRE_ENGINE();
    char buf[4096];
    size_t needed = 0;
    ASSERT_EQ(zse_call(kOwner, "hits", R"({"sinceSeq":-1})", buf, sizeof buf, &needed), ZSE_OK) << "negative = 0 (review M4)";
    EXPECT_TRUE(nlohmann::json::parse(buf).contains("firstSeq"));
    EXPECT_EQ(zse_call(kOwner, "hits", R"({"sinceSeq":"x"})", buf, sizeof buf, &needed), ZSE_ERR_TYPE_MISMATCH);
    EXPECT_EQ(zse_call(kOwner, "hits", "[1]", buf, sizeof buf, &needed), ZSE_ERR_TYPE_MISMATCH);
    ASSERT_EQ(zse_call(kOwner, "hits", R"({"sinceSeq":1e15})", buf, sizeof buf, &needed), ZSE_OK) << zse_last_error();
    auto j = nlohmann::json::parse(buf);
    EXPECT_TRUE(j["hits"].is_array());
    EXPECT_TRUE(j["hits"].empty());
    EXPECT_TRUE(j["lastSeq"].is_number_integer());
}

TEST(Scanner, SettingsPersist) {
    REQUIRE_ENGINE();
    ASSERT_EQ(act("stop"), ZSE_OK);
    ASSERT_EQ(set("stepHz", 12500.0), ZSE_OK) << zse_last_error();
    ASSERT_EQ(set("levelMode", "squelch"), ZSE_OK) << zse_last_error();
    const fs::path cfg = moduletest::root() / "config" / "scanner_config.json";
    EXPECT_TRUE(waitUntil([&] {
        std::ifstream f(cfg, std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        auto j = nlohmann::json::parse(text, nullptr, false);
        return j.is_object() && j.value("stepHz", 0.0) == 12500.0 && j.value("levelMode", std::string()) == "squelch";
    })) << "scanner_config.json did not get the new values";
    set("levelMode", "auto");
}

// Ruling B1 and review I1: stopping while a retune task is pending never deadlocks, and deleting the instance while its
// worker is posting tasks is safe. Run it with ctest --repeat until-fail:20 after changing the scanner's threading.
TEST(Scanner, StopWhileRetunePendingNoDeadlock) {
    REQUIRE_ENGINE();
    {
        ScanFixture fx;
        // Review C1: widen the window between tune()'s predicate check and its wait, where a stop set without the
        // mutex was lost
        size_t n = 0;
        char out[16];
        const zse_status hs = zse_call(kOwner, "_test", R"({"tuneWaitDelayMs":20,"noBackstop":true})", out, sizeof out, &n);
        ASSERT_TRUE(hs == ZSE_OK || hs == ZSE_ERR_NOT_FOUND) << zse_last_error();  // no hooks in Release: the test still runs
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 20; i++) {
            ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
            std::this_thread::sleep_for(std::chrono::milliseconds(i % 5));
            ASSERT_EQ(act("stop"), ZSE_OK) << zse_last_error();
            EXPECT_EQ(telStr("state"), "idle");
        }
        EXPECT_LT(std::chrono::steady_clock::now() - t0, 20s);
        // Delete the instance mid-scan, repeatedly; recreate it each time
        for (int i = 0; i < 5; i++) {
            ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
            std::this_thread::sleep_for(std::chrono::milliseconds(30 * i));
            ASSERT_EQ(zse_delete_instance(kOwner), ZSE_OK) << zse_last_error();
            EXPECT_FALSE(zeesdr::settings().hasOwner(kOwner));
            ASSERT_EQ(zse_create_instance("scanner", kOwner), ZSE_OK) << zse_last_error();
        }
    }
    // The engine still runs tasks and the new instance works
    ASSERT_TRUE(zeesdr::settings().hasOwner(kOwner));
    EXPECT_EQ(telStr("state"), "idle");
}
