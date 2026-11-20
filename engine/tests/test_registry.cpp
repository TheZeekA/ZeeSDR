// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>
#include <zeesdr/settings/registry.h>
#include <atomic>
#include <chrono>
#include <map>
#include <cmath>
#include <future>
#include <thread>

using namespace zeesdr;

namespace {
SettingDescriptor gainDesc(double min = 0, double max = 49.6) {
    SettingDescriptor d;
    d.key = "gain"; d.group = "RF"; d.label = "Gain"; d.unit = "dB";
    d.type = SettingType::Float; d.min = min; d.max = max;
    d.defaultValue = 30; d.tier = Tier::Simple;
    d.help = {"Amplifier strength", "detail", "effect", "when"};
    return d;
}
SettingDescriptor modeDesc() {
    SettingDescriptor d;
    d.key = "mode"; d.label = "Mode"; d.type = SettingType::Enum;
    d.options = {{"WFM", "Wide FM", ""}, {"NFM", "Narrow FM", ""}};
    d.defaultValue = "WFM";
    d.help.shortText = "Demodulation mode";
    return d;
}
struct Rec { std::vector<std::pair<std::string, nlohmann::json>> calls; bool ret = true; };
SettingsRegistry::ChangeHandler recorder(Rec& r) {
    return [&r](const std::string& k, nlohmann::json& v) { r.calls.emplace_back(k, v); return r.ret; };
}
}

TEST(SettingsRegistry, RegisterAndReadDefault) {
    SettingsRegistry reg; Rec rec;
    reg.registerOwner("t", {gainDesc()}, recorder(rec));
    EXPECT_EQ(reg.get("t", "gain").value(), 30);
}

TEST(SettingsRegistry, SetCallsHandlerAndFiresEvent) {
    SettingsRegistry reg; Rec rec;
    reg.registerOwner("t", {gainDesc()}, recorder(rec));
    int fired = 0; std::pair<std::string, std::string> last;
    reg.onValueChanged.subscribe([&](const std::pair<std::string, std::string>& p) { ++fired; last = p; });
    EXPECT_EQ(reg.set("t", "gain", 12.5), SetResult::Ok);
    ASSERT_EQ(rec.calls.size(), 1u);
    EXPECT_EQ(rec.calls[0].first, "gain");
    EXPECT_EQ(rec.calls[0].second, 12.5);
    EXPECT_EQ(fired, 1);
    EXPECT_EQ(last, (std::pair<std::string, std::string>{"t", "gain"}));
    EXPECT_EQ(reg.get("t", "gain").value(), 12.5);
}

TEST(SettingsRegistry, RejectsWrongType) {
    SettingsRegistry reg; Rec rec;
    reg.registerOwner("t", {gainDesc()}, recorder(rec));
    EXPECT_EQ(reg.set("t", "gain", "loud"), SetResult::TypeMismatch);
    EXPECT_EQ(reg.get("t", "gain").value(), 30);
    EXPECT_TRUE(rec.calls.empty());
}

TEST(SettingsRegistry, RejectsOutOfRange) {
    SettingsRegistry reg; Rec rec;
    reg.registerOwner("t", {gainDesc()}, recorder(rec));
    EXPECT_EQ(reg.set("t", "gain", 999), SetResult::OutOfRange);
    EXPECT_EQ(reg.get("t", "gain").value(), 30);
}

TEST(SettingsRegistry, EnumAcceptsOnlyListedValues) {
    SettingsRegistry reg; Rec rec;
    reg.registerOwner("t", {modeDesc()}, recorder(rec));
    EXPECT_EQ(reg.set("t", "mode", "XYZ"), SetResult::OutOfRange);
    EXPECT_EQ(reg.set("t", "mode", "NFM"), SetResult::Ok);
}

TEST(SettingsRegistry, HandlerRejectionKeepsOldValue) {
    SettingsRegistry reg; Rec rec; rec.ret = false;
    reg.registerOwner("t", {gainDesc()}, recorder(rec));
    EXPECT_EQ(reg.set("t", "gain", 10), SetResult::Rejected);
    EXPECT_EQ(reg.get("t", "gain").value(), 30);
}

TEST(SettingsRegistry, SchemaContainsHelpAndValue) {
    SettingsRegistry reg; Rec rec;
    reg.registerOwner("t", {gainDesc()}, recorder(rec));
    auto s = reg.schema("t");
    EXPECT_EQ(s["owner"], "t");
    EXPECT_EQ(s["settings"][0]["help"]["short"], "Amplifier strength");
    EXPECT_EQ(s["settings"][0]["value"], 30);
    EXPECT_EQ(s["settings"][0]["type"], "float");
    EXPECT_EQ(s["settings"][0]["tier"], "simple");
}

