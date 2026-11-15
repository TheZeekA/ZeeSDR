// SPDX-License-Identifier: GPL-3.0-or-later
// rtl_sdr_source module (engine/sdrpp/source_modules/rtl_sdr_source) against the shared module engine
// (module_env.h). There is no dongle on the build machine: everything here runs without hardware except
// LiveReceives, which needs ZEESDR_HW_RTLSDR=1 and a dongle.
#define _CRT_SECURE_NO_WARNINGS
#include "module_env.h"
#include <device_list.h>     // module-private headers, see tests/CMakeLists.txt
#include <overload_meter.h>
#include <zeesdr/settings/lint.h>
#include <zeesdr/settings/registry.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <thread>

using namespace abitest;
using namespace std::chrono_literals;

namespace {

constexpr const char* kOwner = "source.RTL-SDR";

// A config as an older or hand-edited install could leave behind (upstream's own default is "device": 0): the module
// must still load.
const bool g_preInit = moduletest::onPreInit([](const fs::path& configDir) {
    std::ofstream cfg(configDir / "rtl_sdr_config.json", std::ios::binary);
    cfg << R"({"device":0,"devices":[1,2,3]})";
});

zse_status setValue(const char* key, const std::string& json) { return zse_set_value(kOwner, key, json.c_str()); }

bool hasDongle() {
    for (const auto& d : zeesdr::settings().descriptors(kOwner))
        if (d.key == "device") return !d.options.empty() && !d.options[0].value.empty();
    return false;
}

// The engine is shared by all module tests: put every setting a test changed back when it ends.
struct RestoreSettings {
    std::vector<std::pair<std::string, std::string>> saved;
    RestoreSettings() {
        for (const auto& d : zeesdr::settings().descriptors(kOwner)) {
            if (d.type == zeesdr::SettingType::Action || d.key == "device") continue;
            saved.emplace_back(d.key, moduletest::value(kOwner, d.key.c_str()));
        }
    }
    ~RestoreSettings() {
        // gainMode first, then the rest; every value was valid when saved
        for (const auto& [k, v] : saved)
            if (k == "gainMode") zse_set_value(kOwner, k.c_str(), v.c_str());
        for (const auto& [k, v] : saved)
            if (k != "gainMode") zse_set_value(kOwner, k.c_str(), v.c_str());
    }
};

struct StopOnExit {
    ~StopOnExit() { zse_stop(); }
};

int64_t load(const volatile int64_t& v) { return std::atomic_ref<const volatile int64_t>(v).load(); }

template <class Pred>
bool waitUntil(Pred p, std::chrono::milliseconds timeout = 2000ms) {
    const auto end = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < end) {
        if (p()) return true;
        std::this_thread::sleep_for(10ms);
    }
    return p();
}

zeesdr::SettingDescriptor find(const std::string& key) {
    for (const auto& d : zeesdr::settings().descriptors(kOwner))
        if (d.key == key) return d;
    ADD_FAILURE() << "no descriptor " << key;
    return {};
}

}  // namespace

TEST(RtlSdrSource, ModuleLoadsEvenWithBrokenConfig) {
    REQUIRE_ENGINE();
    nlohmann::json mods = fetchJson([](char* b, size_t c, size_t* n) { return zse_list_modules(b, c, n); });
    auto it = std::find_if(mods.begin(), mods.end(), [](const nlohmann::json& m) { return m.value("name", "") == "rtl_sdr_source"; });
    ASSERT_NE(it, mods.end()) << mods.dump();
    EXPECT_TRUE((*it)["loaded"].get<bool>()) << mods.dump();
    nlohmann::json sources = fetchJson([](char* b, size_t c, size_t* n) { return zse_list_sources(b, c, n); });
    EXPECT_NE(std::find(sources.begin(), sources.end(), "RTL-SDR"), sources.end()) << sources.dump();
}

