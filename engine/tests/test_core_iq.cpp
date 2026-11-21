// SPDX-License-Identifier: GPL-3.0-or-later
// Core IQ front end settings (owner "core": iq.dcBlock, iq.invert, iq.decimation) against the shared module engine
// (module_env.h) with its default config: no pre-init hook here, so no other module test starts with a changed rate.
// Every test restores what it changed.
#include "module_env.h"
#include "support/iq_wav.h"
#include <zeesdr/tuning/tuner.h>
#include <zeesdr/view/vfo_registry.h>
#include <fstream>
#include <iterator>
#include <optional>

using namespace abitest;
using namespace std::chrono_literals;

namespace {

constexpr const char* kCore = "core";
constexpr const char* kFile = "source.File";
constexpr const char* kRadio = "Radio";
constexpr auto kWait = 15s;  // 5 s budget + 10 s for runner stalls (R14)

std::string jsonString(const std::string& s) { return nlohmann::json(s).dump(); }

nlohmann::json readEngineConfig() {
    std::ifstream f(moduletest::root() / "config" / "config.json", std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return nlohmann::json::parse(text, nullptr, false);
}

// config.json is autosaved about once a second: polls it for up to kWait.
bool waitForEngineConfig(const std::function<bool(const nlohmann::json&)>& pred) {
    const auto deadline = std::chrono::steady_clock::now() + kWait;
    while (std::chrono::steady_clock::now() < deadline) {
        const nlohmann::json j = readEngineConfig();
        if (j.is_object() && pred(j)) return true;
        std::this_thread::sleep_for(100ms);
    }
    return false;
}

bool isRateEvent(const Recorder::Event& e) { return e.type == ZSE_EVT_SAMPLE_RATE_CHANGED && e.owner == kCore; }

// SAMPLE_RATE_CHANGED events recorded so far.
std::vector<Recorder::Event> rateEvents(Recorder& rec) {
    std::vector<Recorder::Event> out;
    for (const auto& e : rec.snapshot())
        if (isRateEvent(e)) out.push_back(e);
    return out;
}

// Waits for a SAMPLE_RATE_CHANGED after the first `after` ones with the given effective rate.
bool waitForRate(Recorder& rec, size_t after, double effective) {
    const auto deadline = std::chrono::steady_clock::now() + kWait;
    while (std::chrono::steady_clock::now() < deadline) {
        const auto evs = rateEvents(rec);
        for (size_t i = after; i < evs.size(); i++)
            if (evs[i].payload.value("effectiveSampleRate", 0.0) == effective) return true;
        std::this_thread::sleep_for(10ms);
    }
    return false;
}

std::string describe(const std::vector<Recorder::Event>& evs) {
    std::string s;
    for (const auto& e : evs) s += e.payload.dump() + " ";
    return s;
}

}  // namespace

TEST(CoreIq, SchemaHasThreeAdvancedSourceSettings) {
    REQUIRE_ENGINE();
    const nlohmann::json schema = fetchJson([](char* b, size_t c, size_t* n) { return zse_get_schema(kCore, b, c, n); });
    ASSERT_TRUE(schema.contains("settings")) << schema.dump();
    for (const char* key : {"iq.dcBlock", "iq.invert", "iq.decimation"}) {
        const nlohmann::json* found = nullptr;
        for (const auto& s : schema["settings"])
            if (s.value("key", std::string()) == key) found = &s;
        ASSERT_NE(found, nullptr) << key << " missing from " << schema.dump();
        const nlohmann::json& s = *found;
        EXPECT_EQ(s.value("tier", std::string()), "advanced") << key;
        EXPECT_EQ(s.value("group", std::string()), "Source") << key;
        ASSERT_TRUE(s.contains("help")) << key;
        for (const char* field : {"short", "detail", "effect", "whenToChange"}) {
            EXPECT_FALSE(s["help"].value(field, std::string()).empty()) << key << " help." << field << ": " << s.dump();
        }
    }
    for (const auto& s : schema["settings"]) {
        if (s.value("key", std::string()) != "iq.decimation") continue;
        EXPECT_EQ(s.value("type", std::string()), "enum");
        EXPECT_EQ(s["default"], "1");
        std::vector<std::string> values, labels;
        for (const auto& o : s["options"]) {
            values.push_back(o.value("value", std::string()));
            labels.push_back(o.value("label", std::string()));
            EXPECT_FALSE(o.value("help", std::string()).empty()) << o.dump();
        }
        EXPECT_EQ(values, (std::vector<std::string>{"1", "2", "4", "8", "16", "32", "64"}));
        EXPECT_EQ(labels, (std::vector<std::string>{"Off", "2×", "4×", "8×", "16×", "32×", "64×"}));
    }
}

TEST(CoreIq, DcBlockPersists) {
    REQUIRE_ENGINE();
    struct Restore {
        ~Restore() { zse_set_value(kCore, "iq.dcBlock", "false"); }
    } restore;
    ASSERT_EQ(zse_set_value(kCore, "iq.dcBlock", "true"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(moduletest::value(kCore, "iq.dcBlock"), "true");
    EXPECT_TRUE(waitForEngineConfig([](const nlohmann::json& c) { return c.value("iqCorrection", false) == true; }))
        << readEngineConfig().dump();

    ASSERT_EQ(zse_set_value(kCore, "iq.invert", "true"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(moduletest::value(kCore, "iq.invert"), "true");
    EXPECT_TRUE(waitForEngineConfig([](const nlohmann::json& c) { return c.value("invertIQ", false) == true; }))
        << readEngineConfig().dump();
    ASSERT_EQ(zse_set_value(kCore, "iq.invert", "false"), ZSE_OK) << zse_last_error();

    ASSERT_EQ(zse_set_value(kCore, "iq.dcBlock", "false"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(moduletest::value(kCore, "iq.dcBlock"), "false");
    EXPECT_TRUE(waitForEngineConfig([](const nlohmann::json& c) {
        return c.value("iqCorrection", true) == false && c.value("invertIQ", true) == false;
    })) << readEngineConfig().dump();
}

TEST(CoreIq, DecimationChangesEffectiveRate) {
    REQUIRE_ENGINE();
    ASSERT_EQ(zse_stop(), ZSE_OK);
    ASSERT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
    const std::string origPath = moduletest::value(kFile, "path");
    const std::string origFloat32 = moduletest::value(kFile, "float32");
    const std::optional<zeesdr::VfoState> origVfo = zeesdr::vfos().get(kRadio);
    ASSERT_TRUE(origVfo.has_value()) << "the default config has no Radio VFO";

    // Restores the source, the decimation, the recording and the Radio VFO, whatever happened.
    struct Restore {
        std::string path, float32;
        double offset;
        ~Restore() {
            zse_stop();
            zse_set_value(kCore, "iq.decimation", "\"1\"");
            zse_set_value(kFile, "float32", float32.c_str());
            zse_set_value(kFile, "path", path.c_str());
            zse_vfo_set_offset(kRadio, offset);
        }
    } restore{origPath, origFloat32, origVfo->offsetHz};

    ASSERT_EQ(zse_set_value(kCore, "iq.decimation", "\"1\""), ZSE_OK) << zse_last_error();
    Recorder rec;

    // The module_env File seed runs at 250 kS/s: a 1.024 MS/s recording of its own (R38)
    const fs::path wav = moduletest::root() / "iq_100000000Hz.wav";
    zeesdr::test::writeIqWav(wav, zeesdr::test::makeFmTone(1024000, 1000, 5000, 2.0, 100000), 1024000, false);
    ASSERT_EQ(zse_set_value(kFile, "float32", "false"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_set_value(kFile, "path", jsonString(u8(wav)).c_str()), ZSE_OK) << zse_last_error();
    ASSERT_TRUE(waitForRate(rec, 0, 1024000)) << describe(rateEvents(rec));
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();

    // Put the Radio VFO where a 4x decimation cuts it off (the band shrinks to +-128 kHz)
    ASSERT_EQ(zse_vfo_set_offset(kRadio, 400000), ZSE_OK) << zse_last_error();

    size_t before = rateEvents(rec).size();
    ASSERT_EQ(zse_set_value(kCore, "iq.decimation", "\"4\""), ZSE_OK) << zse_last_error();
    EXPECT_EQ(moduletest::value(kCore, "iq.decimation"), "\"4\"");
    ASSERT_TRUE(waitForRate(rec, before, 256000)) << describe(rateEvents(rec));
    std::this_thread::sleep_for(1s);  // a second announcement would arrive within this second
    const auto after4 = rateEvents(rec);
    EXPECT_EQ(after4.size() - before, 1u) << describe(after4);
    EXPECT_EQ(after4.back().payload.value("sampleRate", 0.0), 1024000) << describe(after4);

    const std::optional<zeesdr::VfoState> vfo = zeesdr::vfos().get(kRadio);
    ASSERT_TRUE(vfo.has_value());
    const double centre = zeesdr::tuning::centerOffsetOf(*vfo);
    EXPECT_GE(centre - vfo->bandwidthHz / 2, -128000) << "offset " << vfo->offsetHz << " bw " << vfo->bandwidthHz;
    EXPECT_LE(centre + vfo->bandwidthHz / 2, 128000) << "offset " << vfo->offsetHz << " bw " << vfo->bandwidthHz;
    EXPECT_TRUE(waitForEngineConfig([](const nlohmann::json& c) { return c.value("decimation", 0) == 4; }))
        << readEngineConfig().dump();

    before = rateEvents(rec).size();
    ASSERT_EQ(zse_set_value(kCore, "iq.decimation", "\"1\""), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(waitForRate(rec, before, 1024000)) << describe(rateEvents(rec));
    EXPECT_TRUE(waitForEngineConfig([](const nlohmann::json& c) { return c.value("decimation", 0) == 1; }))
        << readEngineConfig().dump();
}
