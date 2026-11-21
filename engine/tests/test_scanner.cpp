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
#include <zeesdr/fft/fft_ring.h>
#include "scan_logic.h"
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
        EXPECT_EQ(set("target", "range"), ZSE_OK) << zse_last_error();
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
        set("target", "range");
    }
    size_t needed = 0;
};

// setChannels; returns the reply ({"accepted","rejected"}) or null on an error.
nlohmann::json setChannels(const nlohmann::json& channels) {
    const std::string params = nlohmann::json{{"channels", channels}}.dump();
    char buf[256];
    size_t needed = 0;
    const zse_status s = zse_call(kOwner, "setChannels", params.c_str(), buf, sizeof buf, &needed);
    EXPECT_EQ(s, ZSE_OK) << zse_last_error();
    return s == ZSE_OK ? nlohmann::json::parse(buf) : nlohmann::json();
}

// A narrow channel (NFM, 12.5 kHz) at kCenter + offset: its whole passband holds at most one of the two carriers.
nlohmann::json chan(double offsetHz, const char* mode = "NFM", double bw = 12500) {
    return {{"hz", kCenter + offsetHz}, {"mode", mode}, {"bandwidthHz", bw}};
}

// The ScanFixture in list mode with the given channels.
struct ListFixture : ScanFixture {
    explicit ListFixture(const nlohmann::json& channels) {
        EXPECT_EQ(set("target", "list"), ZSE_OK) << zse_last_error();
        auto r = setChannels(channels);
        EXPECT_EQ(r.value("accepted", -1), static_cast<int>(channels.size()));
    }
    // The channels change the radio's mode and bandwidth: put them back for the range tests
    ~ListFixture() {
        act("stop");
        if (mode) zse_set_value("Radio", "mode", mode->dump().c_str());
        if (bandwidth) zse_set_value("Radio", "bandwidth", bandwidth->dump().c_str());
    }
    std::optional<nlohmann::json> mode = zeesdr::settings().get("Radio", "mode");
    std::optional<nlohmann::json> bandwidth = zeesdr::settings().get("Radio", "bandwidth");
};

std::string radioMode() {
    auto m = zeesdr::settings().get("Radio", "mode");
    return m && m->is_string() ? m->get<std::string>() : std::string();
}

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
                                              "state", "currentHz", "activity", "hitSeq", "passes", "notice"}));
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
    EXPECT_EQ(telStr("notice"), "Scan stopped because the frequency was changed (by you or another program).");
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
    // The state is idle before the worker runs, too: wait for the reason (a flake seen in Task 3's repeat runs)
    EXPECT_TRUE(waitUntil([] { return telStr("notice") == "Scan stopped: none of the range is inside what the radio receives now."; }, 5s))
        << "notice: " << telStr("notice");
    EXPECT_EQ(telStr("state"), "idle");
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
    EXPECT_NE(telStr("notice"), "Scan stopped because the frequency was changed (by you or another program).");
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

// ---- List mode (Phase 3b Task 3) ----

TEST(Scanner, ListStopsOnActiveChannel) {
    REQUIRE_ENGINE();
    ListFixture fx({chan(50000), chan(100000), chan(200000)});
    const int64_t before = lastSeq();
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(waitUntil([] { return telStr("state") == "listening"; }, 5s)) << "notice " << telStr("notice");
    EXPECT_NEAR(telNum("currentHz"), kCenter + 100000, 1.0);
    auto h = nextHit(before);
    ASSERT_TRUE(h.is_object());
    EXPECT_NEAR(h["hz"].get<double>(), kCenter + 100000, 1.0);
    EXPECT_EQ(h["index"].get<int64_t>(), 1) << "index is the channel's place in the list";
    auto radio = zeesdr::vfos().get("Radio");
    ASSERT_TRUE(radio.has_value());
    EXPECT_NEAR(kCenter + radio->offsetHz, kCenter + 100000, 1.0);
    // The quiet channels around it never stop the scan, and a skip comes back to it after a pass
    const double passesBefore = telNum("passes");
    ASSERT_EQ(act("skip"), ZSE_OK);
    auto h2 = nextHit(h["seq"].get<int64_t>());
    ASSERT_TRUE(h2.is_object());
    EXPECT_EQ(h2["index"].get<int64_t>(), 1);
    EXPECT_GT(telNum("passes"), passesBefore);
}

