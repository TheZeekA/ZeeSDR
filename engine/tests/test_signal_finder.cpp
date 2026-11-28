// SPDX-License-Identifier: GPL-3.0-or-later
// Signal Finder module (engine/zeesdr_modules/signal_finder, Phase 5a Task 2) against the shared module engine. The File
// source plays a 1.024 MS/s recording at 100 MHz with one carrier at +200 kHz and faint noise, the same recording the app
// tests and the self-test use (IqWavWriter: amplitude 0.4, noise sigma 0.013 per component, 16-bit). Every test leaves the
// finder off and the source stopped.
//
// Deviations from the plan text, because this engine has no way to do them: a recording's centre cannot be retuned and
// the engine has no "visibility off" switch, so the Debug-only "_test" method of the module carries two hooks
// (centreShiftHz: added to every frame's centre as the worker sees it; ignoreFrames: the worker behaves as if no frame
// arrives).
#include "module_env.h"
#include "support/iq_wav.h"
#include <zeesdr/config_repair.h>
#include <zeesdr/settings/lint.h>
#include <zeesdr/settings/registry.h>
#include <cmath>
#include <complex>
#include <functional>
#include <random>

using namespace abitest;
using namespace std::chrono_literals;

namespace {

constexpr const char* kOwner = "Signal Finder";
constexpr double kCenter = 100e6;
constexpr double kCarrier = kCenter + 200e3;

// "EnabledPersistsAcrossInit" needs a config whose Signal Finder is already enabled when the engine starts (the engine is
// one-shot per process: ctest runs each test in its own process, the same trick the pager tests use)
bool g_persistRun = false;
const bool g_pre = moduletest::onPreInit([](const fs::path& configDir) {
    if (::testing::GTEST_FLAG(filter) != "SignalFinder.EnabledPersistsAcrossInit") return;
    g_persistRun = true;
    nlohmann::json conf = zeesdr::config::defaultConfig();
    conf["moduleInstances"]["Signal Finder"]["enabled"] = true;
    std::ofstream f(configDir / "config.json", std::ios::binary);
    f << conf.dump();
});

const fs::path& recording() {
    static const fs::path p = [] {
        const fs::path path = moduletest::root() / "finder_100000000Hz.wav";
        const uint32_t sr = 1024000;
        std::vector<std::complex<float>> s(static_cast<size_t>(sr) * 2);
        std::mt19937 rng(0x2E5DA7);
        std::normal_distribution<float> gauss(0.0f, 0.013f);
        const double step = 6.283185307179586 * 200000.0 / sr;
        for (size_t i = 0; i < s.size(); i++) {
            const double ph = std::fmod(step * static_cast<double>(i), 6.283185307179586);
            s[i] = {static_cast<float>(0.4 * std::cos(ph)) + gauss(rng), static_cast<float>(0.4 * std::sin(ph)) + gauss(rng)};
        }
        zeesdr::test::writeIqWav(path, s, sr, false);
        return path;
    }();
    return p;
}

nlohmann::json call(const char* method, const nlohmann::json& params = nlohmann::json::object(), zse_status* status = nullptr) {
    const std::string p = params.dump();
    std::string buf(1 << 14, '\0');
    size_t needed = 0;
    zse_status s = zse_call(kOwner, method, p.c_str(), buf.data(), buf.size(), &needed);
    if (s == ZSE_ERR_BUFFER_TOO_SMALL) {
        buf.assign(needed + 64, '\0');
        s = zse_call(kOwner, method, p.c_str(), buf.data(), buf.size(), &needed);
    }
    if (status) *status = s;
    return s == ZSE_OK ? nlohmann::json::parse(buf.c_str(), nullptr, false) : nlohmann::json();
}

nlohmann::json signals() {
    zse_status s;
    auto j = call("signals", {}, &s);
    EXPECT_EQ(s, ZSE_OK) << zse_last_error();
    return j.is_object() ? j : nlohmann::json::object();
}

// The "_test" method exists only in Debug builds (a Release engine has no test hooks, by design), so the Release run of
// this suite checks everything it can through the public methods and skips what needs a hook.
bool hooksPresent() {
    static const bool present = [] {
        zse_status s = ZSE_OK;
        call("_test", nlohmann::json::object(), &s);
        return s == ZSE_OK;
    }();
    return present;
}

nlohmann::json testHook(const nlohmann::json& p = nlohmann::json::object()) {
    if (!hooksPresent()) return nlohmann::json::object();
    zse_status s;
    auto j = call("_test", p, &s);
    EXPECT_EQ(s, ZSE_OK) << zse_last_error();
    return j.is_object() ? j : nlohmann::json::object();
}

// The worker-thread count (hooks only); without hooks, nothing is checked.
void expectWorkers(int n, const char* why = "") {
    if (hooksPresent()) EXPECT_EQ(testHook().value("threads", -1), n) << why;
}
#define REQUIRE_HOOKS() \
    if (!hooksPresent()) GTEST_SKIP() << "needs the Debug-only \"_test\" method of the module"

std::string telState() {
    std::string buf(1024, '\0');
    for (int i = 0; i < 10; i++) {
        size_t needed = 0;
        const zse_status s = zse_get_telemetry(kOwner, buf.data(), buf.size(), &needed);
        if (s == ZSE_OK) {
            auto t = nlohmann::json::parse(buf.c_str(), nullptr, false);
            return t.is_object() && t.contains("state") && t["state"].is_string() ? t["state"].get<std::string>() : std::string();
        }
        if (s != ZSE_ERR_BUFFER_TOO_SMALL) break;
        buf.assign(needed + 64, '\0');
    }
    return {};
}

bool waitUntil(const std::function<bool()>& pred, std::chrono::milliseconds timeout = 8s) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(25ms);
    }
    return pred();
}

