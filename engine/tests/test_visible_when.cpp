// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>
#include <zeesdr/settings/visible_when.h>
#include <map>

using namespace zeesdr;
using nlohmann::json;

namespace {
VisibleWhen mustParse(std::string_view e) {
    auto r = VisibleWhen::parse(e);
    EXPECT_TRUE(std::holds_alternative<VisibleWhen>(r)) << e;
    if (!std::holds_alternative<VisibleWhen>(r)) return std::get<VisibleWhen>(VisibleWhen::parse(""));
    return std::get<VisibleWhen>(r);
}
std::string parseError(std::string_view e) {
    auto r = VisibleWhen::parse(e);
    EXPECT_TRUE(std::holds_alternative<std::string>(r)) << e;
    return std::holds_alternative<std::string>(r) ? std::get<std::string>(r) : "";
}
VisibleWhenContext ctxOf(std::map<std::string, json> m) {
    return {[m](std::string_view id) -> std::optional<json> {
        auto it = m.find(std::string(id));
        if (it == m.end()) return std::nullopt;
        return it->second;
    }};
}
}

TEST(VisibleWhen, Empty) {
    EXPECT_TRUE(mustParse("").evaluate(ctxOf({})));
    EXPECT_TRUE(mustParse("   ").evaluate(ctxOf({})));
}
TEST(VisibleWhen, Negation) {
    EXPECT_TRUE(mustParse("!agc").evaluate(ctxOf({{"agc", false}})));
    EXPECT_FALSE(mustParse("!agc").evaluate(ctxOf({{"agc", true}})));
    EXPECT_TRUE(mustParse("!!agc").evaluate(ctxOf({{"agc", true}})));
}
TEST(VisibleWhen, AndOr) {
    auto v = mustParse("mode=='WFM' && !stereo || @tier=='advanced'");
    EXPECT_TRUE(v.evaluate(ctxOf({{"mode", "WFM"}, {"stereo", false}, {"@tier", "simple"}})));
    EXPECT_FALSE(v.evaluate(ctxOf({{"mode", "WFM"}, {"stereo", true}, {"@tier", "simple"}})));
    EXPECT_TRUE(v.evaluate(ctxOf({{"mode", "USB"}, {"stereo", true}, {"@tier", "advanced"}})));
    EXPECT_FALSE(v.evaluate(ctxOf({{"mode", "USB"}, {"stereo", false}, {"@tier", "simple"}})));
}
TEST(VisibleWhen, Parens) {
    auto v = mustParse("a && (b || c)");
    EXPECT_TRUE(v.evaluate(ctxOf({{"a", true}, {"b", false}, {"c", true}})));
    EXPECT_FALSE(v.evaluate(ctxOf({{"a", false}, {"b", true}, {"c", true}})));
    EXPECT_FALSE(mustParse("!(a || b)").evaluate(ctxOf({{"a", false}, {"b", true}})));
}
TEST(VisibleWhen, UnknownIdentIsFalse) {
    EXPECT_FALSE(mustParse("nope").evaluate(ctxOf({})));
    EXPECT_FALSE(mustParse("nope=='x'").evaluate(ctxOf({})));
    EXPECT_TRUE(mustParse("!nope").evaluate(ctxOf({})));
}
TEST(VisibleWhen, ParseErrors) {
    EXPECT_NE(parseError("mode ==").find("col 8"), std::string::npos);
    EXPECT_NE(parseError("(a").find("col 3"), std::string::npos);
    EXPECT_NE(parseError("a &&").find("col 5"), std::string::npos);
    EXPECT_EQ(parseError("a b").rfind("col 3", 0), 0u);
    EXPECT_EQ(parseError("a == 'x").rfind("col ", 0), 0u);
}
TEST(VisibleWhen, IdentifiersListed) {
    auto v = mustParse("a && (b || @source=='x')");
    std::vector<std::string> expect{"a", "b", "@source"};
    EXPECT_EQ(v.identifiers(), expect);
}
TEST(VisibleWhen, Truthiness) {
    auto c = ctxOf({{"b", true}, {"z", 0}, {"n", 2.5}, {"s", "x"}, {"e", ""}, {"nul", nullptr}});
    EXPECT_TRUE(mustParse("b").evaluate(c));
    EXPECT_FALSE(mustParse("z").evaluate(c));
    EXPECT_TRUE(mustParse("n").evaluate(c));
    EXPECT_TRUE(mustParse("s").evaluate(c));
    EXPECT_FALSE(mustParse("e").evaluate(c));
    EXPECT_FALSE(mustParse("nul").evaluate(c));
}
TEST(VisibleWhen, LiteralsAndComparison) {
    auto c = ctxOf({{"bw", 15000}, {"on", true}, {"s", "it's"}, {"a.b", 3}});
    EXPECT_TRUE(mustParse("bw == 15000").evaluate(c));
    EXPECT_TRUE(mustParse("bw == 15000.0").evaluate(c));
    EXPECT_TRUE(mustParse("bw != -1").evaluate(c));
    EXPECT_TRUE(mustParse("on == true").evaluate(c));
    EXPECT_TRUE(mustParse("on != false").evaluate(c));
    EXPECT_TRUE(mustParse(R"(s == 'it\'s')").evaluate(c));
    EXPECT_TRUE(mustParse(R"(bs == 'a\\b')").evaluate(ctxOf({{"bs", "a\\b"}})));
    EXPECT_TRUE(mustParse("a.b == 3").evaluate(c));
    EXPECT_FALSE(mustParse("bw == '15000'").evaluate(c));  // mismatched types: not equal
    EXPECT_TRUE(mustParse("bw != '15000'").evaluate(c));
}

TEST(VisibleWhen, DeepNegation) {
    EXPECT_NE(parseError(std::string(10000, '!') + "a").find("col "), std::string::npos);
    EXPECT_TRUE(std::holds_alternative<VisibleWhen>(VisibleWhen::parse(std::string(60, '!') + "a")));
}
TEST(VisibleWhen, DeepParens) {
    EXPECT_NE(parseError(std::string(10000, '(')).find("col "), std::string::npos);
    EXPECT_NE(parseError(std::string(100, '(') + "a" + std::string(100, ')')).find("deeply nested"), std::string::npos);
}
TEST(VisibleWhen, LongFlatChain) {
    std::string e = "a";
    while (e.size() + 3 <= 4000) e += "||a";
    auto v = mustParse(e);
    EXPECT_TRUE(v.evaluate(ctxOf({{"a", true}})));
    EXPECT_FALSE(v.evaluate(ctxOf({{"a", false}})));
    std::string f = "a";
    while (f.size() + 3 <= 4000) f += "&&a";
    EXPECT_TRUE(mustParse(f).evaluate(ctxOf({{"a", true}})));
}
TEST(VisibleWhen, TooLong) {
    std::string e = "a";
    while (e.size() <= 4096) e += "||a";
    EXPECT_EQ(parseError(e), "col 1: expression too long");
}
TEST(VisibleWhen, GroupOnLeftOfComparisonRejected) {
    EXPECT_NE(parseError("(a) == 1").find("col 5"), std::string::npos);
}
TEST(VisibleWhen, IntegerExactness) {
    auto c = ctxOf({{"big", 9007199254740993LL}});
    EXPECT_TRUE(mustParse("big == 9007199254740993").evaluate(c));
    EXPECT_FALSE(mustParse("big == 9007199254740992").evaluate(c));
}
