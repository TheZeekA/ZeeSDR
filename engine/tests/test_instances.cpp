// SPDX-License-Identifier: GPL-3.0-or-later
// Module instance enable/disable (zse_enable_instance), ZSE_EVT_MODULES_CHANGED and zse_list_modules "instanceInfo",
// against the shared module engine (module_env.h). Every test puts the Radio instance back (created and enabled)
// when it ends, whatever happened: the other module tests rely on it.
#include "module_env.h"
#include "support/capture_sink.h"
#include "support/iq_wav.h"
#include <zeesdr/settings/registry.h>
#include <zeesdr/telemetry/telemetry.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <optional>
#include <thread>

using namespace abitest;
using namespace std::chrono_literals;

namespace {

constexpr const char* kRadio = "Radio";

std::string js(const std::string& s) { return nlohmann::json(s).dump(); }

// Recreates the Radio instance if a test deleted it, enables it again and stops the source.
struct RestoreRadio {
    ~RestoreRadio() {
        zse_stop();
        if (!zeesdr::settings().hasOwner(kRadio)) EXPECT_EQ(zse_create_instance("radio", kRadio), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_enable_instance(kRadio, 1), ZSE_OK) << zse_last_error();
    }
};

nlohmann::json listModules() {
    return fetchJson([](char* b, size_t c, size_t* n) { return zse_list_modules(b, c, n); });
}

// The "instanceInfo" entry of `instance` in zse_list_modules (null if absent).
nlohmann::json instanceInfo(const std::string& instance) {
    for (const auto& m : listModules()) {
        if (!m.contains("instanceInfo")) continue;
        for (const auto& i : m["instanceInfo"])
            if (i.value("name", std::string()) == instance) return i;
    }
    return nullptr;
}

bool listedAsInstance(const std::string& instance) {
    for (const auto& m : listModules())
        for (const auto& i : m["instances"])
            if (i == instance) return true;
    return false;
}

std::optional<nlohmann::json> vfo(const std::string& name) {
    nlohmann::json vfos = fetchJson([](char* b, size_t c, size_t* n) { return zse_list_vfos(b, c, n); });
    for (const auto& v : vfos)
        if (v.value("name", std::string()) == name) return v;
    return std::nullopt;
}

nlohmann::json readJsonFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return nlohmann::json::parse(text, nullptr, false);
}

// config.json is autosaved about once a second: polls it for up to 6 s.
bool waitForModuleConfig(const std::function<bool(const nlohmann::json&)>& pred) {
    const fs::path cfg = moduletest::root() / "config" / "config.json";
    for (int i = 0; i < 60; i++) {
        nlohmann::json j = readJsonFile(cfg);
        if (j.is_object() && pred(j)) return true;
        std::this_thread::sleep_for(100ms);
    }
    return false;
}

bool configEnabled(const nlohmann::json& j, const char* instance, bool enabled) {
    if (!j.contains("moduleInstances") || !j["moduleInstances"].contains(instance)) return false;
    const auto& inst = j["moduleInstances"][instance];
    return inst.is_object() && inst.value("enabled", !enabled) == enabled;
}

size_t countEvents(Recorder& rec, zse_event_type type) {
    auto evs = rec.snapshot();
    return std::count_if(evs.begin(), evs.end(), [&](const Recorder::Event& e) { return e.type == type; });
}

// A numeric setting value (NaN if it is not a number). Stream volumes are floats inside SDR++ (0.3 -> 0.30000001...).
double num(const char* owner, const char* key) {
    auto v = nlohmann::json::parse(moduletest::value(owner, key), nullptr, false);
    return v.is_number() ? v.get<double>() : std::nan("");
}

nlohmann::json radioTelemetry() {
    return fetchJson([](char* b, size_t c, size_t* n) { return zse_get_telemetry(kRadio, b, c, n); });
}

}  // namespace