TEST(SettingsRegistry, UnknownOwnerAndKey) {
    SettingsRegistry reg; Rec rec;
    reg.registerOwner("t", {gainDesc()}, recorder(rec));
    EXPECT_EQ(reg.set("nope", "gain", 1), SetResult::UnknownOwner);
    EXPECT_EQ(reg.set("t", "nope", 1), SetResult::UnknownKey);
    EXPECT_FALSE(reg.get("nope", "gain").has_value());
    EXPECT_FALSE(reg.get("t", "nope").has_value());
}

TEST(SettingsRegistry, SetFromModuleDoesNotCallHandler) {
    SettingsRegistry reg; Rec rec;
    reg.registerOwner("t", {gainDesc()}, recorder(rec));
    int fired = 0;
    reg.onValueChanged.subscribe([&](const std::pair<std::string, std::string>&) { ++fired; });
    reg.setFromModule("t", "gain", 7);
    EXPECT_EQ(reg.get("t", "gain").value(), 7);
    EXPECT_EQ(fired, 1);
    EXPECT_TRUE(rec.calls.empty());
}

namespace {
SettingDescriptor simpleDesc(const std::string& key, SettingType t, nlohmann::json def, double mn = 0, double mx = 0) {
    SettingDescriptor d;
    d.key = key; d.type = t; d.defaultValue = def; d.min = mn; d.max = mx;
    d.help.shortText = key;
    return d;
}
}

TEST(SettingsRegistry, Reentrancy_HandlerSetsAnotherKey) {
    SettingsRegistry reg;
    reg.registerOwner("t", {simpleDesc("a", SettingType::Int, 0), simpleDesc("b", SettingType::Int, 0)},
                      [&](const std::string& k, nlohmann::json& v) {
                          if (k == "a") reg.set("t", "b", v.get<int>() + 1);
                          return true;
                      });
    EXPECT_EQ(reg.set("t", "a", 5), SetResult::Ok);
    EXPECT_EQ(reg.get("t", "a").value(), 5);
    EXPECT_EQ(reg.get("t", "b").value(), 6);
}

TEST(SettingsRegistry, ConcurrentSetSameKey_StoredMatchesLastHandler) {
    // Each round: thread A enters its (slow) handler first, thread B then runs a fast one. Without per-owner
    // serialisation B stores first and A stores last while lastSeen == B, so stored != lastSeen.
    SettingsRegistry reg;
    std::atomic<int> lastSeen{-1};
    std::atomic<bool> aInside{false};
    reg.registerOwner("t", {simpleDesc("n", SettingType::Int, 0)},
                      [&](const std::string&, nlohmann::json& v) {
                          int x = v.get<int>();
                          lastSeen = x;
                          if (x % 2 == 0) {  // slow handler (thread A)
                              aInside = true;
                              for (int y = 0; y < 200; y++) std::this_thread::yield();
                          }
                          return true;
                      });
    for (int round = 0; round < 50; round++) {
        aInside = false;
        std::thread a([&] { reg.set("t", "n", round * 2); });
        std::thread b([&] {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (!aInside) {
                if (std::chrono::steady_clock::now() > deadline) FAIL() << "thread A never entered its handler (round " << round << ")";
                std::this_thread::yield();
            }
            reg.set("t", "n", round * 2 + 1);
        });
        a.join(); b.join();
        ASSERT_EQ(reg.get("t", "n").value(), lastSeen.load()) << "round " << round;
    }
}

