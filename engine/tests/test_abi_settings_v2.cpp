// SPDX-License-Identifier: GPL-3.0-or-later
// Settings through the C ABI, ABI v2 additions: engine-evaluated visibility (schema "visible", ZSE_EVT_VISIBILITY_CHANGED,
// context variables @tier = core setting ui.tier and @source = selected source) and read-only descriptors.
// Uses the engine of zeesdr_abi_tests (global AbiEnv in test_engine_abi.cpp; no modules loaded). Every test restores
// what it changes (ui.tier, the selected source, its owners), so the tests also pass in one process.
#include "abi_test_util.h"

using namespace abitest;

namespace {

zeesdr::SettingDescriptor boolSetting(const std::string& key, const std::string& visibleWhen) {
    zeesdr::SettingDescriptor d;
    d.key = key;
    d.label = key;
    d.type = zeesdr::SettingType::Bool;
    d.defaultValue = false;
    d.visibleWhen = visibleWhen;
    d.help.shortText = "Test setting " + key;
    return d;
}

// A settings owner for the duration of a test (no handler: every set is accepted).
struct ScopedOwner {
    std::string name;
    ScopedOwner(std::string n, std::vector<zeesdr::SettingDescriptor> descs) : name(std::move(n)) {
        EXPECT_TRUE(zeesdr::settings().registerOwner(name, std::move(descs), nullptr)) << name;
    }
    ~ScopedOwner() { zeesdr::settings().unregisterOwner(name); }
};

// Puts core ui.tier back to "simple" at the end of a test.
struct TierGuard {
    ~TierGuard() { EXPECT_EQ(zse_set_value("core", "ui.tier", "\"simple\""), ZSE_OK) << zse_last_error(); }
};

nlohmann::json schemaEntry(const char* owner, const std::string& key) {
    nlohmann::json schema = fetchJson([owner](char* b, size_t c, size_t* n) { return zse_get_schema(owner, b, c, n); });
    for (const auto& s : schema["settings"])
        if (s["key"] == key) return s;
    return nullptr;
}

bool isVisibility(const Recorder::Event& e, const std::string& owner) {
    return e.type == ZSE_EVT_VISIBILITY_CHANGED && e.owner == owner;
}

std::vector<Recorder::Event> visibilityEvents(Recorder& rec, const std::string& owner) {
    std::vector<Recorder::Event> out;
    for (const auto& e : rec.snapshot())
        if (isVisibility(e, owner)) out.push_back(e);
    return out;
}

}  // namespace

TEST(Visibility, CoreHasUiTier) {
    REQUIRE_ABI_ENGINE();
    nlohmann::json tier = schemaEntry("core", "ui.tier");
    ASSERT_TRUE(tier.is_object()) << "core has no ui.tier";
    EXPECT_EQ(tier["type"], "enum");
    EXPECT_EQ(tier["tier"], "simple");
    EXPECT_EQ(tier["default"], "simple");
    EXPECT_EQ(tier["value"], "simple");
    EXPECT_EQ(tier["visible"], true);
    ASSERT_EQ(tier["options"].size(), 2u);
    EXPECT_EQ(tier["options"][0]["value"], "simple");
    EXPECT_EQ(tier["options"][1]["value"], "advanced");
    EXPECT_FALSE(tier["help"]["detail"].get<std::string>().empty());
    EXPECT_EQ(zse_set_value("core", "ui.tier", "\"expert\""), ZSE_ERR_OUT_OF_RANGE);
}