TEST(RtlSdrSource, SchemaLintClean) {
    REQUIRE_ENGINE();
    auto descs = zeesdr::settings().descriptors(kOwner);
    ASSERT_FALSE(descs.empty()) << "owner " << kOwner << " not registered";
    for (const auto& e : zeesdr::lintOwner(kOwner, descs)) ADD_FAILURE() << e.key << ": " << e.message;

    using zeesdr::SettingType;
    using zeesdr::Tier;
    struct Want { const char* key; SettingType type; Tier tier; };
    const Want want[] = {
        {"device", SettingType::Enum, Tier::Simple},         {"refresh", SettingType::Action, Tier::Simple},
        {"gainMode", SettingType::Enum, Tier::Simple},       {"gain", SettingType::Float, Tier::Simple},
        {"sampleRate", SettingType::Enum, Tier::Advanced},   {"directSampling", SettingType::Enum, Tier::Advanced},
        {"ppm", SettingType::Int, Tier::Advanced},           {"biasT", SettingType::Bool, Tier::Advanced},
        {"offsetTuning", SettingType::Bool, Tier::Advanced}, {"rtlAgc", SettingType::Bool, Tier::Advanced},
        {"tunerAgc", SettingType::Bool, Tier::Advanced},
    };
    EXPECT_EQ(descs.size(), std::size(want));
    for (const auto& w : want) {
        auto d = find(w.key);
        EXPECT_EQ(d.type, w.type) << w.key;
        EXPECT_EQ(d.tier, w.tier) << w.key;
    }
    EXPECT_EQ(find("gain").visibleWhen, "gainMode=='manual'");
    auto biasT = find("biasT");
    const std::string all = biasT.help.shortText + biasT.help.detail + biasT.help.effect + biasT.help.whenToChange;
    EXPECT_NE(all.find("Sends power up the antenna cable \u2014 only enable for powered antennas/LNAs."), std::string::npos) << all;
}

TEST(RtlSdrSource, DeviceOptionsAreKeysNotIndices) {
    REQUIRE_ENGINE();
    auto d = find("device");
    ASSERT_FALSE(d.options.empty());
    std::vector<std::string> seen;
    for (const auto& o : d.options) {
        EXPECT_EQ(std::count(seen.begin(), seen.end(), o.value), 0) << "duplicate option " << o.value;
        seen.push_back(o.value);
        EXPECT_FALSE(o.label.empty());
    }
    if (!hasDongle()) {
        EXPECT_EQ(d.options.size(), 1u);
        EXPECT_EQ(d.options[0].value, "");
        EXPECT_NE(d.options[0].label.find("No RTL-SDR"), std::string::npos) << d.options[0].label;
    }
    EXPECT_EQ(zse_invoke_action(kOwner, "refresh"), ZSE_OK) << zse_last_error();  // re-enumerates, never crashes
}