TEST(SettingsRegistry, UnregisterDuringHandler) {
    // unregisterOwner waits for the in-flight handler; the handler completes; later set() is UnknownOwner.
    SettingsRegistry reg;
    std::promise<void> entered, release;
    auto releaseFut = release.get_future().share();
    std::atomic<bool> handlerDone{false}, unregistered{false};
    reg.registerOwner("t", {simpleDesc("n", SettingType::Int, 0)},
                      [&](const std::string&, nlohmann::json&) {
                          entered.set_value();
                          releaseFut.wait();
                          handlerDone = true;
                          return true;
                      });
    SetResult result = SetResult::Rejected;
    std::thread t([&] { result = reg.set("t", "n", 1); });
    ASSERT_EQ(entered.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);
    std::thread u([&] {
        reg.unregisterOwner("t");
        unregistered = true;
        EXPECT_TRUE(handlerDone.load()) << "unregisterOwner returned while the handler was running";
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    EXPECT_FALSE(unregistered.load()) << "unregisterOwner did not wait for the handler";
    release.set_value();
    t.join();
    u.join();
    EXPECT_TRUE(handlerDone.load());
    EXPECT_TRUE(unregistered.load());
    EXPECT_EQ(result, SetResult::Ok);  // the in-flight set() completes with its handler
    EXPECT_EQ(reg.set("t", "n", 2), SetResult::UnknownOwner);
    EXPECT_FALSE(reg.get("t", "n").has_value());
}

TEST(SettingsRegistry, HandlerMayUnregisterItsOwnOwner) {
    SettingsRegistry reg;
    reg.registerOwner("t", {simpleDesc("n", SettingType::Int, 0)},
                      [&](const std::string&, nlohmann::json&) {
                          reg.unregisterOwner("t");
                          return true;
                      });
    EXPECT_EQ(reg.set("t", "n", 1), SetResult::UnknownOwner);
    EXPECT_FALSE(reg.hasOwner("t"));
}

TEST(SettingsRegistry, SetWaitingWhileUnregisteredDoesNotCallHandler) {
    SettingsRegistry reg;
    std::promise<void> entered, release;
    auto releaseFut = release.get_future().share();
    std::atomic<int> calls{0};
    reg.registerOwner("t", {simpleDesc("n", SettingType::Int, 0)},
                      [&](const std::string&, nlohmann::json&) {
                          if (calls++ == 0) { entered.set_value(); releaseFut.wait(); }
                          return true;
                      });
    std::thread a([&] { reg.set("t", "n", 1); });
    ASSERT_EQ(entered.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);
    SetResult second = SetResult::Ok;
    std::thread b([&] { second = reg.set("t", "n", 2); });  // waits on the owner's apply mutex
    std::thread u([&] { reg.unregisterOwner("t"); });
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    release.set_value();
    a.join(); b.join(); u.join();
    // b either ran before the unregistration (calls==2, Ok) or was cut off (UnknownOwner, handler not called)
    EXPECT_TRUE(second == SetResult::UnknownOwner ? calls == 1 : (second == SetResult::Ok && calls == 2)) << calls;
    EXPECT_FALSE(reg.hasOwner("t"));
}

TEST(SettingsRegistry, ReplaceDescriptors_KeepsValidValueResetsInvalid_FiresSchemaChanged) {
    SettingsRegistry reg; Rec rec;
    reg.registerOwner("t", {simpleDesc("keep", SettingType::Int, 0, 0, 100), simpleDesc("reset", SettingType::Int, 0, 0, 100)},
                      recorder(rec));
    reg.set("t", "keep", 40);
    reg.set("t", "reset", 90);
    std::vector<std::string> events;
    reg.onSchemaChanged.subscribe([&](const std::string& o) { events.push_back(o); });
    reg.replaceDescriptors("t", {simpleDesc("keep", SettingType::Int, 0, 0, 100), simpleDesc("reset", SettingType::Int, 5, 0, 50)});
    EXPECT_EQ(reg.get("t", "keep").value(), 40);
    EXPECT_EQ(reg.get("t", "reset").value(), 5);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0], "t");
}

// Given values (a module's actual state of the keys it adds) win over the kept and default values when they validate;
// no onValueChanged (the schema carries them).
TEST(SettingsRegistry, ReplaceDescriptors_GivenValuesWhenValid) {
    SettingsRegistry reg;
    reg.registerOwner("t", {simpleDesc("old", SettingType::Int, 0, 0, 100)}, nullptr);
    reg.set("t", "old", 40);
    int valueEvents = 0;
    std::vector<nlohmann::json> atSchema;
    reg.onValueChanged.subscribe([&](const std::pair<std::string, std::string>&) { ++valueEvents; });
    reg.onSchemaChanged.subscribe([&](const std::string&) { atSchema.push_back(*reg.get("t", "added")); });
    reg.replaceDescriptors("t",
                           {simpleDesc("old", SettingType::Int, 0, 0, 100), simpleDesc("added", SettingType::Int, 1, 0, 100),
                            simpleDesc("bad", SettingType::Int, 3, 0, 100)},
                           {{"old", 7}, {"added", 60}, {"bad", 500}, {"unknown", 1}});
    EXPECT_EQ(reg.get("t", "old").value(), 7);
    EXPECT_EQ(reg.get("t", "added").value(), 60);
    EXPECT_EQ(reg.get("t", "bad").value(), 3) << "an invalid given value falls back to the default";
    EXPECT_FALSE(reg.get("t", "unknown").has_value());
    EXPECT_EQ(atSchema, (std::vector<nlohmann::json>{60}));
    EXPECT_EQ(valueEvents, 0);
}

