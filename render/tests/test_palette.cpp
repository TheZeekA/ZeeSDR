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
    EXPECT_EQ(p[0].stops.size(), 5u);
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
