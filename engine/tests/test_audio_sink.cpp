// SPDX-License-Identifier: GPL-3.0-or-later
// audio_sink module (engine/sdrpp/sink_modules/audio_sink) against the shared module engine (module_env.h).
// CI runners may have no audio device: every test must pass with only the "none" device.
#include "module_env.h"
#include "support/iq_wav.h"
#include <zeesdr/settings/lint.h>
#include <zeesdr/settings/registry.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>
#include <vector>

using namespace abitest;
using namespace std::chrono_literals;

namespace {

constexpr const char* kOwner = "sink.Radio.Audio";
constexpr const char* kSinkKey = "stream.Radio.sink";

// A config from an earlier version / hand edit with wrong-typed values must not take the engine down.
const bool g_preInit = moduletest::onPreInit([](const fs::path& configDir) {
    std::ofstream cfg(configDir / "audio_sink_config.json", std::ios::binary);
    cfg << nlohmann::json{{"Radio", {{"device", 5}, {"devices", 7}}}}.dump();
});

std::string js(const std::string& s) { return nlohmann::json(s).dump(); }

zse_status selectProvider(const char* name) { return zse_set_value("core", kSinkKey, js(name).c_str()); }

// Routes the Radio stream back to "None" when a test ends, whatever happened.
struct RestoreSink {
    ~RestoreSink() {
        zse_stop();
        selectProvider("None");
    }
};

std::vector<std::string> optionValues(const std::string& owner, const std::string& key) {
    std::vector<std::string> out;
    for (const auto& d : zeesdr::settings().descriptors(owner))
        if (d.key == key)
            for (const auto& o : d.options) out.push_back(o.value);
    return out;
}

bool contains(const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); }

std::string currentString(const char* key) {
    auto v = nlohmann::json::parse(moduletest::value(kOwner, key), nullptr, false);
    return v.is_string() ? v.get<std::string>() : std::string("<not a string>");
}

nlohmann::json readJsonFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return nlohmann::json::parse(text, nullptr, false);
}

}  // namespace

TEST(AudioSink, ModuleLoadsAndProviderRegistered) {
    REQUIRE_ENGINE();
    nlohmann::json mods = fetchJson([](char* b, size_t c, size_t* n) { return zse_list_modules(b, c, n); });
    auto it = std::find_if(mods.begin(), mods.end(), [](const nlohmann::json& m) { return m.value("name", "") == "audio_sink"; });
    ASSERT_NE(it, mods.end()) << mods.dump();
    EXPECT_TRUE((*it)["loaded"].get<bool>()) << mods.dump();
    EXPECT_TRUE(contains(optionValues("core", kSinkKey), "Audio")) << "the Audio provider is not offered";
}

TEST(AudioSink, SchemaLintClean) {
    REQUIRE_ENGINE();
    RestoreSink restore;
    ASSERT_EQ(selectProvider("Audio"), ZSE_OK) << zse_last_error();
    auto descs = zeesdr::settings().descriptors(kOwner);
    ASSERT_FALSE(descs.empty()) << "owner " << kOwner << " not registered";
    for (const auto& e : zeesdr::lintOwner(kOwner, descs)) ADD_FAILURE() << e.key << ": " << e.message;

    auto find = [&](const std::string& key) {
        return std::find_if(descs.begin(), descs.end(), [&](const auto& d) { return d.key == key; });
    };
    auto dev = find("device");
    ASSERT_NE(dev, descs.end());
    EXPECT_EQ(dev->type, zeesdr::SettingType::Enum);
    EXPECT_EQ(dev->tier, zeesdr::Tier::Simple);
    EXPECT_EQ(dev->help.shortText, "Which speakers or headphones play the sound.");
    auto sr = find("sampleRate");
    ASSERT_NE(sr, descs.end());
    EXPECT_EQ(sr->type, zeesdr::SettingType::Enum);
    EXPECT_EQ(sr->tier, zeesdr::Tier::Advanced);
    auto refresh = find("refresh");
    ASSERT_NE(refresh, descs.end());
    EXPECT_EQ(refresh->type, zeesdr::SettingType::Action);
}