// An owner name can be registered once: a second registration (e.g. an instance named like another module's owner)
// is refused and leaves the first owner, its handler and its values untouched.
TEST(SettingsRegistry, DuplicateRegistrationIsRefused) {
    SettingsRegistry reg; Rec first, second;
    int n = 0;
    reg.onSchemaChanged.subscribe([&](const std::string&) { ++n; });
    EXPECT_TRUE(reg.registerOwner("t", {gainDesc()}, recorder(first)));
    ASSERT_EQ(reg.set("t", "gain", 12.0), SetResult::Ok);
    EXPECT_FALSE(reg.registerOwner("t", {simpleDesc("other", SettingType::Bool, false)}, recorder(second)));
    EXPECT_EQ(n, 1);
    EXPECT_EQ(reg.get("t", "gain").value(), 12.0);
    EXPECT_FALSE(reg.get("t", "other").has_value());
    ASSERT_EQ(reg.set("t", "gain", 13.0), SetResult::Ok);
    EXPECT_EQ(first.calls.size(), 2u);
    EXPECT_TRUE(second.calls.empty());
    // After unregistering, the name is free again
    reg.unregisterOwner("t");
    EXPECT_TRUE(reg.registerOwner("t", {gainDesc()}, recorder(second)));
    EXPECT_EQ(n, 2);
}

TEST(SettingsRegistry, PositiveTypeCases) {
    SettingsRegistry reg; Rec rec;
    reg.registerOwner("t", {simpleDesc("i", SettingType::Int, 0, 0, 10), simpleDesc("b", SettingType::Bool, false),
                            simpleDesc("c", SettingType::Color, "#000000"),
                            simpleDesc("f", SettingType::Frequency, 100000000, 0, 2e9)},
                      recorder(rec));
    EXPECT_EQ(reg.set("t", "i", 7), SetResult::Ok);
    EXPECT_EQ(reg.set("t", "i", 7.5), SetResult::TypeMismatch);
    EXPECT_EQ(reg.set("t", "b", true), SetResult::Ok);
    EXPECT_EQ(reg.set("t", "b", 1), SetResult::TypeMismatch);
    EXPECT_EQ(reg.set("t", "c", "#1A2b3C"), SetResult::Ok);
    EXPECT_EQ(reg.set("t", "c", "red"), SetResult::OutOfRange);
    EXPECT_EQ(reg.set("t", "f", 99500000.5), SetResult::TypeMismatch);
    EXPECT_EQ(reg.set("t", "f", 101000000.0), SetResult::Ok);
    EXPECT_EQ(reg.get("t", "i").value(), 7);
    EXPECT_EQ(reg.get("t", "b").value(), true);
    EXPECT_EQ(reg.get("t", "c").value(), "#1A2b3C");
}

TEST(SettingsRegistry, CoercedValueIsStoredAndEmitted) {
    SettingsRegistry reg;
    reg.registerOwner("t", {gainDesc()}, [](const std::string&, nlohmann::json& v) {
        v = std::round(v.get<double>() * 2) / 2;  // snap to 0.5 steps
        return true;
    });
    std::vector<nlohmann::json> seen;
    reg.onValueChanged.subscribe([&](const std::pair<std::string, std::string>& kv) { seen.push_back(*reg.get(kv.first, kv.second)); });
    EXPECT_EQ(reg.set("t", "gain", 20.3), SetResult::Ok);
    EXPECT_EQ(reg.get("t", "gain").value(), 20.5);
    ASSERT_EQ(seen.size(), 1u);
    EXPECT_EQ(seen[0], 20.5);
}

TEST(SettingsRegistry, InvalidCoercionRejected) {
    SettingsRegistry reg;
    reg.registerOwner("t", {gainDesc()}, [](const std::string&, nlohmann::json& v) {
        v = 500.0;  // outside [0, 49.6]
        return true;
    });
    EXPECT_EQ(reg.set("t", "gain", 10.0), SetResult::Rejected);
    EXPECT_EQ(reg.get("t", "gain").value(), 30);  // unchanged default
}

// ---- Engine-evaluated visibility (visibleWhen), context variables, read-only settings ----

namespace {
SettingDescriptor boolDesc(const std::string& key, bool def, const std::string& visibleWhen = "") {
    SettingDescriptor d = simpleDesc(key, SettingType::Bool, def);
    d.visibleWhen = visibleWhen;
    return d;
}
nlohmann::json schemaEntry(const SettingsRegistry& reg, const std::string& owner, const std::string& key) {
    const nlohmann::json schema = reg.schema(owner);  // not a temporary: range-for over its member would dangle
    for (const auto& s : schema["settings"])
        if (s["key"] == key) return s;
    return nullptr;
}
// Records onValueChanged and onVisibilityChanged in one sequence ("value:<owner>/<key>", "visible:<owner>").
struct SeqRec {
    std::vector<std::string> seq;
    std::vector<VisibilityChange> changes;
    explicit SeqRec(SettingsRegistry& reg) {
        reg.onValueChanged.subscribe([this](const std::pair<std::string, std::string>& kv) { seq.push_back("value:" + kv.first + "/" + kv.second); });
        reg.onVisibilityChanged.subscribe([this](const VisibilityChange& c) {
            seq.push_back("visible:" + c.owner);
            changes.push_back(c);
        });
    }
};
}  // namespace