TEST(RtlSdrSource, StartWithoutDeviceFails) {
    REQUIRE_ENGINE();
    if (hasDongle()) GTEST_SKIP() << "a dongle is attached; this test needs none";
    StopOnExit stop;
    ASSERT_EQ(zse_select_source("RTL-SDR"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(zse_start(), ZSE_ERR_DEVICE);
    const std::string err = zse_last_error();
    EXPECT_NE(err.find("No RTL-SDR found"), std::string::npos) << err;
    EXPECT_NE(err.find("Zadig"), std::string::npos) << err;
    EXPECT_EQ(zse_stop(), ZSE_OK);
    // and again: still no crash, same message
    EXPECT_EQ(zse_start(), ZSE_ERR_DEVICE);
}

TEST(RtlSdrSource, GainRangeDefaultsAndSnapsToTable) {
    REQUIRE_ENGINE();
    if (hasDongle()) GTEST_SKIP() << "table comes from the attached device";
    RestoreSettings restore;
    auto g = find("gain");
    EXPECT_DOUBLE_EQ(g.min, 0.0);
    EXPECT_DOUBLE_EQ(g.max, 49.6);
    EXPECT_EQ(g.unit, "dB");

    EXPECT_EQ(setValue("gainMode", "\"manual\""), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setValue("gain", "30.0"), ZSE_OK) << zse_last_error();
    // 30.0 dB is not in the R820T table; the nearest entry is 29.7. The setting shows what the device really uses.
    // The handler rewrites the value, so the registry holds (and announced) the real step immediately
    EXPECT_EQ(moduletest::value(kOwner, "gain"), "29.7");
    EXPECT_EQ(setValue("gain", "60.0"), ZSE_ERR_OUT_OF_RANGE);  // outside the table range
    EXPECT_EQ(setValue("gain", "49.6"), ZSE_OK);
    EXPECT_EQ(moduletest::value(kOwner, "gain"), "49.6");
}

TEST(RtlSdrSource, GainModeAndTunerAgcStayInSync) {
    REQUIRE_ENGINE();
    RestoreSettings restore;
    ASSERT_EQ(setValue("gainMode", "\"manual\""), ZSE_OK) << zse_last_error();
    EXPECT_EQ(moduletest::value(kOwner, "tunerAgc"), "false");
    ASSERT_EQ(setValue("tunerAgc", "true"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(moduletest::value(kOwner, "gainMode"), "\"auto\"");
    ASSERT_EQ(setValue("gainMode", "\"manual\""), ZSE_OK);
    EXPECT_EQ(moduletest::value(kOwner, "tunerAgc"), "false");
}

TEST(RtlSdrSource, FlagsAndRatesAcceptedWithoutDevice) {
    REQUIRE_ENGINE();
    RestoreSettings restore;
    EXPECT_EQ(setValue("sampleRate", "\"1024000\""), ZSE_OK) << zse_last_error();
    EXPECT_EQ(moduletest::value(kOwner, "sampleRate"), "\"1024000\"");
    EXPECT_EQ(setValue("sampleRate", "\"12345\""), ZSE_ERR_OUT_OF_RANGE);
    EXPECT_EQ(setValue("ppm", "-35"), ZSE_OK);
    EXPECT_EQ(setValue("ppm", "2000000"), ZSE_ERR_OUT_OF_RANGE);
    EXPECT_EQ(setValue("directSampling", "\"Q\""), ZSE_OK);
    EXPECT_EQ(setValue("directSampling", "\"off\""), ZSE_OK);
    EXPECT_EQ(setValue("biasT", "false"), ZSE_OK);
    EXPECT_EQ(setValue("offsetTuning", "true"), ZSE_OK);
    EXPECT_EQ(setValue("offsetTuning", "false"), ZSE_OK);
    EXPECT_EQ(setValue("rtlAgc", "true"), ZSE_OK);
    EXPECT_EQ(setValue("rtlAgc", "false"), ZSE_OK);
    EXPECT_EQ(setValue("sampleRate", "\"2400000\""), ZSE_OK);
}

TEST(RtlSdrSource, GainSnapIsAnnouncedOnce) {
    REQUIRE_ENGINE();
    if (hasDongle()) GTEST_SKIP() << "table comes from the attached device";
    RestoreSettings restore;
    ASSERT_EQ(setValue("gainMode", "\"manual\""), ZSE_OK);
    ASSERT_EQ(setValue("gain", "0.0"), ZSE_OK);
    std::vector<double> seen;
    auto id = zeesdr::settings().onValueChanged.subscribe([&](const std::pair<std::string, std::string>& kv) {
        if (kv.first == kOwner && kv.second == "gain") seen.push_back(zeesdr::settings().get(kOwner, "gain")->get<double>());
    });
    ASSERT_EQ(setValue("gain", "20.0"), ZSE_OK);
    zeesdr::settings().onValueChanged.unsubscribe(id);
    ASSERT_EQ(seen.size(), 1u);
    EXPECT_DOUBLE_EQ(seen[0], 19.7);  // nearest table entry to 20.0 (not 20.0 itself)
}

TEST(RtlSdrSource, LiveReceives) {
    const char* hw = std::getenv("ZEESDR_HW_RTLSDR");
    if (!hw || std::string(hw) != "1") GTEST_SKIP() << "set ZEESDR_HW_RTLSDR=1 with a dongle attached";
    REQUIRE_ENGINE();
    StopOnExit stop;
    ASSERT_EQ(zse_select_source("RTL-SDR"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_tune(100e6), ZSE_OK) << zse_last_error();
    const zse_fft_ring* ring = nullptr;
    ASSERT_EQ(zse_fft_attach(&ring), ZSE_OK);
    const int64_t before = load(ring->write_seq);
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(waitUntil([&] { return load(ring->write_seq) > before + 2; }, 2000ms)) << "no FFT frames within 2 s";
    EXPECT_EQ(zse_stop(), ZSE_OK);
}

// ---- OverloadMeter (the clipping detector run by the sample worker) ----

namespace {
// `pairs` I/Q samples of which the first `clipped` are at full scale
std::vector<uint8_t> block(size_t pairs, size_t clipped) {
    std::vector<uint8_t> b(pairs * 2, 128);
    for (size_t i = 0; i < clipped; i++) b[2 * i] = (i % 2) ? 255 : 0;
    return b;
}
}  // namespace

TEST(OverloadMeter, QuietSignalNeverReports) {
    zeesdr::OverloadMeter m;
    m.reset(1000000);  // 100 ms = 100000 samples
    auto b = block(50000, 0);
    for (int i = 0; i < 20; i++) EXPECT_FALSE(m.process(b.data(), b.size(), i * 0.05).has_value());
}

TEST(OverloadMeter, ReportsOnlyWhenMoreThanOnePercentClips) {
    zeesdr::OverloadMeter m;
    m.reset(1000000);
    auto exactly = block(100000, 1000);  // exactly 1%: not over
    EXPECT_FALSE(m.process(exactly.data(), exactly.size(), 0.1).has_value());
    auto over = block(100000, 1001);
    auto r = m.process(over.data(), over.size(), 0.2);
    ASSERT_TRUE(r.has_value());
    EXPECT_TRUE(r->overloaded);
    EXPECT_NEAR(r->fraction, 0.01001, 1e-6);
}

TEST(OverloadMeter, WindowIsHundredMilliseconds) {
    zeesdr::OverloadMeter m;
    m.reset(2400000);                // 240000 samples per window
    auto b = block(100000, 100000);  // all clipped
    EXPECT_FALSE(m.process(b.data(), b.size(), 0.0).has_value());
    EXPECT_FALSE(m.process(b.data(), b.size(), 0.04).has_value());  // 200000 < 240000
    auto r = m.process(b.data(), b.size(), 0.08);                    // 300000 >= 240000
    ASSERT_TRUE(r.has_value());
    EXPECT_NEAR(r->fraction, 1.0, 1e-9);
}

TEST(OverloadMeter, ThrottledToOnePerSecondThenClearedOnce) {
    zeesdr::OverloadMeter m;
    m.reset(1000000);
    auto over = block(100000, 50000);
    auto quiet = block(100000, 0);
    int overloadedEvents = 0, clearedEvents = 0;
    double t = 0;
    for (int i = 0; i < 35; i++, t += 0.1) {  // 3.5 s of continuous overload
        auto r = m.process(over.data(), over.size(), t);
        if (r) (r->overloaded ? overloadedEvents : clearedEvents)++;
    }
    EXPECT_EQ(overloadedEvents, 4);  // t = 0, 1.0, 2.0, 3.0
    EXPECT_EQ(clearedEvents, 0);
    int cleared = 0;
    for (int i = 0; i < 10; i++, t += 0.1) {
        auto r = m.process(quiet.data(), quiet.size(), t);
        if (r) {
            EXPECT_FALSE(r->overloaded);
            EXPECT_EQ(r->fraction, 0.0);
            cleared++;
        }
    }
    EXPECT_EQ(cleared, 1);
}

TEST(OverloadMeter, FlickeringDoesNotFlood) {
    zeesdr::OverloadMeter m;
    m.reset(1000000);
    auto over = block(100000, 50000);
    auto quiet = block(100000, 0);
    int events = 0;
    double t = 0;
    for (int i = 0; i < 100; i++, t += 0.1) {  // over/quiet alternating windows for 10 s
        auto& b = (i % 2) ? quiet : over;
        if (m.process(b.data(), b.size(), t)) events++;
    }
    EXPECT_LE(events, 12);  // at most one overloaded per second, and cleared needs 3 quiet windows
}

TEST(OverloadMeter, AbsurdSampleRatesAndOddLengthsAreSafe) {
    zeesdr::OverloadMeter m;
    uint8_t one[3] = {0, 255, 7};
    for (double sr : {0.0, -5.0, 1e300, 0.5}) {
        m.reset(sr);
        m.process(one, 3, 0);  // odd length: the trailing byte is ignored
        m.process(one, 0, 0);
    }
    SUCCEED();
}

// ---- choosing the device at start (device_list.h) ----

namespace {
using zeesdr::RtlDevInfo;
RtlDevInfo ident(const char* key) { return {key, key, true}; }
RtlDevInfo busy(int i) { return {"index:" + std::to_string(i), "RTL-SDR (unreadable)", false}; }
}  // namespace

TEST(DeviceChoice, NothingPluggedIn) {
    auto c = zeesdr::chooseForStart({}, "");
    EXPECT_EQ(c.index, -1);
    EXPECT_NE(c.error.find("No RTL-SDR found"), std::string::npos);
    EXPECT_NE(c.error.find("Zadig"), std::string::npos);
    EXPECT_EQ(zeesdr::chooseForStart({}, "00000001").index, -1);  // a saved serial does not change that
}

TEST(DeviceChoice, SelectedPresentOrFirstIdentified) {
    std::vector<RtlDevInfo> devs = {busy(0), ident("AAA"), ident("BBB")};
    EXPECT_EQ(zeesdr::chooseForStart(devs, "BBB").index, 2);
    EXPECT_EQ(zeesdr::chooseForStart(devs, "BBB").error, "");
    EXPECT_EQ(zeesdr::chooseForStart(devs, "").index, 1);  // nothing chosen: first identified, not the busy one
    EXPECT_EQ(zeesdr::chooseForStart({busy(0)}, "").index, 0);
}

TEST(DeviceChoice, SavedSerialMissingButUnidentifiedDeviceMeansInUse) {
    auto c = zeesdr::chooseForStart({busy(0)}, "00000001");
    EXPECT_EQ(c.index, -1);
    EXPECT_NE(c.error.find("in use by another program"), std::string::npos) << c.error;
    EXPECT_NE(c.error.find("Close it and press Start again"), std::string::npos) << c.error;
    EXPECT_EQ(c.error.find("Plug it back in"), std::string::npos) << "wrong advice for a busy dongle";
}

TEST(DeviceChoice, SavedSerialMissingAmongIdentifiedDevicesMeansNotConnected) {
    auto c = zeesdr::chooseForStart({ident("AAA")}, "00000001");
    EXPECT_EQ(c.index, -1);
    EXPECT_NE(c.error.find("00000001"), std::string::npos) << c.error;
    EXPECT_NE(c.error.find("not connected"), std::string::npos) << c.error;
}