TEST(AudioSink, CreatesWithoutDevice) {
    REQUIRE_ENGINE();
    RestoreSink restore;
    ASSERT_EQ(selectProvider("Audio"), ZSE_OK) << zse_last_error();
    ASSERT_TRUE(zeesdr::settings().hasOwner(kOwner));
    auto devices = optionValues(kOwner, "device");
    EXPECT_TRUE(contains(devices, "none"));
    // The current device (a wrong-typed config was repaired) and sample rate are valid options.
    EXPECT_TRUE(contains(devices, currentString("device"))) << moduletest::value(kOwner, "device");
    auto rates = optionValues(kOwner, "sampleRate");
    ASSERT_FALSE(rates.empty());
    EXPECT_TRUE(contains(rates, currentString("sampleRate"))) << moduletest::value(kOwner, "sampleRate");
    // An unknown device is refused and changes nothing.
    const std::string before = moduletest::value(kOwner, "device");
    EXPECT_NE(zse_set_value(kOwner, "device", js("No such device").c_str()), ZSE_OK);
    EXPECT_EQ(moduletest::value(kOwner, "device"), before);
}

TEST(AudioSink, OwnerFollowsProvider) {
    REQUIRE_ENGINE();
    RestoreSink restore;
    ASSERT_EQ(selectProvider("None"), ZSE_OK);
    EXPECT_FALSE(zeesdr::settings().hasOwner(kOwner));
    ASSERT_EQ(selectProvider("Audio"), ZSE_OK);
    EXPECT_TRUE(zeesdr::settings().hasOwner(kOwner));
    ASSERT_EQ(selectProvider("None"), ZSE_OK);
    EXPECT_FALSE(zeesdr::settings().hasOwner(kOwner)) << "dangling owner after the provider changed";
    ASSERT_EQ(selectProvider("Audio"), ZSE_OK);
    EXPECT_TRUE(zeesdr::settings().hasOwner(kOwner));
}

TEST(AudioSink, RefreshFiresSchemaChanged) {
    REQUIRE_ENGINE();
    RestoreSink restore;
    ASSERT_EQ(selectProvider("Audio"), ZSE_OK);
    std::atomic<int> fired{0};
    auto id = zeesdr::settings().onSchemaChanged.subscribe([&](const std::string& o) {
        if (o == kOwner) fired++;
    });
    EXPECT_EQ(zse_set_value(kOwner, "refresh", "true"), ZSE_OK) << zse_last_error();
    zeesdr::settings().onSchemaChanged.unsubscribe(id);
    EXPECT_GE(fired.load(), 1);
    EXPECT_TRUE(contains(optionValues(kOwner, "device"), "none"));
}

TEST(AudioSink, DeviceNonePersistsAndPlaysSilently) {
    REQUIRE_ENGINE();
    RestoreSink restore;
    ASSERT_EQ(selectProvider("Audio"), ZSE_OK);
    ASSERT_EQ(zse_set_value(kOwner, "device", js("none").c_str()), ZSE_OK) << zse_last_error();

    // Persisted in audio_sink_config.json under the stream name.
    const fs::path cfg = moduletest::root() / "config" / "audio_sink_config.json";
    nlohmann::json j;
    for (int i = 0; i < 60; i++) {
        j = readJsonFile(cfg);
        if (j.is_object() && j.contains("Radio") && j["Radio"].contains("device") && j["Radio"]["device"] == "none") break;
        std::this_thread::sleep_for(100ms);
    }
    ASSERT_TRUE(j.is_object() && j.contains("Radio")) << j.dump();
    EXPECT_EQ(j["Radio"]["device"], "none") << j.dump();

    // Starting playback with no device must not crash and must not fail.
    const fs::path wav = moduletest::root() / "audio_none_7000000Hz.wav";
    zeesdr::test::writeIqWav(wav, zeesdr::test::makeFmTone(250000, 1000, 5000, 0.2, 10000), 250000, true);
    ASSERT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_set_value("source.File", "path", js(u8(wav)).c_str()), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    std::this_thread::sleep_for(400ms);
    EXPECT_EQ(zse_stop(), ZSE_OK);

    // Switching the sink while running recreates it without trouble.
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    EXPECT_EQ(selectProvider("None"), ZSE_OK);
    EXPECT_EQ(selectProvider("Audio"), ZSE_OK);
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(zse_stop(), ZSE_OK);
    EXPECT_EQ(currentString("device"), "none");
}

