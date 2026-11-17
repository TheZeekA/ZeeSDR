// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>

#include <cstdlib>
#include <string>

#include "core/json_guard.h"
#include "core/palette.h"

using namespace zsr;

namespace {
int ch(uint32_t px, int shift) { return static_cast<int>((px >> shift) & 0xFF); }
}  // namespace

TEST(Palette, BuiltinsParse) {
    const auto& p = builtinPalettes();
    ASSERT_EQ(p.size(), 7u);
    const char* names[] = {"Aurora", "Ember", "Ocean", "Viridis", "Turbo", "Grayscale", "Cividis"};
    for (size_t i = 0; i < 7; ++i) EXPECT_EQ(p[i].name, names[i]);
    EXPECT_EQ(p[0].stops.size(), 6u);  // Aurora: Night, Deep (final review item 6), Signal cyan, violet, pink, warm white
    EXPECT_EQ(p[6].stops.size(), 10u);
}

TEST(Palette, AuroraLutEndpoints) {
    auto lut = buildLut(builtinPalettes()[0]);
    EXPECT_EQ(lut[0], 0xFF20100Bu);    // #0B1020 as 0xAABBGGRR
    EXPECT_EQ(lut[255], 0xFFEDF7FFu);  // #FFF7ED
    EXPECT_NEAR(ch(lut[89], 0), 0x22, 2);
    EXPECT_NEAR(ch(lut[89], 8), 0xD3, 2);
    EXPECT_NEAR(ch(lut[89], 16), 0xEE, 2);
    EXPECT_EQ(ch(lut[89], 24), 255);
    // Deep #141B33 at 0.2 (lut[51]): the noise floor, which auto-levels place at t <= 0.12, stays dark (Night -> Deep), not teal.
    EXPECT_NEAR(ch(lut[51], 0), 0x14, 2);
    EXPECT_NEAR(ch(lut[51], 8), 0x1B, 2);
    EXPECT_NEAR(ch(lut[51], 16), 0x33, 2);
}