TEST(Scanner, ListSkipMovesOnAndLockoutSticks) {
    REQUIRE_ENGINE();
    ListFixture fx({chan(50000), chan(100000), chan(200000), chan(300000)});
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    auto h1 = nextHit(lastSeq());
    ASSERT_TRUE(h1.is_object());
    ASSERT_EQ(h1["index"].get<int64_t>(), 1);
    ASSERT_TRUE(waitUntil([] { return telStr("state") == "listening"; }));
    ASSERT_EQ(act("lockout"), ZSE_OK) << zse_last_error();
    auto h2 = nextHit(h1["seq"].get<int64_t>());
    ASSERT_TRUE(h2.is_object());
    EXPECT_EQ(h2["index"].get<int64_t>(), 3);
    // A whole pass later it stops at +300 kHz again, never at the locked-out +100 kHz
    ASSERT_TRUE(waitUntil([] { return telStr("state") == "listening"; }));
    ASSERT_EQ(act("skip"), ZSE_OK);
    auto h3 = nextHit(h2["seq"].get<int64_t>());
    ASSERT_TRUE(h3.is_object());
    EXPECT_EQ(h3["index"].get<int64_t>(), 3) << "the locked-out channel stopped the scan";
    size_t needed = 0;
    char buf[16];
    ASSERT_EQ(zse_call(kOwner, "clearLockouts", "{}", buf, sizeof buf, &needed), ZSE_OK) << zse_last_error();
    ASSERT_TRUE(waitUntil([] { return telStr("state") == "listening"; }));
    ASSERT_EQ(act("skip"), ZSE_OK);
    auto h4 = nextHit(h3["seq"].get<int64_t>());
    ASSERT_TRUE(h4.is_object());
    EXPECT_EQ(h4["index"].get<int64_t>(), 1) << "clearLockouts makes the channel count again";
}

TEST(Scanner, SetChannelsValidates) {
    REQUIRE_ENGINE();
    ASSERT_EQ(act("stop"), ZSE_OK);
    // NaN cannot be written in JSON: a non-number frequency stands in for it
    auto r = setChannels({{{"hz", "NaN"}}, {{"hz", 0}}, {{"hz", 2e12}}, {{"hz", 100e6}, {"mode", "XYZ"}}});
    EXPECT_EQ(r.value("rejected", -1), 4);
    EXPECT_EQ(r.value("accepted", -1), 0);
    r = setChannels({{{"hz", 100e6}, {"bandwidthHz", -5}}, {{"hz", -1}}, 42, {{"hz", 100e6}, {"mode", 7}}});
    EXPECT_EQ(r.value("rejected", -1), 4);
    nlohmann::json many = nlohmann::json::array();
    for (int i = 0; i < 5000; i++) many.push_back({{"hz", 100e6 + i * 1000.0}});
    r = setChannels(many);
    EXPECT_EQ(r.value("accepted", -1), 4096);
    EXPECT_EQ(r.value("rejected", -1), 5000 - 4096) << "valid channels past the limit count as rejected";
    r = setChannels({{{"hz", 100e6}}, {{"hz", 101e6}, {"mode", "AM"}, {"bandwidthHz", 10000}}});
    EXPECT_EQ(r.value("accepted", -1), 2);
    char buf[64];
    size_t needed = 0;
    EXPECT_EQ(zse_call(kOwner, "setChannels", "[]", buf, sizeof buf, &needed), ZSE_ERR_TYPE_MISMATCH);
    EXPECT_EQ(zse_call(kOwner, "setChannels", R"({"channels":3})", buf, sizeof buf, &needed), ZSE_ERR_TYPE_MISMATCH);
}