// The sink is destroyed (provider switch) while set() calls on its owner are in flight: the registry must not run a
// handler of a destroyed sink.
TEST(AudioSink, ProviderSwitchDuringSetIsSafe) {
    REQUIRE_ENGINE();
    RestoreSink restore;
    ASSERT_EQ(selectProvider("Audio"), ZSE_OK);
    std::atomic<bool> stop{false};
    std::atomic<int> sets{0};
    std::vector<std::thread> workers;
    for (int w = 0; w < 3; w++) {
        workers.emplace_back([&, w] {
            const char* keys[] = {"device", "refresh", "sampleRate"};
            const char* vals[] = {"\"none\"", "true", "\"48000\""};
            int i = w;
            while (!stop) {
                zeesdr::settings().set(kOwner, keys[i % 3], nlohmann::json::parse(vals[i % 3]));
                sets++;
                i++;
            }
        });
    }
    for (int i = 0; i < 40; i++) {
        EXPECT_EQ(selectProvider(i % 2 ? "Audio" : "None"), ZSE_OK) << zse_last_error();
        std::this_thread::sleep_for(5ms);
    }
    stop = true;
    for (auto& t : workers) t.join();
    EXPECT_GT(sets.load(), 0);
    ASSERT_EQ(selectProvider("None"), ZSE_OK);
    EXPECT_FALSE(zeesdr::settings().hasOwner(kOwner)) << "dangling owner";
    EXPECT_EQ(zeesdr::settings().set(kOwner, "device", "none"), zeesdr::SetResult::UnknownOwner);
}

namespace {

// Recreates the Radio instance (and with it the Radio stream) if a test deleted it. Declare it after RestoreSink, so it
// runs first: stream.Radio.sink exists only while the stream does.
struct RecreateRadio {
    ~RecreateRadio() {
        if (!zeesdr::settings().hasOwner("Radio")) EXPECT_EQ(zse_create_instance("radio", "Radio"), ZSE_OK) << zse_last_error();
    }
};

// Stream volumes are floats inside SDR++: 0.4 comes back as 0.4000000059604645.
bool near04(const nlohmann::json& v) { return v.is_number() && std::abs(v.get<double>() - 0.4) < 1e-6; }

bool ownerListed(const std::string& owner) {
    nlohmann::json owners = fetchJson([](char* b, size_t c, size_t* n) { return zse_list_owners(b, c, n); });
    return std::find(owners.begin(), owners.end(), owner) != owners.end();
}

}  // namespace