zse_status setValue(const char* key, const nlohmann::json& v) { return zse_set_value(kOwner, key, v.dump().c_str()); }
bool enabledInList() {
    auto mods = fetchJson([](char* b, size_t c, size_t* n) { return zse_list_modules(b, c, n); });
    for (const auto& m : mods)
        if (m.contains("instanceInfo"))
            for (const auto& i : m["instanceInfo"])
                if (i.value("name", std::string()) == kOwner) return i.value("enabled", true);
    ADD_FAILURE() << "no Signal Finder instance";
    return true;
}

// Plays the recording; on destruction stops the source and leaves the finder off with its defaults and no test hooks.
struct Fixture {
    Fixture() {
        EXPECT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_stop(), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("source.File", "float32", "false"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("source.File", "path", nlohmann::json(u8(recording())).dump().c_str()), ZSE_OK) << zse_last_error();
    }
    ~Fixture() {
        testHook({{"ignoreFrames", false}, {"centreShiftHz", 0.0}});
        zse_enable_instance(kOwner, 0);
        zse_stop();
        setValue("thresholdDb", 8.0);
        setValue("maxSignals", 32);
        setValue("holdMs", 3000);
    }
    void start() { ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error(); }
    static void enable() { ASSERT_EQ(zse_enable_instance(kOwner, 1), ZSE_OK) << zse_last_error(); }
};

// An active signal near the carrier, from a signals reply (null if none)
nlohmann::json carrierIn(const nlohmann::json& reply, double hz = kCarrier) {
    if (!reply.contains("signals")) return nullptr;
    for (const auto& s : reply["signals"])
        if (s.value("active", false) && std::fabs(s.value("hz", 0.0) - hz) < 2000) return s;
    return nullptr;
}

}  // namespace

TEST(SignalFinder, DisabledStartsNothing) {
    REQUIRE_ENGINE();
    Fixture fx;
    EXPECT_FALSE(enabledInList());
    if (hooksPresent()) {
        auto t = testHook();
        EXPECT_EQ(t.value("threads", -1), 0);
        EXPECT_EQ(t.value("runningBlocks", -1), 0);
    }
    EXPECT_EQ(telState(), "off");
    auto s = signals();
    EXPECT_EQ(s["seq"], 0);
    ASSERT_TRUE(s["signals"].is_array());
    EXPECT_TRUE(s["signals"].empty());
    fx.enable();
    EXPECT_TRUE(enabledInList());
    expectWorkers(1);
    EXPECT_NE(telState(), "off");
    EXPECT_EQ(zse_enable_instance(kOwner, 1), ZSE_OK) << "enabling twice is fine";
    expectWorkers(1, "idempotent: still one worker");
    ASSERT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK);
    expectWorkers(0);
    EXPECT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK) << "disabling twice is fine";
    EXPECT_EQ(telState(), "off");
    EXPECT_TRUE(signals()["signals"].empty());
}