TEST(Instances, DisableAndEnableRadio) {
    REQUIRE_ENGINE();
    RestoreRadio restore;
    ASSERT_EQ(zse_enable_instance(kRadio, 1), ZSE_OK) << zse_last_error();
    // A persisted offset (zse_vfo_set_offset is saved in conf["vfoOffsets"]) small enough to fit any band
    ASSERT_EQ(zse_vfo_set_offset(kRadio, 20000), ZSE_OK) << zse_last_error();
    auto before = vfo(kRadio);
    ASSERT_TRUE(before.has_value());
    const double saved = (*before)["offsetHz"].get<double>();

    Recorder rec;
    ASSERT_EQ(zse_enable_instance(kRadio, 0), ZSE_OK) << zse_last_error();
    auto removed = rec.waitFor([](const Recorder::Event& e) {
        return e.type == ZSE_EVT_VFO_CHANGED && e.owner == kRadio && e.payload.value("removed", false);
    });
    EXPECT_EQ(removed.type, ZSE_EVT_VFO_CHANGED) << "no VFO_CHANGED {\"removed\":true} for Radio";
    EXPECT_EQ(removed.payload, (nlohmann::json{{"name", kRadio}, {"removed", true}}));
    auto mc = rec.waitFor([](const Recorder::Event& e) { return e.type == ZSE_EVT_MODULES_CHANGED; });
    EXPECT_EQ(mc.type, ZSE_EVT_MODULES_CHANGED);
    EXPECT_EQ(mc.owner, "core");
    EXPECT_EQ(mc.payload, nlohmann::json::object());

    EXPECT_EQ(instanceInfo(kRadio), (nlohmann::json{{"name", kRadio}, {"enabled", false}}));
    EXPECT_TRUE(listedAsInstance(kRadio)) << "a disabled instance is still an instance";
    EXPECT_FALSE(vfo(kRadio).has_value()) << "a disabled radio has no VFO";
    EXPECT_TRUE(zeesdr::settings().hasOwner(kRadio)) << "a disabled radio keeps its settings owner";
    EXPECT_TRUE(waitForModuleConfig([](const nlohmann::json& j) { return configEnabled(j, kRadio, false); }))
        << "config.json moduleInstances.Radio.enabled is not false";

    // Unchanged: OK, no event
    EXPECT_EQ(zse_enable_instance(kRadio, 0), ZSE_OK) << zse_last_error();

    ASSERT_EQ(zse_enable_instance(kRadio, 1), ZSE_OK) << zse_last_error();
    auto back = rec.waitFor([&](const Recorder::Event& e) {
        return e.type == ZSE_EVT_VFO_CHANGED && e.owner == kRadio && e.payload.contains("offsetHz") &&
               std::abs(e.payload["offsetHz"].get<double>() - saved) < 0.5;
    });
    EXPECT_EQ(back.type, ZSE_EVT_VFO_CHANGED) << "the VFO did not come back at its persisted offset " << saved;
    auto after = vfo(kRadio);
    ASSERT_TRUE(after.has_value()) << "no Radio VFO after enabling";
    EXPECT_DOUBLE_EQ((*after)["offsetHz"].get<double>(), saved);
    // Both changes were announced, the no-op was not (events are queued in order: wait for the second one)
    rec.waitFor([](const Recorder::Event&) { return false; }, 200ms);
    EXPECT_EQ(countEvents(rec, ZSE_EVT_MODULES_CHANGED), 2u);
    EXPECT_EQ(instanceInfo(kRadio), (nlohmann::json{{"name", kRadio}, {"enabled", true}}));
    EXPECT_TRUE(waitForModuleConfig([](const nlohmann::json& j) { return configEnabled(j, kRadio, true); }))
        << "config.json moduleInstances.Radio.enabled is not true";
}