TEST(SettingsRegistry, SchemaHasVisibleFlag) {
    SettingsRegistry reg;
    reg.registerOwner("t", {boolDesc("a", false), boolDesc("b", false, "a")}, nullptr);
    EXPECT_EQ(schemaEntry(reg, "t", "a")["visible"], true);
    EXPECT_EQ(schemaEntry(reg, "t", "b")["visible"], false);
    EXPECT_EQ(schemaEntry(reg, "t", "b")["readOnly"], false);
    EXPECT_EQ(reg.visible("t", "b"), std::optional<bool>(false));
    EXPECT_EQ(reg.visible("t", "a"), std::optional<bool>(true));
    EXPECT_FALSE(reg.visible("t", "nope").has_value());
    EXPECT_FALSE(reg.visible("nope", "a").has_value());
}

TEST(SettingsRegistry, SetFlipsVisibilityAndEmits) {
    SettingsRegistry reg;
    reg.registerOwner("t", {boolDesc("a", false), boolDesc("b", false, "a"), boolDesc("c", false, "!a")}, nullptr);
    SeqRec rec(reg);
    ASSERT_EQ(reg.set("t", "a", true), SetResult::Ok);
    ASSERT_EQ(rec.changes.size(), 1u);
    EXPECT_EQ(rec.changes[0].owner, "t");
    EXPECT_EQ(rec.changes[0].visible, (std::map<std::string, bool>{{"b", true}, {"c", false}}));
    EXPECT_EQ(rec.seq, (std::vector<std::string>{"value:t/a", "visible:t"}));
    EXPECT_EQ(schemaEntry(reg, "t", "b")["visible"], true);
    // No flip, no event
    ASSERT_EQ(reg.set("t", "a", true), SetResult::Ok);
    EXPECT_EQ(rec.changes.size(), 1u);
}

TEST(SettingsRegistry, SetFlipsVisibilityOnlyForFlippedKeys) {
    SettingsRegistry reg;
    reg.registerOwner("t", {boolDesc("a", false), boolDesc("x", false), boolDesc("b", false, "a || x")}, nullptr);
    SeqRec rec(reg);
    ASSERT_EQ(reg.set("t", "x", true), SetResult::Ok);  // b: false -> true
    ASSERT_EQ(reg.set("t", "a", true), SetResult::Ok);  // b stays true: no event
    ASSERT_EQ(rec.changes.size(), 1u);
    EXPECT_EQ(rec.changes[0].visible, (std::map<std::string, bool>{{"b", true}}));
}

TEST(SettingsRegistry, SetFromModuleFlipsVisibility) {
    SettingsRegistry reg;
    reg.registerOwner("t", {boolDesc("a", false), boolDesc("b", false, "a")}, nullptr);
    SeqRec rec(reg);
    reg.setFromModule("t", "a", true);
    ASSERT_EQ(rec.changes.size(), 1u);
    EXPECT_EQ(rec.changes[0].visible, (std::map<std::string, bool>{{"b", true}}));
    EXPECT_EQ(rec.seq, (std::vector<std::string>{"value:t/a", "visible:t"}));
    EXPECT_EQ(reg.visible("t", "b"), std::optional<bool>(true));
}

TEST(SettingsRegistry, ContextVarsReevaluateAllOwners) {
    SettingsRegistry reg;
    reg.registerOwner("o1", {boolDesc("x", false, "@tier=='advanced'")}, nullptr);
    reg.registerOwner("o2", {boolDesc("y", false, "@tier=='advanced'"), boolDesc("z", false)}, nullptr);
    reg.registerOwner("o3", {boolDesc("w", false, "@source=='A'")}, nullptr);
    EXPECT_EQ(reg.visible("o1", "x"), std::optional<bool>(false));  // @tier starts as "simple"
    EXPECT_EQ(reg.visible("o3", "w"), std::optional<bool>(false));  // @source starts as ""
    SeqRec rec(reg);
    reg.setContext("@tier", "advanced");
    ASSERT_EQ(rec.changes.size(), 2u);
    std::map<std::string, std::map<std::string, bool>> byOwner;
    for (const auto& c : rec.changes) byOwner[c.owner] = c.visible;
    EXPECT_EQ(byOwner["o1"], (std::map<std::string, bool>{{"x", true}}));
    EXPECT_EQ(byOwner["o2"], (std::map<std::string, bool>{{"y", true}}));
    reg.setContext("@tier", "advanced");  // unchanged: no events
    EXPECT_EQ(rec.changes.size(), 2u);
    reg.setContext("@source", "A");
    ASSERT_EQ(rec.changes.size(), 3u);
    EXPECT_EQ(rec.changes[2].owner, "o3");
    EXPECT_EQ(schemaEntry(reg, "o3", "w")["visible"], true);
    // An owner registered later is evaluated against the current context, without a visibility event
    reg.registerOwner("o4", {boolDesc("v", false, "@tier=='advanced' && @source=='A'")}, nullptr);
    EXPECT_EQ(reg.visible("o4", "v"), std::optional<bool>(true));
    EXPECT_EQ(rec.changes.size(), 3u);
}

