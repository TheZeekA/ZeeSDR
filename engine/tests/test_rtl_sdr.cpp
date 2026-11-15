// SPDX-License-Identifier: GPL-3.0-or-later
// rtl_sdr_source module (engine/sdrpp/source_modules/rtl_sdr_source) against the shared module engine
// (module_env.h). There is no dongle on the build machine: everything here runs without hardware except
// LiveReceives, which needs ZEESDR_HW_RTLSDR=1 and a dongle.
#define _CRT_SECURE_NO_WARNINGS
#include "module_env.h"
#include <device_list.h>     // module-private headers, see tests/CMakeLists.txt
#include <device_loss.h>
#include <overload_meter.h>
#include <zeesdr/settings/lint.h>
#include <zeesdr/settings/registry.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>
#include <thread>

using namespace abitest;
using namespace std::chrono_literals;

namespace {

constexpr const char* kOwner = "source.RTL-SDR";

// The saved dongle is "00000001", which is not plugged in on the build machine (NotFoundDeviceEditsPersist,
// ReselectNotFoundIsNoop), with an FC0013-style gain below the default table's range (AbsentDeviceKeepsStoredGain).
// Broken configs (upstream's "device": 0, "devices" not an object) are covered by ConfigRepair.* on the helper.
constexpr const char* kSavedKey = "00000001";
const bool g_preInit = moduletest::onPreInit([](const fs::path& configDir) {
    std::ofstream cfg(configDir / "rtl_sdr_config.json", std::ios::binary);
    cfg << R"({"device":"00000001","devices":{"00000001":{"gainDb":-9.9}}})";
});

zse_status setValue(const char* key, const std::string& json) { return zse_set_value(kOwner, key, json.c_str()); }

// A dongle is attached when the device list has a real entry: not the "No RTL-SDR found" placeholder and not the
// saved-but-missing "(not found ...)" entry.
bool hasDongle() {
    for (const auto& d : zeesdr::settings().descriptors(kOwner)) {
        if (d.key != "device") continue;
        for (const auto& o : d.options)
            if (!o.value.empty() && o.label.find("(not found") == std::string::npos) return true;
        return false;
    }
    return false;
}

// The engine is shared by all module tests: put every setting a test changed back when it ends.
struct RestoreSettings {
    std::vector<std::pair<std::string, std::string>> saved;
    RestoreSettings() {
        for (const auto& d : zeesdr::settings().descriptors(kOwner)) {
            if (d.type == zeesdr::SettingType::Action || d.readOnly || d.key == "device") continue;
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

nlohmann::json readRtlConfig() {
    std::ifstream f(moduletest::root() / "config" / "rtl_sdr_config.json", std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return nlohmann::json::parse(text, nullptr, false);  // discarded (not an exception) while half written
}

}  // namespace

// First in this file (before any test edits the gain): loading the absent dongle's settings writes them back
// validated (sampleRate etc. appear in its entry), but its stored gain is left alone: the default table (0..49.6 dB)
// is not its tuner's, so -9.9 dB must not be snapped to 0.0 and saved.
TEST(RtlSdrSource, AbsentDeviceKeepsStoredGain) {
    REQUIRE_ENGINE();
    if (hasDongle()) GTEST_SKIP() << "needs the saved dongle to be absent";
    nlohmann::json last;
    const bool written = waitUntil([&] {
        last = readRtlConfig();
        return last.is_object() && last["devices"].is_object() && last["devices"][kSavedKey].is_object() &&
               last["devices"][kSavedKey].contains("sampleRate");
    }, 3000ms);
    ASSERT_TRUE(written) << "the module never wrote the device entry back: " << last.dump();
    const nlohmann::json& d = last["devices"][kSavedKey];
    ASSERT_TRUE(d.contains("gainDb") && d["gainDb"].is_number()) << d.dump();
    EXPECT_DOUBLE_EQ(d["gainDb"].get<double>(), -9.9) << d.dump();
    EXPECT_EQ(moduletest::value(kOwner, "gain"), "0.0");  // shown snapped to the default table
}

TEST(RtlSdrSource, ModuleLoadsAndRegistersSource) {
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
        {"tunerAgc", SettingType::Bool, Tier::Advanced},     {"overloadFraction", SettingType::Float, Tier::Simple},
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
        // Only the saved dongle, listed as not found (this suite's config saves one); without a saved dongle the
        // placeholder "No RTL-SDR found" would be the only option instead.
        EXPECT_EQ(d.options.size(), 1u);
        EXPECT_EQ(d.options[0].value, kSavedKey);
        EXPECT_NE(d.options[0].label.find("(not found"), std::string::npos) << d.options[0].label;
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

TEST(RtlSdrSource, OverloadFractionDescriptorIsReadOnly) {
    REQUIRE_ENGINE();
    auto d = find("overloadFraction");
    EXPECT_TRUE(d.readOnly);
    EXPECT_EQ(d.type, zeesdr::SettingType::Float);
    EXPECT_EQ(d.unit, "");
    EXPECT_DOUBLE_EQ(d.min, 0.0);
    EXPECT_DOUBLE_EQ(d.max, 1.0);
    EXPECT_EQ(d.group, "Signal level");
    EXPECT_EQ(d.help.shortText, "How much of the signal is clipping in the receiver. Above 0.01 means the gain is too high.");
    // Nothing is published while the source is not streaming
    nlohmann::json t = fetchJson([](char* b, size_t c, size_t* n) { return zse_get_telemetry(kOwner, b, c, n); });
    EXPECT_FALSE(t.contains("overloadFraction")) << t.dump();
}

// Edits made while the saved dongle is unplugged belong to that dongle: they are written to its config entry (and
// applied when it is opened), not dropped.
TEST(RtlSdrSource, NotFoundDeviceEditsPersist) {
    REQUIRE_ENGINE();
    if (hasDongle()) GTEST_SKIP() << "needs the saved dongle to be absent";
    ASSERT_EQ(moduletest::value(kOwner, "device"), std::string("\"") + kSavedKey + "\"");
    RestoreSettings restore;
    ASSERT_EQ(setValue("gainMode", "\"manual\""), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setValue("gain", "20"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(moduletest::value(kOwner, "gain"), "19.7");  // snapped to the default (R820T) table
    nlohmann::json last;
    const bool saved = waitUntil([&] {
        last = readRtlConfig();
        if (!last.is_object() || !last["devices"].is_object() || !last["devices"].contains(kSavedKey)) return false;
        const nlohmann::json& d = last["devices"][kSavedKey];
        return d.is_object() && d.value("tunerAgc", true) == false && d.contains("gainDb") && d["gainDb"].is_number() &&
               std::abs(d["gainDb"].get<double>() - 19.7) < 1e-9;
    }, 3000ms);
    EXPECT_TRUE(saved) << last.dump();
}

// Re-selecting the saved-but-missing dongle (the only "(not found)" option) is accepted and changes nothing.
TEST(RtlSdrSource, ReselectNotFoundIsNoop) {
    REQUIRE_ENGINE();
    if (hasDongle()) GTEST_SKIP() << "needs the saved dongle to be absent";
    RestoreSettings restore;
    ASSERT_EQ(setValue("gainMode", "\"manual\""), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setValue("gain", "29.7"), ZSE_OK) << zse_last_error();
    const auto optionsBefore = find("device").options.size();
    EXPECT_EQ(setValue("device", std::string("\"") + kSavedKey + "\""), ZSE_OK) << zse_last_error();
    EXPECT_EQ(moduletest::value(kOwner, "device"), std::string("\"") + kSavedKey + "\"");
    EXPECT_EQ(moduletest::value(kOwner, "gainMode"), "\"manual\"");
    EXPECT_EQ(moduletest::value(kOwner, "gain"), "29.7");
    EXPECT_EQ(find("device").options.size(), optionsBefore);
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

TEST(OverloadMeter, WindowFractionReportedOncePerWindow) {
    zeesdr::OverloadMeter m;
    m.reset(1000000);  // 100000 samples per window
    EXPECT_FALSE(m.takeWindowFraction().has_value());
    auto b = block(50000, 5000);  // 10% clipped
    m.process(b.data(), b.size(), 0.0);
    EXPECT_FALSE(m.takeWindowFraction().has_value());  // half a window
    m.process(b.data(), b.size(), 0.05);                // window complete
    m.process(b.data(), b.size(), 0.1);                 // half of the next one
    auto f = m.takeWindowFraction();
    ASSERT_TRUE(f.has_value());
    EXPECT_NEAR(*f, 0.1, 1e-9);
    EXPECT_FALSE(m.takeWindowFraction().has_value());  // once per window
    auto halfQuiet = block(50000, 0);
    m.process(halfQuiet.data(), halfQuiet.size(), 0.15);  // completes the second window: 5000 of 100000
    f = m.takeWindowFraction();
    ASSERT_TRUE(f.has_value());
    EXPECT_NEAR(*f, 0.05, 1e-9);
    // a quiet window reports 0 (not nothing), and reset() forgets an untaken fraction
    auto quiet = block(100000, 0);
    m.process(quiet.data(), quiet.size(), 0.2);
    f = m.takeWindowFraction();
    ASSERT_TRUE(f.has_value());
    EXPECT_EQ(*f, 0.0);
    m.process(quiet.data(), quiet.size(), 0.3);
    m.reset(1000000);
    EXPECT_FALSE(m.takeWindowFraction().has_value());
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
    auto c = zeesdr::chooseForStart({ident("AAA"), ident("BBB")}, "00000001");  // several: the user must choose
    EXPECT_EQ(c.index, -1);
    EXPECT_NE(c.error.find("00000001"), std::string::npos) << c.error;
    EXPECT_NE(c.error.find("not connected"), std::string::npos) << c.error;
}

// ---- the end of the read loop: device lost or user stop (device_loss.h) ----
// The worker cannot run without a dongle, so the decision it makes when rtlsdr_read_async returns is tested here
// with a stand-in for read_async that blocks until cancelled (as rtlsdr_cancel_async does) or ends on its own.

namespace {
// Runs one "read loop" on a thread: it ends when `cancel` is set (the stop handler's rtlsdr_cancel_async) or, with
// `failAfter`, on its own after that long (unplugged). Returns what the worker would report.
struct FakeReadLoop {
    zeesdr::ReadEndGate gate;
    std::atomic<bool> cancel{false};
    std::optional<zeesdr::DeviceLossReport> report;
    std::thread worker;

    void start(std::optional<std::chrono::milliseconds> failAfter) {
        gate.arm();
        cancel = false;
        report.reset();
        worker = std::thread([this, failAfter] {
            const auto t0 = std::chrono::steady_clock::now();
            while (!cancel) {
                if (failAfter && std::chrono::steady_clock::now() - t0 >= *failAfter) break;
                std::this_thread::sleep_for(1ms);
            }
            report = gate.readEnded(-5);
        });
    }
    void stop() {  // the module's stop handler order: beginStop, cancel, join
        gate.beginStop();
        cancel = true;
        if (worker.joinable()) worker.join();
    }
};
}  // namespace

TEST(RtlDeviceLost, UserStopIsNotReported) {
    for (int i = 0; i < 50; i++) {
        FakeReadLoop loop;
        loop.start(std::nullopt);
        if (i % 2) std::this_thread::sleep_for(2ms);
        loop.stop();
        EXPECT_FALSE(loop.report.has_value()) << "a user stop was reported as a lost device (iteration " << i << ")";
    }
}

TEST(RtlDeviceLost, UnexpectedEndReportsMessageAndCode) {
    FakeReadLoop loop;
    loop.start(5ms);
    loop.worker.join();
    ASSERT_TRUE(loop.report.has_value());
    EXPECT_EQ(loop.report->message,
              "The RTL-SDR stopped sending samples. It was probably unplugged, or the USB connection failed. "
              "Check the cable, then stop and start again.");
    EXPECT_EQ(loop.report->extra, (nlohmann::json{{"code", -5}}));  // DEVICE_LOST keeps its "code" key
    loop.stop();  // the engine's stop after the report: nothing more

    // A new run after a stop reports again (the gate is re-armed by start)
    loop.start(5ms);
    loop.worker.join();
    EXPECT_TRUE(loop.report.has_value());
}

// The saved dongle is gone and exactly one other (identified) dongle is plugged in: start uses it.
TEST(DeviceChoice, SavedSerialMissingSingleOtherDongleIsUsed) {
    auto c = zeesdr::chooseForStart({ident("BBBB")}, "AAAA");
    EXPECT_EQ(c.index, 0);
    EXPECT_EQ(c.error, "");
    EXPECT_TRUE(c.switched);
    EXPECT_FALSE(zeesdr::chooseForStart({ident("AAAA")}, "AAAA").switched);  // the saved one itself
    // the saved one present but busy (unidentified) next to another: still "in use", never a silent switch
    auto busyToo = zeesdr::chooseForStart({busy(0), ident("BBBB")}, "AAAA");
    EXPECT_EQ(busyToo.index, -1);
    EXPECT_NE(busyToo.error.find("in use by another program"), std::string::npos) << busyToo.error;
}

// ---- device options and config repair (device_list.h) ----

TEST(DeviceOptions, PlaceholderWhenNothingFoundAndNothingSaved) {
    auto o = zeesdr::deviceOptions({}, "");
    ASSERT_EQ(o.size(), 1u);
    EXPECT_EQ(o[0].value, "");
    EXPECT_EQ(o[0].label, "No RTL-SDR found. Plug one in and use Refresh devices.");
}

TEST(DeviceOptions, MissingSavedDongleIsListedAsNotFound) {
    auto o = zeesdr::deviceOptions({}, "AAAA");
    ASSERT_EQ(o.size(), 1u);
    EXPECT_EQ(o[0].value, "AAAA");
    EXPECT_EQ(o[0].label, "AAAA (not found: unplugged or in use by another program)");

    auto two = zeesdr::deviceOptions({ident("BBBB")}, "AAAA");
    ASSERT_EQ(two.size(), 2u);
    EXPECT_EQ(two[0].value, "BBBB");
    EXPECT_EQ(two[1].value, "AAAA");
    auto listed = zeesdr::deviceOptions({ident("BBBB")}, "BBBB");
    ASSERT_EQ(listed.size(), 1u);  // no placeholder, no duplicate
    EXPECT_EQ(listed[0].label, "BBBB");
}

TEST(ConfigRepair, UpstreamDeviceIndexAndBrokenTypes) {
    nlohmann::json c = nlohmann::json::parse(R"({"device":0,"devices":[1,2,3]})");  // upstream stored "device": 0
    zeesdr::repairRtlConfig(c);
    EXPECT_EQ(c["device"], "");
    EXPECT_TRUE(c["devices"].is_object());
    EXPECT_TRUE(c["devices"].empty());

    nlohmann::json notObject = nlohmann::json::array({1});
    zeesdr::repairRtlConfig(notObject);
    EXPECT_EQ(notObject, (nlohmann::json{{"device", ""}, {"devices", nlohmann::json::object()}}));

    nlohmann::json good = nlohmann::json::parse(R"({"device":"AAAA","devices":{"AAAA":{"ppm":3}},"extra":1})");
    const nlohmann::json before = good;
    zeesdr::repairRtlConfig(good);
    EXPECT_EQ(good, before);  // valid keys (and unknown ones) untouched
}

// ---- stored gain with or without the device's own table (device_list.h) ----

namespace {
const std::vector<int> kDefaultTable = {0, 9, 14, 27, 37, 77, 87, 125, 144, 157, 166, 197, 207, 229, 254,
                                        280, 297, 328, 338, 364, 372, 386, 402, 421, 434, 439, 445, 480, 496};
const std::vector<int> kFc0013 = {-99, -73, -65, -63, -60, -58, -54, 58, 61, 63, 65, 67, 68, 70, 71, 179, 181, 182,
                                  184, 186, 188, 191, 197};
}  // namespace

TEST(StoredGain, WithoutDeviceTableNothingIsRewritten) {
    auto g = zeesdr::loadStoredGain(kDefaultTable, false, nlohmann::json{{"gainDb", -9.9}});
    EXPECT_FALSE(g.writeBack);
    EXPECT_EQ(g.gainId, 0);  // shown as the nearest default step
    ASSERT_TRUE(g.pendingTenths.has_value());
    EXPECT_EQ(*g.pendingTenths, -99);
    EXPECT_EQ(zeesdr::applyPendingGain(kFc0013, g, 0), 0);  // -9.9 dB on the real table once opened

    auto legacy = zeesdr::loadStoredGain(kDefaultTable, false, nlohmann::json{{"gain", 5}});  // upstream index
    EXPECT_FALSE(legacy.writeBack);
    ASSERT_TRUE(legacy.pendingIndex.has_value());
    EXPECT_EQ(*legacy.pendingIndex, 5);
    EXPECT_EQ(zeesdr::applyPendingGain(kFc0013, legacy, 0), 5);
}

TEST(StoredGain, WithDeviceTableSnapsAndWritesBack) {
    auto g = zeesdr::loadStoredGain(kFc0013, true, nlohmann::json{{"gainDb", -9.9}});
    EXPECT_TRUE(g.writeBack);
    EXPECT_EQ(g.gainId, 0);
    EXPECT_FALSE(g.pendingTenths.has_value());
    EXPECT_FALSE(g.pendingIndex.has_value());
    auto legacy = zeesdr::loadStoredGain(kDefaultTable, true, nlohmann::json{{"gain", 1e30}});  // clamped
    EXPECT_EQ(legacy.gainId, (int)kDefaultTable.size() - 1);
    auto none = zeesdr::loadStoredGain(kDefaultTable, true, nlohmann::json::object());
    EXPECT_EQ(kDefaultTable[none.gainId], 297);  // nearest to 30 dB
    // nothing pending: the current step is kept as far as the new table allows
    EXPECT_EQ(zeesdr::applyPendingGain(kFc0013, none, 297), (int)kFc0013.size() - 1);
}

// ---- stop racing the start of the read (librtlsdr: rtlsdr_cancel_async is a no-op until read_async runs) ----
// The real worker (its skip-the-read paths and the librtlsdr calls) cannot run without a dongle; this stand-in has
// the same states: the worker passes the stop check, spends `runningAfter` in rtlsdr_reset_buffer / read_async's
// setup, then is RUNNING, and only from then on does a cancel take effect (before that librtlsdr returns -2).

namespace {
struct LateRead {
    enum { INACTIVE, RUNNING, CANCELING };
    std::atomic<int> status{INACTIVE};
    std::atomic<bool> workerDone{false}, pastGate{false};
    std::atomic<int> ignoredCancels{0};
    zeesdr::ReadEndGate gate;
    std::optional<zeesdr::DeviceLossReport> report;
    std::thread worker;

    // Starts the worker and returns once it is past its stop check (so the stop below races the read's setup).
    void start(std::chrono::milliseconds runningAfter) {
        gate.arm();
        worker = std::thread([this, runningAfter] {
            if (!gate.stopRequested()) {
                pastGate = true;
                std::this_thread::sleep_for(runningAfter);
                status = RUNNING;
                while (status == RUNNING) std::this_thread::sleep_for(1ms);
                status = INACTIVE;
                report = gate.readEnded(0);
            }
            workerDone = true;
        });
        while (!pastGate) std::this_thread::sleep_for(1ms);
    }
    // The module's stop order: beginStop, cancel until done (logging once after `slowAfter`), join. Returns whether
    // the slow log fired.
    bool stop(std::chrono::milliseconds slowAfter, int& slowLogs) {
        gate.beginStop();
        auto cancel = [this] {
            int expected = RUNNING;
            if (!status.compare_exchange_strong(expected, CANCELING)) ignoredCancels++;
        };
        const bool slow = zeesdr::cancelUntilDone(cancel, [this] { return workerDone.load(); }, 10ms, slowAfter, [&] { slowLogs++; });
        worker.join();
        return slow;
    }
};
}  // namespace

TEST(RtlDeviceLost, CancelBeforeReadRunsIsRetried) {
    LateRead r;
    r.start(50ms);
    int slowLogs = 0;
    EXPECT_FALSE(r.stop(2000ms, slowLogs));
    EXPECT_EQ(slowLogs, 0);
    EXPECT_GE(r.ignoredCancels.load(), 1) << "the first cancel came too late to prove anything";
    EXPECT_FALSE(r.report.has_value()) << "a stop was reported as a lost device";

    // the worker that sees the stop before reading does not read at all
    zeesdr::ReadEndGate stopped;
    stopped.arm();
    stopped.beginStop();
    EXPECT_TRUE(stopped.stopRequested());
}

// The read only becomes cancellable after the slow-log point: the log fires once, the cancels keep coming, and the
// one issued after the log lands (no bare join on a worker that would read forever).
TEST(RtlDeviceLost, CancelKeepsGoingAfterSlowLog) {
    LateRead r;
    r.start(150ms);
    int slowLogs = 0;
    EXPECT_TRUE(r.stop(30ms, slowLogs));
    EXPECT_EQ(slowLogs, 1);
    EXPECT_TRUE(r.workerDone.load());
    EXPECT_GE(r.ignoredCancels.load(), 5);  // ~120 ms of no-op cancels at 10 ms after the log
    EXPECT_FALSE(r.report.has_value());
}