TEST(SignalFinder, FindsCarrierInFile) {
    REQUIRE_ENGINE();
    Fixture fx;
    fx.enable();
    fx.start();
    nlohmann::json found, last;
    ASSERT_TRUE(waitUntil([&] {
        last = signals();
        found = carrierIn(last);
        return !found.is_null();
    }, 5s)) << "last reply: " << last.dump();
    EXPECT_GT(found.value("snrDb", 0.0), 15.0);
    EXPECT_GT(found.value("id", 0), 0);
    EXPECT_GT(found.value("bandwidthHz", 0.0), 0.0);
    EXPECT_GE(found.value("ageMs", -1), 0);
    EXPECT_GT(last["seq"].get<int>(), 0) << "the doorbell rang at least once";
    EXPECT_EQ(last["centerHz"], kCenter);
    EXPECT_EQ(last["sampleRate"], 1024000.0);
    EXPECT_TRUE(last["noiseFloorDb"].is_number());
    EXPECT_EQ(telState(), "finding");
    // sorted by hz, at most 64
    double prev = -1;
    for (const auto& s : last["signals"]) {
        EXPECT_GT(s["hz"].get<double>(), prev);
        prev = s["hz"].get<double>();
    }
    EXPECT_LE(last["signals"].size(), 64u);
}

TEST(SignalFinder, RetuneResets) {
    REQUIRE_ENGINE();
    REQUIRE_HOOKS();
    Fixture fx;
    fx.enable();
    fx.start();
    ASSERT_TRUE(waitUntil([&] { return !carrierIn(signals()).is_null(); }, 5s));
    const int before = signals()["seq"].get<int>();
    testHook({{"centreShiftHz", 500000.0}});
    // the list is emptied at once (the doorbell rings), then the carrier is found again where it is relative to the new centre
    ASSERT_TRUE(waitUntil([&] { return signals()["seq"].get<int>() > before; }, 3s));
    ASSERT_TRUE(waitUntil([&] {
        auto s = signals();
        if (s["centerHz"] != kCenter + 500000.0) return false;
        for (const auto& sig : s["signals"])
            if (std::fabs(sig["hz"].get<double>() - (kCarrier + 500000.0)) > 2000) return false;  // nothing from the old centre
        return !carrierIn(s, kCarrier + 500000.0).is_null();
    }, 6s));
}

TEST(SignalFinder, PausedWithoutFrames) {
    REQUIRE_ENGINE();
    REQUIRE_HOOKS();
    Fixture fx;
    fx.enable();
    fx.start();
    ASSERT_TRUE(waitUntil([&] { return telState() == "finding"; }, 5s));
    testHook({{"ignoreFrames", true}});
    EXPECT_TRUE(waitUntil([&] { return telState() == "paused"; }, 2s));
    testHook({{"ignoreFrames", false}});
    EXPECT_TRUE(waitUntil([&] { return telState() == "finding"; }, 3s));
}

TEST(SignalFinder, WaitingWhileSourceStopped) {
    REQUIRE_ENGINE();
    Fixture fx;
    fx.enable();
    EXPECT_TRUE(waitUntil([&] { return telState() == "waiting"; }, 2s));
    EXPECT_TRUE(signals()["signals"].empty());
    fx.start();
    ASSERT_TRUE(waitUntil([&] { return !carrierIn(signals()).is_null(); }, 5s));
    ASSERT_EQ(zse_stop(), ZSE_OK);
    EXPECT_TRUE(waitUntil([&] { return telState() == "waiting"; }, 2s));
    EXPECT_TRUE(waitUntil([&] { return signals()["signals"].empty(); }, 2s)) << "the list goes with the source";
}

TEST(SignalFinder, EnabledPersistsAcrossInit) {
    REQUIRE_ENGINE();
    if (!g_persistRun) GTEST_SKIP() << "needs its own process (ctest runs it so): the engine starts with Signal Finder enabled in its config";
    // Unlike a decoder, the finder keeps its on state through a restart (the config said enabled)
    // Polled, not asserted at once: the instance's enabled flag and its worker settle on the engine's post-init pass, which a
    // loaded machine can delay (this test failed once under a full ctest -j 2 and passed 5/5 alone)
    EXPECT_TRUE(waitUntil([&] { return enabledInList(); }, 10s));
    if (hooksPresent()) EXPECT_TRUE(waitUntil([&] { return testHook().value("threads", -1) == 1; }, 10s));
    ASSERT_EQ(zse_select_source("File"), ZSE_OK);
    ASSERT_EQ(zse_set_value("source.File", "float32", "false"), ZSE_OK);
    ASSERT_EQ(zse_set_value("source.File", "path", nlohmann::json(u8(recording())).dump().c_str()), ZSE_OK);
    ASSERT_EQ(zse_start(), ZSE_OK);
    // 20 s, not 5 s: this is the process's first start of the source (cold Debug FFT and ring allocation) on a loaded runner
    EXPECT_TRUE(waitUntil([&] { return !carrierIn(signals()).is_null(); }, 20s)) << "finding resumes";
    zse_enable_instance(kOwner, 0);
    zse_stop();
}