TEST(SettingsRegistry, UnparseableExpressionIsVisible) {
    SettingsRegistry reg;
    reg.registerOwner("t", {boolDesc("a", false), boolDesc("b", false, "a &&& (")}, nullptr);
    EXPECT_EQ(reg.visible("t", "b"), std::optional<bool>(true));
    SeqRec rec(reg);
    reg.set("t", "a", true);
    reg.set("t", "a", false);
    EXPECT_TRUE(rec.changes.empty());
    EXPECT_EQ(schemaEntry(reg, "t", "b")["visible"], true);
}

TEST(SettingsRegistry, ReplaceDescriptorsReportsFlippedSurvivingKeys) {
    SettingsRegistry reg;
    reg.registerOwner("t", {boolDesc("a", false), boolDesc("b", false, "a"), boolDesc("gone", false, "a")}, nullptr);
    SeqRec rec(reg);
    reg.onSchemaChanged.subscribe([&](const std::string&) { rec.seq.push_back("schema"); });
    // b becomes visible (reported), gone is removed and fresh is new (neither reported)
    reg.replaceDescriptors("t", {boolDesc("a", false), boolDesc("b", false, "!a"), boolDesc("fresh", false, "a")});
    ASSERT_EQ(rec.changes.size(), 1u);
    EXPECT_EQ(rec.changes[0].visible, (std::map<std::string, bool>{{"b", true}}));
    EXPECT_EQ(rec.seq, (std::vector<std::string>{"schema", "visible:t"}));
    EXPECT_EQ(reg.visible("t", "fresh"), std::optional<bool>(false));
}

TEST(SettingsRegistry, HandlerSetContextEmitsAfterValueChanged) {
    // A handler that changes a context variable (as core's ui.tier does) must not let the visibility change overtake
    // the value change that caused it.
    SettingsRegistry reg;
    reg.registerOwner("ctx", {simpleDesc("tier", SettingType::String, "simple")},
                      [&](const std::string&, nlohmann::json& v) {
                          reg.setContext("@tier", v);
                          return true;
                      });
    reg.registerOwner("t", {boolDesc("x", false, "@tier=='advanced'")}, nullptr);
    SeqRec rec(reg);
    ASSERT_EQ(reg.set("ctx", "tier", "advanced"), SetResult::Ok);
    EXPECT_EQ(rec.seq, (std::vector<std::string>{"value:ctx/tier", "visible:t"}));
    // A rejected set still delivers the context change the handler made
    rec.seq.clear();
    reg.unregisterOwner("ctx");
    reg.registerOwner("ctx", {simpleDesc("tier", SettingType::String, "simple")},
                      [&](const std::string&, nlohmann::json& v) {
                          reg.setContext("@tier", v);
                          return false;
                      });
    ASSERT_EQ(reg.set("ctx", "tier", "simple"), SetResult::Rejected);
    EXPECT_EQ(rec.seq, (std::vector<std::string>{"visible:t"}));
}

TEST(SettingsRegistry, ReadOnlyRejectsSet) {
    SettingsRegistry reg;
    SettingDescriptor level = simpleDesc("level", SettingType::Float, -20.0, -100, 0);
    level.readOnly = true;
    int handlerCalls = 0;
    reg.registerOwner("t", {level}, [&](const std::string&, nlohmann::json&) { ++handlerCalls; return true; });
    EXPECT_EQ(reg.set("t", "level", -10.0), SetResult::ReadOnly);
    EXPECT_EQ(handlerCalls, 0);
    ASSERT_TRUE(reg.get("t", "level").has_value());
    EXPECT_TRUE(reg.get("t", "level")->is_null());
    auto e = schemaEntry(reg, "t", "level");
    EXPECT_EQ(e["readOnly"], true);
    EXPECT_TRUE(e["value"].is_null());
    EXPECT_EQ(e["default"], -20.0);
    reg.setFromModule("t", "level", -5.0);  // telemetry carries the value; the registry keeps null
    EXPECT_TRUE(reg.get("t", "level")->is_null());
    reg.replaceDescriptors("t", {level});
    EXPECT_TRUE(reg.get("t", "level")->is_null());
}

