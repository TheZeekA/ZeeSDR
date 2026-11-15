// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>
#include <zeesdr/settings/registry.h>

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
    return [&r](const std::string& k, const nlohmann::json& v) { r.calls.emplace_back(k, v); return r.ret; };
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