// Deferred from Task 9: the radio's volume is the stream's volume, which exists while the radio is disabled.
TEST(Instances, VolumeWorksWhileDisabled) {
    REQUIRE_ENGINE();
    struct RestoreVolume {
        ~RestoreVolume() { zse_set_value("core", "stream.Radio.volume", "1.0"); }
    } restoreVolume;
    RestoreRadio restore;
    ASSERT_EQ(zse_set_value(kRadio, "volume", "1.0"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_enable_instance(kRadio, 0), ZSE_OK) << zse_last_error();
    EXPECT_EQ(zse_set_value(kRadio, "volume", "0.3"), ZSE_OK) << zse_last_error();
    EXPECT_NEAR(num("core", "stream.Radio.volume"), 0.3, 1e-6) << moduletest::value("core", "stream.Radio.volume");
    EXPECT_NEAR(num(kRadio, "volume"), 0.3, 1e-6) << moduletest::value(kRadio, "volume");
    // Other radio settings still need the running demodulator
    EXPECT_EQ(zse_set_value(kRadio, "mode", js("AM").c_str()), ZSE_ERR_REJECTED);
    ASSERT_EQ(zse_enable_instance(kRadio, 1), ZSE_OK) << zse_last_error();
    EXPECT_NEAR(num("core", "stream.Radio.volume"), 0.3, 1e-6);
    EXPECT_NEAR(num(kRadio, "volume"), 0.3, 1e-6);
}

// Review focus 5: disabling a radio while the source keeps running leaves no readout behind, and none comes back.
TEST(Instances, DisableClearsTelemetry) {
    REQUIRE_ENGINE();
    RestoreRadio restore;
    ASSERT_EQ(zse_enable_instance(kRadio, 1), ZSE_OK) << zse_last_error();
    const std::string sinkBefore = moduletest::value("core", "stream.Radio.sink");
    struct RestoreSink {
        std::string v;
        ~RestoreSink() { zse_set_value("core", "stream.Radio.sink", v.c_str()); }
    } restoreSink{sinkBefore};
    ASSERT_EQ(zse_set_value("core", "stream.Radio.sink", js(zeesdr::test::kCaptureProvider).c_str()), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_vfo_set_offset(kRadio, 20000), ZSE_OK) << zse_last_error();

    const fs::path wav = moduletest::root() / "inst_tm_100000000Hz.wav";
    zeesdr::test::writeIqWav(wav, zeesdr::test::makeFmTone(250000, 1000, 5000, 1.0, 20000), 250000, true);
    ASSERT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_set_value("source.File", "float32", "true"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_set_value("source.File", "path", js(u8(wav)).c_str()), ZSE_OK) << zse_last_error();
    zeesdr::telemetry().clearOwner(kRadio);
    zeesdr::test::takeCapturedAudio(kRadio);
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();

    // Both producers have published: the engine's meter and the radio's own tick
    nlohmann::json tm;
    for (int i = 0; i < 500; i++) {
        tm = radioTelemetry();
        if (tm.contains("signalDbfs") && tm.contains("squelchOpen")) break;
        std::this_thread::sleep_for(20ms);
    }
    ASSERT_TRUE(tm.contains("signalDbfs") && tm.contains("squelchOpen")) << "no Radio telemetry: " << tm.dump();

    ASSERT_EQ(zse_enable_instance(kRadio, 0), ZSE_OK) << zse_last_error();
    EXPECT_EQ(radioTelemetry(), nlohmann::json::object());
    std::this_thread::sleep_for(400ms);  // the source keeps running
    EXPECT_EQ(radioTelemetry(), nlohmann::json::object()) << "a readout was republished after the disable";
}

TEST(Instances, UnknownInstance) {
    REQUIRE_ENGINE();
    EXPECT_EQ(zse_enable_instance("No Such Instance", 0), ZSE_ERR_NOT_FOUND);
    EXPECT_NE(std::string(zse_last_error()).find("No Such Instance"), std::string::npos) << zse_last_error();
    EXPECT_EQ(zse_enable_instance("No Such Instance", 1), ZSE_ERR_NOT_FOUND);
    EXPECT_EQ(zse_enable_instance(nullptr, 1), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_enable_instance("R\xFF", 1), ZSE_ERR_INVALID_ARG);
}

TEST(Instances, CreateDeleteEmitModulesChanged) {
    REQUIRE_ENGINE();
    static constexpr const char* kName = "Instances Test";
    struct Cleanup {
        ~Cleanup() {
            if (zeesdr::settings().hasOwner(kName)) zse_delete_instance(kName);
        }
    } cleanup;
    Recorder rec;
    ASSERT_EQ(zse_create_instance("radio", kName), ZSE_OK) << zse_last_error();
    auto created = rec.waitFor([](const Recorder::Event& e) { return e.type == ZSE_EVT_MODULES_CHANGED; });
    EXPECT_EQ(created.type, ZSE_EVT_MODULES_CHANGED) << "no MODULES_CHANGED after zse_create_instance";
    EXPECT_EQ(created.owner, "core");
    EXPECT_EQ(instanceInfo(kName), (nlohmann::json{{"name", kName}, {"enabled", true}}));
    EXPECT_TRUE(waitForModuleConfig([&](const nlohmann::json& j) { return configEnabled(j, kName, true); }));

    ASSERT_EQ(zse_delete_instance(kName), ZSE_OK) << zse_last_error();
    bool two = false;
    for (int i = 0; i < 250 && !two; i++) {
        two = countEvents(rec, ZSE_EVT_MODULES_CHANGED) >= 2;
        if (!two) std::this_thread::sleep_for(20ms);
    }
    EXPECT_TRUE(two) << "no MODULES_CHANGED after zse_delete_instance";
    EXPECT_TRUE(instanceInfo(kName).is_null());
    EXPECT_FALSE(listedAsInstance(kName));
    // Failed calls change nothing and announce nothing
    EXPECT_EQ(zse_delete_instance(kName), ZSE_ERR_NOT_FOUND);
    EXPECT_EQ(zse_create_instance("no_such_module", kName), ZSE_ERR_NOT_FOUND);
    rec.waitFor([](const Recorder::Event&) { return false; }, 200ms);
    EXPECT_EQ(countEvents(rec, ZSE_EVT_MODULES_CHANGED), 2u);
}