TEST(SettingsRegistry, FileSchemaHasExtensions) {
    SettingsRegistry reg;
    SettingDescriptor f = simpleDesc("path", SettingType::File, "");
    f.fileExtensions = {".wav"};
    reg.registerOwner("t", {f, simpleDesc("n", SettingType::Int, 0)}, nullptr);
    EXPECT_EQ(schemaEntry(reg, "t", "path")["fileExtensions"], nlohmann::json::array({".wav"}));
    EXPECT_FALSE(schemaEntry(reg, "t", "n").contains("fileExtensions"));
}

// Concurrent setFromModule on the same owner (module worker threads) with visibility flips: the registry's final
// visibility state matches the final value.
TEST(SettingsRegistry, ConcurrentFlipsEndConsistent) {
    SettingsRegistry reg;
    reg.registerOwner("t", {boolDesc("a", false), boolDesc("b", false, "a")}, nullptr);
    std::atomic<int> events{0};
    reg.onVisibilityChanged.subscribe([&](const VisibilityChange&) { events++; });
    std::thread t1([&] { for (int i = 0; i < 2000; i++) reg.setFromModule("t", "a", i % 2 == 0); });
    std::thread t2([&] { for (int i = 0; i < 2000; i++) reg.setFromModule("t", "a", i % 3 == 0); });
    t1.join();
    t2.join();
    EXPECT_EQ(reg.visible("t", "b"), std::optional<bool>(reg.get("t", "a")->get<bool>()));
    EXPECT_GT(events.load(), 0);
}

// ZeeSDR 1d: a handler's plain-language reason reaches the caller of set(), and does not leak into later calls or
// into an enclosing handler's set().
TEST(SettingsRegistry, RejectReasonReachesCaller) {
    SettingsRegistry reg;
    bool reject = true;
    reg.registerOwner("t", {gainDesc(), modeDesc()}, [&](const std::string& k, nlohmann::json&) {
        if (k == "mode") {
            EXPECT_EQ(reg.set("t", "gain", 5), SetResult::Rejected);  // nested: rejected with its own reason
            EXPECT_EQ(SettingsRegistry::lastRejectReason(), "Stop first.");
            SettingsRegistry::rejectReason("Mode is busy.");
            return false;
        }
        if (reject) SettingsRegistry::rejectReason("Stop first.");
        return !reject;
    });
    EXPECT_EQ(reg.set("t", "gain", 12), SetResult::Rejected);
    EXPECT_EQ(SettingsRegistry::lastRejectReason(), "Stop first.");
    EXPECT_EQ(reg.set("t", "gain", 1000), SetResult::OutOfRange);
    EXPECT_EQ(SettingsRegistry::lastRejectReason(), "") << "a later set() clears it";
    EXPECT_EQ(reg.set("t", "mode", "NFM"), SetResult::Rejected);
    EXPECT_EQ(SettingsRegistry::lastRejectReason(), "Mode is busy.");
    reject = false;
    EXPECT_EQ(reg.set("t", "gain", 12), SetResult::Ok);
    EXPECT_EQ(SettingsRegistry::lastRejectReason(), "");
}