TEST(Scanner, SetsModePerChannel) {
    REQUIRE_ENGINE();
    ListFixture fx({chan(50000), chan(100000, "AM", 10000)});
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    ASSERT_TRUE(waitUntil([] { return telStr("state") == "listening"; }, 5s)) << "notice " << telStr("notice");
    EXPECT_NEAR(telNum("currentHz"), kCenter + 100000, 1.0);
    EXPECT_EQ(radioMode(), "AM");
    auto bw = zeesdr::settings().get("Radio", "bandwidth");
    ASSERT_TRUE(bw && bw->is_number());
    EXPECT_NEAR(bw->get<double>(), 10000, 1.0);
}

TEST(Scanner, StartListWithoutChannelsRefused) {
    REQUIRE_ENGINE();
    ScanFixture fx;
    ASSERT_EQ(set("target", "list"), ZSE_OK) << zse_last_error();
    auto r = setChannels(nlohmann::json::array());
    EXPECT_EQ(r.value("accepted", -1), 0);
    EXPECT_EQ(act("start"), ZSE_ERR_REJECTED);
    EXPECT_STREQ(zse_last_error(), "Choose what to scan first: a bookmark list or a band.");
    EXPECT_EQ(telStr("state"), "idle");
    // The range check belongs to range mode only: an empty range does not matter in list mode
    ASSERT_EQ(set("stopHz", 99.0e6), ZSE_OK);
    setChannels(nlohmann::json::array({chan(100000)}));  // (a one-element brace list would be the object itself)
    EXPECT_EQ(act("start"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(set("target", "range"), ZSE_ERR_REJECTED) << "the target is part of what is scanned";
}

TEST(Scanner, ExternalTuneStopsScanWithReason) {
    REQUIRE_ENGINE();
    ListFixture fx({chan(50000), chan(100000), chan(200000)});
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    ASSERT_TRUE(waitUntil([] { return telStr("state") == "listening"; }, 5s)) << "notice " << telStr("notice");
    ASSERT_EQ(zse_tune_vfo("Radio", kCenter + 250000), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(waitUntil([] { return telStr("state") == "idle"; }, 3s));
    EXPECT_EQ(telStr("notice"), "Scan stopped because the frequency was changed (by you or another program).");
}

TEST(Scanner, ListUnreachableChannelsSkippedAndCounted) {
    REQUIRE_ENGINE();
    {
        // +700 kHz is outside the recording's band (+-512 kHz around a fixed centre)
        ListFixture fx({chan(50000), chan(700000), chan(100000)});
        ASSERT_EQ(set("levelMode", "manual"), ZSE_OK);
        ASSERT_EQ(set("level", 0.0), ZSE_OK);  // nothing reaches it: the scan keeps wrapping
        ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
        EXPECT_TRUE(waitUntil([] { return telStr("notice") == "Skipped 1 channel of the list that the radio can't reach now."; }))
            << "notice: " << telStr("notice");
        auto radio = zeesdr::vfos().get("Radio");
        ASSERT_TRUE(radio.has_value());
        EXPECT_LT(std::fabs(radio->offsetHz), 512000.0) << "an unreachable channel was tuned";
    }
    {
        ListFixture fx({chan(700000), chan(-800000)});
        ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
        // (the state is idle before the worker starts as well: wait for the notice instead)
        EXPECT_TRUE(waitUntil([] { return telStr("notice") == "Scan stopped: none of the channels can be reached or all are locked out."; }, 3s))
            << "notice: " << telStr("notice");
        EXPECT_EQ(telStr("state"), "idle");
    }
}

// Run it with ctest --repeat until-fail:20 after changing the scanner's threading.
TEST(Scanner, DeleteWhileListScanningNoCrash) {
    REQUIRE_ENGINE();
    const nlohmann::json list = {chan(50000, "AM"), chan(100000, "USB", 3000), chan(200000, "WFM", 150000), chan(300000)};
    {
        ListFixture fx(list);
        for (int i = 0; i < 5; i++) {
            ASSERT_EQ(set("target", "list"), ZSE_OK) << zse_last_error();
            setChannels(list);  // a recreated instance starts with no channels
            ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
            std::this_thread::sleep_for(std::chrono::milliseconds(25 * i));
            ASSERT_EQ(zse_delete_instance(kOwner), ZSE_OK) << zse_last_error();
            EXPECT_FALSE(zeesdr::settings().hasOwner(kOwner));
            ASSERT_EQ(zse_create_instance("scanner", kOwner), ZSE_OK) << zse_last_error();
        }
    }
    ASSERT_TRUE(zeesdr::settings().hasOwner(kOwner));
    EXPECT_EQ(telStr("state"), "idle");
}

// ---- Review of list mode (I3) ----

TEST(Scanner, ListAllLockedOutStops) {
    REQUIRE_ENGINE();
    ListFixture fx({chan(50000), chan(100000)});
    ASSERT_EQ(set("levelMode", "manual"), ZSE_OK);
    ASSERT_EQ(set("level", -150.0), ZSE_OK);  // every channel is active
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    auto h1 = nextHit(lastSeq());
    ASSERT_TRUE(h1.is_object());
    EXPECT_EQ(h1["index"].get<int64_t>(), 0);
    ASSERT_TRUE(waitUntil([] { return telStr("state") == "listening"; }));
    ASSERT_EQ(act("lockout"), ZSE_OK) << zse_last_error();
    auto h2 = nextHit(h1["seq"].get<int64_t>());
    ASSERT_TRUE(h2.is_object());
    EXPECT_EQ(h2["index"].get<int64_t>(), 1);
    ASSERT_TRUE(waitUntil([] { return telStr("state") == "listening"; }));
    ASSERT_EQ(act("lockout"), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(waitUntil([] { return telStr("notice") == "Scan stopped: none of the channels can be reached or all are locked out."; }))
        << "notice: " << telStr("notice");
    EXPECT_EQ(telStr("state"), "idle");
}

TEST(Scanner, SetChannelsRefusedWhileScanning) {
    REQUIRE_ENGINE();
    ListFixture fx({chan(50000), chan(100000)});
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    const std::string params = nlohmann::json{{"channels", nlohmann::json::array({chan(200000)})}}.dump();
    char buf[64];
    size_t needed = 0;
    EXPECT_EQ(zse_call(kOwner, "setChannels", params.c_str(), buf, sizeof buf, &needed), ZSE_ERR_REJECTED);
    EXPECT_STREQ(zse_last_error(), "Stop the scan before changing what it scans.");
    ASSERT_EQ(act("stop"), ZSE_OK);
    EXPECT_EQ(zse_call(kOwner, "setChannels", params.c_str(), buf, sizeof buf, &needed), ZSE_OK) << zse_last_error();
}

TEST(Scanner, ChannelBandwidthOutsideItsModeIsReported) {
    REQUIRE_ENGINE();
    // NFM accepts 1 kHz and more: 500 Hz is refused; the radio keeps its own bandwidth and the scan goes on
    ListFixture fx({chan(50000), chan(100000, "NFM", 500)});
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    const std::string want = "The radio can't use a bandwidth of 0.5 kHz in NFM for 100.1000 MHz; it keeps its own.";
    EXPECT_TRUE(waitUntil([&] { return telStr("notice") == want; }, 5s)) << "notice: " << telStr("notice");
    EXPECT_TRUE(waitUntil([] { return telStr("state") == "listening"; }, 5s)) << "notice " << telStr("notice");
    auto bw = zeesdr::settings().get("Radio", "bandwidth");
    ASSERT_TRUE(bw && bw->is_number());
    EXPECT_GE(bw->get<double>(), 1000.0);
}

TEST(Scanner, ListHitIndexCountsSkippedChannels) {
    REQUIRE_ENGINE();
    // Index 0 is out of the recording's band (skipped), 1 is quiet, 2 has the carrier: the hit's index stays 2
    ListFixture fx({chan(700000), chan(50000), chan(100000)});
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    auto h = nextHit(lastSeq());
    ASSERT_TRUE(h.is_object()) << "notice " << telStr("notice");
    EXPECT_EQ(h["index"].get<int64_t>(), 2);
    EXPECT_NEAR(h["hz"].get<double>(), kCenter + 100000, 1.0);
}

// Review M1/M2: a channel whose own passband (USB: above its frequency) would leave the band is not reachable, and its
// mode is never applied to the radio
TEST(Scanner, UnreachableChannelLeavesTheRadiosMode) {
    REQUIRE_ENGINE();
    ListFixture fx(nlohmann::json::array({chan(511000, "USB", 2800)}));  // (one element: an explicit array)
    ASSERT_EQ(zse_set_value("Radio", "mode", "\"AM\""), ZSE_OK) << zse_last_error();
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(waitUntil([] { return telStr("notice") == "Scan stopped: none of the channels can be reached or all are locked out."; }))
        << "notice: " << telStr("notice");
    EXPECT_EQ(radioMode(), "AM");
}

// Live reproduction of the owner's report (0.2.0-beta.3: "I chose start 74 and end 76 but it just scans 74 and 74.3"):
// a real RTL-SDR at 2.4 MS/s, NFM, the owner's scanner settings. Runs only with ZEESDR_ALLOW_RTLSDR=1 (it opens the
// dongle; the source is stopped at the end). Prints a timeline of what the scanner publishes.
TEST(Scanner, LiveRtlRangeScanTimeline) {
    {
        char v[4] = {};
        if (!(GetEnvironmentVariableA("ZEESDR_ALLOW_RTLSDR", v, sizeof v) == 1 && v[0] == '1'))
            GTEST_SKIP() << "opens the RTL-SDR: run with ZEESDR_ALLOW_RTLSDR=1";
    }
    REQUIRE_ENGINE();
    struct Stop {
        ~Stop() {
            act("stop");
            zse_stop();
        }
    } stopAll;
    ASSERT_EQ(zse_select_source("RTL-SDR"), ZSE_OK) << zse_last_error();
    zse_set_value("source.RTL-SDR", "sampleRate", "\"2400000\"");
    ASSERT_EQ(zse_tune(73046250.0), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_set_value("Radio", "mode", "\"NFM\""), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_set_value("Radio", "squelchEnabled", "false"), ZSE_OK);
    EXPECT_EQ(set("vfo", "Radio"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(set("target", "range"), ZSE_OK);
    EXPECT_EQ(set("startHz", 74e6), ZSE_OK);
    EXPECT_EQ(set("stopHz", 76e6), ZSE_OK);
    EXPECT_EQ(set("stepHz", 100000.0), ZSE_OK);
    EXPECT_EQ(set("dwellMs", 250), ZSE_OK);
    EXPECT_EQ(set("lingerMs", 2000), ZSE_OK);
    EXPECT_EQ(set("levelMode", "squelch"), ZSE_OK);
    EXPECT_EQ(set("marginDb", 10.0), ZSE_OK);
    EXPECT_EQ(set("passbandRatio", 10.0), ZSE_OK);
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    std::this_thread::sleep_for(500ms);
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    std::string last;
    const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - t0 < 12s) {
        auto t = tel();
        double c = 0;
        int locked = 0;
        zse_get_center_frequency(&c, &locked);
        const std::string line = "centre " + std::to_string(c / 1e6) + " | " + t.dump();
        if (line != last) {
            std::printf("[ timeline ] %5lld ms  %s\n",
                        (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count(),
                        line.c_str());
            last = line;
        }
        std::this_thread::sleep_for(50ms);
    }
    std::fflush(stdout);
    EXPECT_GE(tel().value("passes", 0), 3) << "the scan keeps going through the range";
}

// Owner bug (0.2.0-beta.3), without hardware: a movable centre is simulated by playing a recording and unlocking the
// centre, so a tune moves the reported centre (the data stays the recording's). A 74-76 MHz range at 2.4 MS/s fits in
// one band: once placed, a pass examines every position without moving the centre, and "activity" says what it checks.
TEST(Scanner, MovableCentreRangeScanCoversTheRangeInOneView) {
    REQUIRE_ENGINE();
    const fs::path wav = moduletest::root() / "scan_noise_2m4_73046250Hz.wav";
    if (!fs::exists(wav)) {
        const uint32_t sr = 2400000;
        std::vector<std::complex<float>> s(sr);
        uint32_t seed = 777;
        auto noise = [&] {
            seed = seed * 1664525u + 1013904223u;
            return (static_cast<float>(seed >> 8) / 16777216.0f - 0.5f) * 0.004f;
        };
        for (auto& v : s) v = {noise(), noise()};
        zeesdr::test::writeIqWav(wav, s, sr, false);
    }
    struct Restore {
        ~Restore() {
            act("stop");
            zse_stop();
            zeesdr::vfos().setCenterLocked(true);  // the File source's own state
            set("vfo", "");
        }
    } restore;
    act("stop");
    ASSERT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_set_value("source.File", "float32", "false"), ZSE_OK);
    ASSERT_EQ(zse_set_value("source.File", "path", nlohmann::json(u8(wav)).dump().c_str()), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_set_value("Radio", "mode", "\"NFM\""), ZSE_OK);
    ASSERT_EQ(zse_set_value("Radio", "squelchEnabled", "false"), ZSE_OK);
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    zeesdr::vfos().setCenterLocked(false);  // now it behaves like a live radio
    ASSERT_EQ(zse_tune(73046250.0), ZSE_OK) << zse_last_error();
    EXPECT_EQ(set("vfo", "Radio"), ZSE_OK);
    EXPECT_EQ(set("target", "range"), ZSE_OK);
    EXPECT_EQ(set("startHz", 74e6), ZSE_OK);
    EXPECT_EQ(set("stopHz", 76e6), ZSE_OK);
    EXPECT_EQ(set("stepHz", 100000.0), ZSE_OK);
    EXPECT_EQ(set("dwellMs", 50), ZSE_OK);
    EXPECT_EQ(set("lingerMs", 0), ZSE_OK);
    EXPECT_EQ(set("levelMode", "auto"), ZSE_OK);
    EXPECT_EQ(set("marginDb", 10.0), ZSE_OK);
    EXPECT_EQ(set("passbandRatio", 10.0), ZSE_OK);
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    ASSERT_TRUE(waitUntil([] {
        auto t = tel();
        return t.value("passes", 0) >= 3;
    }, 30s)) << tel().dump();
    char out[4096];
    size_t n = 0;
    const zse_status hs = zse_call(kOwner, "_test", R"({"coverage":true})", out, sizeof out, &n);
    if (hs == ZSE_ERR_NOT_FOUND) GTEST_SKIP() << "Release build: no test hooks";
    ASSERT_EQ(hs, ZSE_OK) << zse_last_error();
    const auto cov = nlohmann::json::parse(out);
    EXPECT_EQ(cov["centres"], 0) << "a pass over a range that fits in the band never moves the centre: " << cov.dump();
    for (int k = 0; k <= 20; k++) {
        const double hz = 74e6 + k * 1e5;
        bool seen = false;
        for (const auto& r : cov["ranges"]) seen = seen || (hz >= r[0].get<double>() - 1 && hz <= r[1].get<double>() + 1);
        EXPECT_TRUE(seen) << "position " << hz << " was not examined in the last pass: " << cov.dump();
    }
    EXPECT_EQ(tel().value("activity", std::string()), "Checking 74.000\xE2\x80\x93" "76.000 MHz for signals\xE2\x80\xA6");
    EXPECT_EQ(tel().value("state", std::string()), "scanning");
}

// Live check for the owner's report "I see signals that don't get picked up": what the automatic level is on real
// signals, per position, at the owner's settings (RTL-SDR 2.4 MS/s, gain 29.7 dB, FFT 65536). Prints a table; runs only
// with ZEESDR_ALLOW_RTLSDR=1.
TEST(Scanner, LiveLevelsOnRealSignals) {
    {
        char v[4] = {};
        if (!(GetEnvironmentVariableA("ZEESDR_ALLOW_RTLSDR", v, sizeof v) == 1 && v[0] == '1'))
            GTEST_SKIP() << "opens the RTL-SDR: run with ZEESDR_ALLOW_RTLSDR=1";
    }
    REQUIRE_ENGINE();
    struct Stop {
        ~Stop() { zse_stop(); }
    } stopAll;
    ASSERT_EQ(zse_select_source("RTL-SDR"), ZSE_OK) << zse_last_error();
    zse_set_value("source.RTL-SDR", "sampleRate", "\"2400000\"");
    zse_set_value("source.RTL-SDR", "gainMode", "\"manual\"");
    zse_set_value("source.RTL-SDR", "gain", "29.7");
    zse_set_value("core", "fftSize", "65536");
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    struct Band {
        const char* what;
        double centre, start, stop, step, bw, ratio;
    };
    for (const Band& b : {Band{"FM broadcast (WFM 150 kHz)", 98.0e6, 96.9e6, 99.1e6, 100e3, 150e3, 10},
                          Band{"VOR (AM 15 kHz)", 114.0e6, 112.9e6, 115.1e6, 50e3, 15e3, 19},
                          Band{"Airband (AM 15 kHz)", 119.5e6, 118.4e6, 120.6e6, 25e3, 15e3, 10}}) {
        ASSERT_EQ(zse_tune(b.centre), ZSE_OK) << zse_last_error();
        std::this_thread::sleep_for(800ms);
        const zse_fft_ring* r = zeesdr::fftRing().header();
        std::vector<float> buf;
        zse_fft_slot_header hdr{};
        ASSERT_TRUE(zeesdr::FftRing::readFrom(r, r->write_seq, buf, hdr));
        const zeesdr::scan::Frame f{buf.data(), hdr.bins, hdr.center_hz, hdr.sample_rate};
        const double width = b.bw * b.ratio / 100;
        const float floorDb = zeesdr::scan::noiseFloor(std::span<const float>(f.bins, f.count));
        const float noisePeak = zeesdr::scan::expectedNoisePeak(floorDb, zeesdr::scan::binsIn(f, width));
        const size_t nb = zeesdr::scan::binsIn(f, width);
        const float l16 = zeesdr::scan::autoLevel(floorDb, nb, 16), l18 = zeesdr::scan::autoLevel(floorDb, nb, 18);
        std::printf("[ levels   ] %s: centre %.3f MHz, %u bins, floor %.1f dB, noise peak %.1f dB (+%.1f); level now m16 %.1f, "
                    "m18 %.1f; before m10 %.1f\n",
                    b.what, hdr.center_hz / 1e6, hdr.bins, floorDb, noisePeak, noisePeak - floorDb, l16, l18, noisePeak + 10);
        for (double hz = b.start; hz <= b.stop + 1; hz += b.step) {
            const double pk = zeesdr::scan::peakIn(f, hz - width / 2, hz + width / 2);
            if (pk > floorDb + 6)
                std::printf("[ levels   ]   %.3f MHz peak %.1f dB (floor +%.1f)%s%s\n", hz / 1e6, pk, pk - floorDb,
                            pk >= l16 ? "  found (m16)" : "", pk >= noisePeak + 10 ? "  found before (m10)" : "");
        }
    }
    std::fflush(stdout);
}