// Deleting the instance that owns the stream destroys its sink: the sink's settings owner goes with it.
TEST(AudioSink, UnregisterRemovesOwner) {
    REQUIRE_ENGINE();
    RestoreSink restore;
    RecreateRadio recreate;
    ASSERT_EQ(selectProvider("Audio"), ZSE_OK) << zse_last_error();
    ASSERT_TRUE(ownerListed(kOwner));
    ASSERT_EQ(zse_delete_instance("Radio"), ZSE_OK) << zse_last_error();
    EXPECT_FALSE(ownerListed(kOwner)) << "dangling sink owner after its stream was unregistered";
    EXPECT_FALSE(ownerListed("Radio"));
    // Recreated: the stream comes back with its saved sink, and the sink owner with it
    ASSERT_EQ(zse_create_instance("radio", "Radio"), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(ownerListed(kOwner));
}

// Deferred from Task 9: a stream registered again (instance deleted and recreated) appears in the core schema with its
// real values, never with the descriptor defaults first (volume 1.0) and its own value only afterwards.
TEST(AudioSink, RecreateKeepsVolumeWithoutDefaultGlitch) {
    REQUIRE_ENGINE();
    constexpr const char* kVolKey = "stream.Radio.volume";
    struct RestoreVolume {
        ~RestoreVolume() { zse_set_value("core", "stream.Radio.volume", "1.0"); }
    } restoreVolume;
    RecreateRadio recreate;
    ASSERT_EQ(zse_set_value("core", kVolKey, "0.4"), ZSE_OK) << zse_last_error();

    // The value the core schema carries each time it is published (read synchronously in the registry's signal)
    std::mutex m;
    std::vector<nlohmann::json> atSchema;
    auto sub = zeesdr::settings().onSchemaChanged.subscribe([&](const std::string& owner) {
        if (owner != "core") return;
        auto v = zeesdr::settings().get("core", kVolKey);
        std::lock_guard<std::mutex> lk(m);
        atSchema.push_back(v ? *v : nlohmann::json("<absent>"));
    });
    struct Unsub {
        uint64_t id;
        ~Unsub() { zeesdr::settings().onSchemaChanged.unsubscribe(id); }
    } unsub{sub};

    Recorder rec;
    ASSERT_EQ(zse_delete_instance("Radio"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_create_instance("radio", "Radio"), ZSE_OK) << zse_last_error();
    auto settled = rec.waitFor([&](const Recorder::Event& e) {
        return e.type == ZSE_EVT_SETTING_CHANGED && e.owner == "core" && e.payload.value("key", std::string()) == kVolKey;
    });
    EXPECT_EQ(settled.type, ZSE_EVT_SETTING_CHANGED) << "no SETTING_CHANGED for " << kVolKey << " after the recreate";
    for (const auto& e : rec.snapshot()) {
        if (e.type != ZSE_EVT_SETTING_CHANGED) continue;
        const std::string key = e.payload.value("key", std::string());
        if ((e.owner == "core" && key == kVolKey) || (e.owner == "Radio" && key == "volume"))
            EXPECT_TRUE(near04(e.payload["value"])) << "glitch: " << e.owner << " " << e.payload.dump();
    }
    {
        std::lock_guard<std::mutex> lk(m);
        bool sawKey = false;
        for (const auto& v : atSchema) {
            if (v == "<absent>") continue;
            sawKey = true;
            EXPECT_TRUE(near04(v)) << "the core schema showed " << kVolKey << " = " << v.dump() << " before the real value";
        }
        EXPECT_TRUE(sawKey) << "the core schema was never published with " << kVolKey;
    }
    EXPECT_TRUE(near04(nlohmann::json::parse(moduletest::value("core", kVolKey), nullptr, false))) << moduletest::value("core", kVolKey);
    EXPECT_TRUE(near04(nlohmann::json::parse(moduletest::value("Radio", "volume"), nullptr, false))) << moduletest::value("Radio", "volume");
}

// Tests never make a sound on the speakers: with ZEESDR_TEST_NO_AUDIO=1 (support/no_audio.cpp) the Audio provider
// keeps its null device even while a radio plays into it. Checked with the Debug-build "_test" hook (no RtAudio stream
// is open); a Release build skips.
TEST(AudioSink, TestsNeverOpenTheDevice) {
    REQUIRE_ENGINE();
    {
        char v[4] = {};
        ASSERT_EQ(GetEnvironmentVariableA("ZEESDR_TEST_NO_AUDIO", v, sizeof v), 1u) << "every test executable sets it";
        if (GetEnvironmentVariableA("ZEESDR_ALLOW_AUDIO", v, sizeof v) == 1 && v[0] == '1') GTEST_SKIP() << "ZEESDR_ALLOW_AUDIO=1";
    }
    RestoreSink restore;
    ASSERT_EQ(selectProvider("Audio"), ZSE_OK) << zse_last_error();
    const fs::path wav = moduletest::root() / "silence_check_100000000Hz.wav";
    zeesdr::test::writeIqWav(wav, zeesdr::test::makeFmTone(250000, 1000, 75000, 1.0, 0), 250000, true);
    ASSERT_EQ(zse_select_source("File"), ZSE_OK);
    ASSERT_EQ(zse_set_value("source.File", "float32", "true"), ZSE_OK);
    ASSERT_EQ(zse_set_value("source.File", "path", nlohmann::json(abitest::u8(wav)).dump().c_str()), ZSE_OK);
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    std::string buf(128, '\0');
    size_t needed = 0;
    const zse_status s = zse_call(kOwner, "_test", "{}", buf.data(), buf.size(), &needed);
    if (s == ZSE_ERR_NOT_FOUND) GTEST_SKIP() << "no audio test hook in this build";
    ASSERT_EQ(s, ZSE_OK) << zse_last_error();
    const auto st = nlohmann::json::parse(buf.c_str());
    EXPECT_EQ(st.value("open", true), false) << "the real audio device was opened during a test: " << st.dump();
}
