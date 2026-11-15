// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>
#include <zeesdr/settings/registry.h>
#include <atomic>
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
            while (!aInside) std::this_thread::yield();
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