TEST(Visibility, TierFlipEmitsVisibilityChanged) {
    REQUIRE_ABI_ENGINE();
    ScopedOwner owner("vis.tier", {boolSetting("x", "@tier=='advanced'"), boolSetting("always", "")});
    EXPECT_EQ(schemaEntry("vis.tier", "x")["visible"], false);
    TierGuard restore;
    {
        Recorder rec;
        ASSERT_EQ(zse_set_value("core", "ui.tier", "\"advanced\""), ZSE_OK) << zse_last_error();
        auto e = rec.waitFor([](const Recorder::Event& ev) { return isVisibility(ev, "vis.tier"); });
        ASSERT_EQ(e.type, ZSE_EVT_VISIBILITY_CHANGED) << "no VISIBILITY_CHANGED for vis.tier";
        EXPECT_EQ(e.payload, (nlohmann::json{{"visible", {{"x", true}}}}));
        EXPECT_EQ(schemaEntry("vis.tier", "x")["visible"], true);

        // The visibility change follows the SETTING_CHANGED that caused it
        auto events = rec.snapshot();
        int valueAt = -1, visAt = -1;
        for (int i = 0; i < (int)events.size(); i++) {
            if (valueAt < 0 && events[i].type == ZSE_EVT_SETTING_CHANGED && events[i].owner == "core" &&
                events[i].payload.value("key", std::string()) == "ui.tier")
                valueAt = i;
            if (visAt < 0 && isVisibility(events[i], "vis.tier")) visAt = i;
        }
        ASSERT_GE(valueAt, 0) << "no SETTING_CHANGED for core/ui.tier";
        EXPECT_LT(valueAt, visAt);
    }
    EXPECT_TRUE(waitForConfig([](const nlohmann::json& j) { return j.value("uiTier", std::string()) == "advanced"; }))
        << "config.json uiTier not \"advanced\"";

    Recorder rec;
    ASSERT_EQ(zse_set_value("core", "ui.tier", "\"simple\""), ZSE_OK) << zse_last_error();
    auto e = rec.waitFor([](const Recorder::Event& ev) { return isVisibility(ev, "vis.tier"); });
    EXPECT_EQ(e.payload, (nlohmann::json{{"visible", {{"x", false}}}}));
    EXPECT_TRUE(waitForConfig([](const nlohmann::json& j) { return j.value("uiTier", std::string()) == "simple"; }));
}

TEST(Visibility, SourceContext) {
    REQUIRE_ABI_ENGINE();
    ScopedOwner owner("vis.source", {boolSetting("onlyA", "@source=='FakeA'")});
    FakeSource a("FakeA"), b("FakeB");  // destroyed before owner: the selection is cleared when they unregister
    EXPECT_EQ(schemaEntry("vis.source", "onlyA")["visible"], false);

    Recorder rec;
    ASSERT_EQ(zse_select_source("FakeA"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(schemaEntry("vis.source", "onlyA")["visible"], true);
    auto e = rec.waitFor([](const Recorder::Event& ev) { return isVisibility(ev, "vis.source"); });
    EXPECT_EQ(e.payload, (nlohmann::json{{"visible", {{"onlyA", true}}}}));

    ASSERT_EQ(zse_select_source("FakeB"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(schemaEntry("vis.source", "onlyA")["visible"], false);
    ASSERT_TRUE(rec.waitFor([](const Recorder::Event& ev) {
        return isVisibility(ev, "vis.source") && ev.payload["visible"]["onlyA"] == false;
    }).type == ZSE_EVT_VISIBILITY_CHANGED);

    // Back on A, then A goes away: no source selected, @source is ""
    ASSERT_EQ(zse_select_source("FakeA"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(schemaEntry("vis.source", "onlyA")["visible"], true);
    sigpath::sourceManager.unregisterSource("FakeA");
    EXPECT_EQ(schemaEntry("vis.source", "onlyA")["visible"], false);
    EXPECT_EQ(zeesdr::Engine::selectedSource(), "");
    sigpath::sourceManager.registerSource("FakeA", &a.handler);  // so ~FakeSource unregisters a registered source
    // Events arrive on the dispatcher thread: wait for all four (A true, B false, A true, A gone false)
    std::vector<Recorder::Event> events;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while ((events = visibilityEvents(rec, "vis.source")).size() < 4 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    ASSERT_EQ(events.size(), 4u);
    EXPECT_EQ(events[3].payload, (nlohmann::json{{"visible", {{"onlyA", false}}}}));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));  // nothing more may follow
    EXPECT_EQ(visibilityEvents(rec, "vis.source").size(), 4u);
}

TEST(ReadOnly, SetValueRejected) {
    REQUIRE_ABI_ENGINE();
    zeesdr::SettingDescriptor level;
    level.key = "level";
    level.label = "Level";
    level.unit = "dBFS";
    level.type = zeesdr::SettingType::Float;
    level.min = -120;
    level.max = 0;
    level.defaultValue = -120.0;
    level.readOnly = true;
    level.help.shortText = "Signal level";
    ScopedOwner owner("ro.test", {level});

    EXPECT_EQ(zse_set_value("ro.test", "level", "-10"), ZSE_ERR_REJECTED);
    EXPECT_STREQ(zse_last_error(), "'ro.test'/'level' is read-only");
    nlohmann::json e = schemaEntry("ro.test", "level");
    EXPECT_EQ(e["readOnly"], true);
    EXPECT_TRUE(e["value"].is_null()) << e.dump();
    EXPECT_EQ(getValue("ro.test", "level"), "null");
}