TEST(SignalFinder, ToggleWhileStreamingNoDeadlock) {
    REQUIRE_ENGINE();
    Fixture fx;
    fx.start();
    std::mt19937 rng(7);
    for (int i = 0; i < 30; i++) {
        ASSERT_EQ(zse_enable_instance(kOwner, 1), ZSE_OK) << zse_last_error();
        std::this_thread::sleep_for(std::chrono::milliseconds(rng() % 400));
        (void)signals();
        ASSERT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK) << zse_last_error();
        if (i % 3 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(rng() % 100));
    }
    expectWorkers(0);
    EXPECT_EQ(telState(), "off");
}

TEST(SignalFinder, DeleteWhileRunningHardRule) {
    REQUIRE_ENGINE();
    Fixture fx;
    fx.enable();
    fx.start();
    ASSERT_TRUE(waitUntil([&] { return telState() == "finding"; }, 5s));
    ASSERT_EQ(zse_delete_instance(kOwner), ZSE_OK) << zse_last_error();
    zse_status s;
    call("signals", {}, &s);
    EXPECT_NE(s, ZSE_OK) << "the instance is gone";
    ASSERT_EQ(zse_create_instance("signal_finder", kOwner), ZSE_OK) << zse_last_error();
    if (hooksPresent()) EXPECT_GE(testHook().value("threads", -1), 0);
    EXPECT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK);
    expectWorkers(0);
}

TEST(SignalFinder, SettingsValidated) {
    REQUIRE_ENGINE();
    Fixture fx;
    EXPECT_EQ(setValue("thresholdDb", 2.0), ZSE_ERR_OUT_OF_RANGE);
    EXPECT_EQ(setValue("thresholdDb", 31.0), ZSE_ERR_OUT_OF_RANGE);
    EXPECT_EQ(setValue("maxSignals", 65), ZSE_ERR_OUT_OF_RANGE);
    EXPECT_EQ(setValue("maxSignals", 0), ZSE_ERR_OUT_OF_RANGE);
    EXPECT_EQ(setValue("holdMs", -1), ZSE_ERR_OUT_OF_RANGE);
    EXPECT_EQ(setValue("holdMs", 30001), ZSE_ERR_OUT_OF_RANGE);
    EXPECT_EQ(setValue("thresholdDb", 12.0), ZSE_OK);
    EXPECT_EQ(moduletest::value(kOwner, "thresholdDb"), "12.0");
    EXPECT_EQ(setValue("maxSignals", 64), ZSE_OK);
    EXPECT_EQ(setValue("ignoreCentreSpike", false), ZSE_OK);
    EXPECT_EQ(setValue("ignoreCentreSpike", true), ZSE_OK);
}

TEST(SignalFinder, ThresholdChangeEmptiesTheList) {
    REQUIRE_ENGINE();
    Fixture fx;
    fx.enable();
    fx.start();
    ASSERT_TRUE(waitUntil([&] { return !carrierIn(signals()).is_null(); }, 5s));
    const int before = signals()["seq"].get<int>();
    ASSERT_EQ(setValue("thresholdDb", 10.0), ZSE_OK);
    EXPECT_TRUE(waitUntil([&] { return signals()["seq"].get<int>() > before; }, 3s)) << "the reset rings the doorbell";
    EXPECT_TRUE(waitUntil([&] { return !carrierIn(signals()).is_null(); }, 5s)) << "and the carrier is found again";
}

TEST(SignalFinder, DisableClearsAndRingsOnce) {
    REQUIRE_ENGINE();
    Fixture fx;
    fx.enable();
    fx.start();
    ASSERT_TRUE(waitUntil([&] { return !carrierIn(signals()).is_null(); }, 5s));
    const int before = signals()["seq"].get<int>();
    ASSERT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK);
    auto s = signals();
    EXPECT_TRUE(s["signals"].empty());
    EXPECT_EQ(s["seq"].get<int>(), before + 1) << "off: count 0, seq + 1";
    EXPECT_EQ(telState(), "off");
}

TEST(Lint, SignalFinderOwnerClean) {
    REQUIRE_ENGINE();
    const auto descs = zeesdr::settings().descriptors(kOwner);
    ASSERT_FALSE(descs.empty());
    for (const auto& e : zeesdr::lintOwner(kOwner, descs)) ADD_FAILURE() << e.key << ": " << e.message;
    for (const auto& d : descs) {
        EXPECT_EQ(d.tier, zeesdr::Tier::Advanced) << d.key;
        EXPECT_EQ(d.group, "Signal finder") << d.key;
    }
}