// ABI v3 / ruling I3: a "folder" setting holds an absolute local drive path (no UNC, no \\?\), at most 1024 bytes of
// valid UTF-8, no NUL and no ".." segment. Anything else that is a string is out of range; a non-string is a type
// mismatch.
TEST(Registry, FolderValidation) {
    SettingsRegistry reg;
    SettingDescriptor d;
    d.key = "folder";
    d.label = "Folder";
    d.type = SettingType::Folder;
    d.defaultValue = "C:\\Rec";
    d.help.shortText = "Where recordings go";
    reg.registerOwner("t", {d}, [](const std::string&, nlohmann::json&) { return true; });
    EXPECT_EQ(reg.set("t", "folder", "C:\\Rec"), SetResult::Ok);
    EXPECT_EQ(reg.set("t", "folder", "d:\\Recordings\\Radio 1"), SetResult::Ok);
    EXPECT_EQ(reg.set("t", "folder", "C:\\"), SetResult::Ok);
    EXPECT_EQ(reg.set("t", "folder", "C:\\Users\\T\xC3\xABst\\\xE7\x94\xA8"), SetResult::Ok);  // non-ASCII
    EXPECT_EQ(reg.set("t", "folder", "C:\\a..b\\c"), SetResult::Ok);  // ".." inside a name is not a segment

    EXPECT_EQ(reg.set("t", "folder", "rec"), SetResult::OutOfRange);
    EXPECT_EQ(reg.set("t", "folder", ""), SetResult::Ok) << "\"\" means unset (the module's default folder)";
    EXPECT_EQ(reg.set("t", "folder", "C:rec"), SetResult::OutOfRange);
    EXPECT_EQ(reg.set("t", "folder", "\\\\nas\\share\\rec"), SetResult::OutOfRange);  // UNC: not in 3a (I3)
    EXPECT_EQ(reg.set("t", "folder", "\\\\?\\C:\\rec"), SetResult::OutOfRange);
    EXPECT_EQ(reg.set("t", "folder", "C:\\a\\..\\b"), SetResult::OutOfRange);
    EXPECT_EQ(reg.set("t", "folder", "C:\\a\\.."), SetResult::OutOfRange);
    EXPECT_EQ(reg.set("t", "folder", "C:/a/../b"), SetResult::OutOfRange);
    EXPECT_EQ(reg.set("t", "folder", std::string("C:\\a\0b", 7)), SetResult::OutOfRange);
    EXPECT_EQ(reg.set("t", "folder", "C:\\" + std::string(1022, 'a')), SetResult::OutOfRange);  // 1025 bytes
    EXPECT_EQ(reg.set("t", "folder", "C:\\" + std::string(1021, 'a')), SetResult::Ok);          // 1024 bytes
    EXPECT_EQ(reg.set("t", "folder", "C:\\\xFF"), SetResult::OutOfRange);                        // not UTF-8
    EXPECT_EQ(reg.set("t", "folder", 5), SetResult::TypeMismatch);
    EXPECT_EQ(reg.schema("t")["settings"][0]["type"], "folder");
    EXPECT_FALSE(reg.schema("t")["settings"][0].contains("fileExtensions"));

    EXPECT_EQ(folderPathProblem("C:\\Rec"), "");
    EXPECT_NE(folderPathProblem("\\\\nas\\share"), "");
    EXPECT_EQ(folderPathProblem(""), "");

    // Review M4: the full Windows rule list (docs/module-porting.md, "Folder settings")
    for (const char* bad : {"C:\\a:b", "C:\\a<b", "C:\\a>b", "C:\\a\"b", "C:\\a|b", "C:\\a?b", "C:\\a*b", "C:\\a\x01" "b",
                            "C:\\a\tb", "C:\\a\\b ", "C:\\a\\b.", "C:\\a. \\b", "C:\\CON", "C:\\con", "C:\\x\\nul.txt",
                            "C:\\PRN", "C:\\aux.log", "C:\\COM1", "C:\\lpt9", "C:\\LPT1.wav\\x", "C:\\..", "C:\\/..", "C:\\.",
                            "1:\\a", "C:\\\xC3\xA9:x"})
        EXPECT_EQ(reg.set("t", "folder", bad), SetResult::OutOfRange) << bad;
    for (const char* good : {"C:\\COM10", "C:\\console", "C:\\LPT0", "C:\\a\\\\b", "C:\\Rec\\", "C:\\.hidden",
                             "C:\\my.recordings", "C:\\a b\\c"})
        EXPECT_EQ(reg.set("t", "folder", good), SetResult::Ok) << good;

    // Shell parity: Windows trims spaces before the extension ("NUL .txt" is NUL), and CONIN$ / CONOUT$ are devices
    for (const char* bad : {"C:\\NUL .txt", "C:\\con  .log\\x", "C:\\COM3 .wav", "C:\\CONIN$", "C:\\conout$", "C:\\CONIN$.txt",
                            "C:\\x\\CONOUT$ .log"})
        EXPECT_EQ(reg.set("t", "folder", bad), SetResult::OutOfRange) << bad;
    for (const char* good : {"C:\\NULL .txt", "C:\\CONIN", "C:\\CONIN$x", "C:\\my NUL.txt"})
        EXPECT_EQ(reg.set("t", "folder", good), SetResult::Ok) << good;

    // Review M6: the superscript digits Windows reserves too (COM1/2/3 and LPT1/2/3 written as superscripts), case folded
    // for ASCII only
    for (const char* bad : {"C:\\COM\xC2\xB9", "C:\\com\xC2\xB2.txt", "C:\\LPT\xC2\xB3", "C:\\x\\lpt\xC2\xB9 .log"})
        EXPECT_EQ(reg.set("t", "folder", bad), SetResult::OutOfRange) << bad;
    for (const char* good : {"C:\\COM\xC2\xB9" "0", "C:\\COM\xC2\xBC", "C:\\LPT\xE2\x81\xB4", "C:\\CON\xC4\xB1N$"})
        EXPECT_EQ(reg.set("t", "folder", good), SetResult::Ok) << good;
    // The message names the trimmed base name as typed
    EXPECT_EQ(zeesdr::folderPathProblem("C:\\x\\nul  .txt"), "it contains the reserved Windows name nul");
    EXPECT_EQ(zeesdr::folderPathProblem("C:\\COM\xC2\xB2.wav"), "it contains the reserved Windows name COM\xC2\xB2");
}