TEST(Palette, SdrppColormapImported) {
    Palette p;
    std::string err;
    ASSERT_TRUE(parsePaletteJson(R"({"name":"Classic","author":"Ryzerth","map":["#000020","#000030","#FFFFFF"]})", p, err))
        << err;
    EXPECT_EQ(p.name, "Classic");
    ASSERT_EQ(p.stops.size(), 3u);
    EXPECT_FLOAT_EQ(p.stops[0].pos, 0.0f);
    EXPECT_FLOAT_EQ(p.stops[1].pos, 0.5f);
    EXPECT_FLOAT_EQ(p.stops[2].pos, 1.0f);
    EXPECT_EQ(p.stops[1].b, 0x30);
}

TEST(Palette, ColorsEvenlySpaced) {
    Palette p;
    std::string err;
    ASSERT_TRUE(parsePaletteJson(R"({"name":"T","colors":["#000000","#808080","#FFFFFF","#FF0000","#00FF00"]})", p, err))
        << err;
    ASSERT_EQ(p.stops.size(), 5u);
    for (size_t i = 0; i < 5; ++i) EXPECT_FLOAT_EQ(p.stops[i].pos, 0.25f * static_cast<float>(i));
}

TEST(Palette, MissingNameAndAlphaIgnored) {
    Palette p;
    std::string err;
    ASSERT_TRUE(parsePaletteJson(R"({"colors":["#00000011","#FFFFFF80"]})", p, err)) << err;
    EXPECT_EQ(p.name, "Imported");
    EXPECT_EQ(buildLut(p)[255], 0xFFFFFFFFu);
}

TEST(Palette, RejectsHostileInput) {
    auto bad = [](const std::string& json) {
        Palette p;
        std::string err;
        bool ok = parsePaletteJson(json, p, err);
        EXPECT_FALSE(ok) << json.substr(0, 80);
        EXPECT_FALSE(err.empty()) << json.substr(0, 80);
    };
    bad(R"({"name":"x","colors":["#000000"]})");
    bad(R"({"name":"x","colors":["#12345","#FFFFFF"]})");
    bad(R"({"name":"x","stops":[{"pos":0,"color":"#000000"},{"pos":0.7,"color":"#111111"},{"pos":0.5,"color":"#222222"},{"pos":1,"color":"#FFFFFF"}]})");
    bad(R"({"name":"x","stops":[{"pos":"x","color":"#000000"},{"pos":1,"color":"#FFFFFF"}]})");
    bad(std::string(10000, '[') + std::string(10000, ']'));
    bad(std::string(2u << 20, ' '));
    bad(std::string("{\"name\":\"\xC3\x28\",\"colors\":[\"#000000\",\"#FFFFFF\"]}"));
    bad(R"({"name":"x","stops":[{"pos":0.1,"color":"#000000"},{"pos":1,"color":"#FFFFFF"}]})");
    bad(R"({"name":"x","stops":[{"pos":0,"color":"#000000"},{"pos":0.9,"color":"#FFFFFF"}]})");
    bad(R"({"name":"","colors":["#000000","#FFFFFF"]})");
    bad(std::string(R"({"name":")") + std::string(65, 'a') + R"(","colors":["#000000","#FFFFFF"]})");
    bad(R"([1,2])");
    bad("");
}

TEST(Palette, JsonGuard) {
    std::string err;
    EXPECT_TRUE(checkJsonInput(R"({"a":[1,2,{"b":"]]]]"}]})", 1024, 8, err));
    // Brackets inside strings (with escapes) do not count towards depth.
    EXPECT_TRUE(checkJsonInput("[\"[[[[[[[[[[[[\\\"[[[[\"]", 1024, 2, err));
    EXPECT_FALSE(checkJsonInput(R"([[[]]])", 1024, 2, err));
    EXPECT_FALSE(checkJsonInput("[]", 1, 8, err));
}

namespace {
std::string stopsJson(size_t n) {
    std::string j = R"({"name":"N","colors":[)";
    for (size_t i = 0; i < n; ++i) j += (i ? ",\"#102030\"" : "\"#102030\"");
    return j + "]}";
}
bool parses(const std::string& j, std::string* errOut = nullptr) {
    Palette p;
    std::string err;
    bool ok = parsePaletteJson(j, p, err);
    if (!ok) EXPECT_FALSE(err.empty());
    if (errOut) *errOut = err;
    return ok;
}
std::string withPos(const std::string& first, const std::string& last) {
    return R"({"name":"x","stops":[{"pos":)" + first + R"(,"color":"#000000"},{"pos":)" + last +
           R"(,"color":"#FFFFFF"}]})";
}
}  // namespace

TEST(Palette, StopCountBoundaries) {
    EXPECT_TRUE(parses(stopsJson(1024)));
    EXPECT_FALSE(parses(stopsJson(1025)));
    EXPECT_FALSE(parses(stopsJson(1)));
    EXPECT_TRUE(parses(stopsJson(2)));
}

TEST(Palette, DepthBoundaries) {
    // Unknown keys are ignored; the object itself is depth 1.
    auto nested = [](int arrays) {
        return R"({"name":"x","colors":["#000000","#FFFFFF"],"extra":)" + std::string(static_cast<size_t>(arrays), '[') +
               std::string(static_cast<size_t>(arrays), ']') + "}";
    };
    EXPECT_TRUE(parses(nested(7)));   // depth 8
    EXPECT_FALSE(parses(nested(8)));  // depth 9
}

TEST(Palette, SizeBoundaries) {
    std::string base = stopsJson(2);
    std::string exact = base + std::string((1u << 20) - base.size(), ' ');
    ASSERT_EQ(exact.size(), 1u << 20);
    EXPECT_TRUE(parses(exact));
    EXPECT_FALSE(parses(exact + " "));
}

TEST(Palette, PositionValidation) {
    EXPECT_TRUE(parses(withPos("0", "1")));
    EXPECT_FALSE(parses(withPos("0", "1e999")));
    EXPECT_FALSE(parses(withPos("-1e999", "1")));
    EXPECT_FALSE(parses(withPos("-0.5", "1")));
    EXPECT_FALSE(parses(withPos("0", "1.5")));
    EXPECT_FALSE(parses(withPos("0", "null")));
    // Duplicate positions are not strictly increasing.
    EXPECT_FALSE(parses(
        R"({"name":"x","stops":[{"pos":0,"color":"#000000"},{"pos":0.5,"color":"#111111"},{"pos":0.5,"color":"#222222"},{"pos":1,"color":"#FFFFFF"}]})"));
}

TEST(Palette, NameAndColourValidation) {
    EXPECT_FALSE(parses(R"({"name":5,"colors":["#000000","#FFFFFF"]})"));
    EXPECT_FALSE(parses(R"({"name":null,"colors":["#000000","#FFFFFF"]})"));
    EXPECT_TRUE(parses(std::string(R"({"name":")") + std::string(64, 'a') + R"(","colors":["#000000","#FFFFFF"]})"));
    EXPECT_FALSE(parses(R"({"name":"x","colors":["#GGGGGG","#FFFFFF"]})"));
    EXPECT_FALSE(parses(R"({"name":"x","colors":["#000000ZZ","#FFFFFF"]})"));
    EXPECT_FALSE(parses(R"({"name":"x","colors":["000000","#FFFFFF"]})"));
    EXPECT_FALSE(parses(R"({"name":"x","colors":[5,"#FFFFFF"]})"));
    EXPECT_FALSE(parses(R"({"name":"x","colors":["#0000000","#FFFFFF"]})"));
}

TEST(Palette, JsonGuardUtf8) {
    std::string err;
    auto ok = [&](const std::string& s) { return checkJsonInput(s, 1024, 8, err); };
    EXPECT_TRUE(ok("\"\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\""));  // 2, 3 and 4-byte sequences
    for (const char* bad : {"\"\xC3\x28\"",          // bad continuation
                            "\"\xC0\xAF\"",          // overlong '/'
                            "\"\xC1\xBF\"",          // overlong
                            "\"\xE0\x80\xAF\"",      // overlong 3-byte
                            "\"\xF0\x80\x80\xAF\"",  // overlong 4-byte
                            "\"\xED\xA0\x80\"",      // surrogate U+D800
                            "\"\xED\xBF\xBF\"",      // surrogate U+DFFF
                            "\"\xF4\x90\x80\x80\"",  // > U+10FFFF
                            "\"\xF5\x80\x80\x80\"",  // invalid lead
                            "\"\x80\"",              // stray continuation
                            "\"\xE2\x82\"",          // truncated
                            "\"\xFF\""}) {
        err.clear();
        EXPECT_FALSE(ok(bad)) << bad;
        EXPECT_FALSE(err.empty());
    }
}

TEST(Palette, JsonGuardDepthAndFlood) {
    std::string err;
    EXPECT_TRUE(checkJsonInput(std::string(8, '[') + std::string(8, ']'), 1 << 20, 8, err));
    err.clear();
    EXPECT_FALSE(checkJsonInput(std::string(9, '[') + std::string(9, ']'), 1 << 20, 8, err));
    EXPECT_FALSE(err.empty());
    err.clear();
    EXPECT_FALSE(checkJsonInput(std::string(10000, '['), 1 << 20, 8, err));  // flood without closers
    EXPECT_FALSE(err.empty());
    err.clear();
    EXPECT_FALSE(checkJsonInput(std::string(10000, '{'), 1 << 20, 8, err));
    // Sequential (not nested) containers do not accumulate depth.
    std::string flat;
    for (int i = 0; i < 100; ++i) flat += "[]";
    EXPECT_TRUE(checkJsonInput(flat, 1 << 20, 8, err));
    // Size boundary.
    EXPECT_TRUE(checkJsonInput(std::string(16, ' '), 16, 8, err));
    EXPECT_FALSE(checkJsonInput(std::string(17, ' '), 16, 8, err));
}
