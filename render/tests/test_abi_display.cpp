// SPDX-License-Identifier: GPL-3.0-or-later
// Display settings and palette ABI through zeesdr_render.dll (offscreen, WARP unless ZSR_TEST_ADAPTER says otherwise).
#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <string>
#include <vector>

#include "support/test_env.h"
#include "zeesdr_render.h"

using namespace zsr_test;

namespace {

struct Renderer {
    zsr_renderer* r = nullptr;
    Renderer() {
        zsr_create_desc d = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, 64, 64);
        if (zsr_create(&d, &r) != ZSR_OK) {
            ADD_FAILURE() << zsr_last_error();
            r = nullptr;
        }
    }
    ~Renderer() { zsr_destroy(r); }
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
};

zsr_display_settings defaults() {
    zsr_display_settings d{};
    d.struct_size = sizeof d;
    EXPECT_EQ(zsr_display_defaults(&d), ZSR_OK);
    return d;
}

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

}  // namespace

TEST(AbiDisplay, DefaultsAsDocumented) {
    const zsr_display_settings d = defaults();
    EXPECT_EQ(d.struct_size, sizeof(zsr_display_settings));
    EXPECT_EQ(d.palette, 0);
    EXPECT_EQ(d.auto_levels, 1);
    EXPECT_FLOAT_EQ(d.min_db, -110.0f);
    EXPECT_FLOAT_EQ(d.max_db, -30.0f);
    EXPECT_FLOAT_EQ(d.contrast, 1.0f);
    EXPECT_EQ(d.reduction, ZSR_REDUCE_PEAK);
    EXPECT_FLOAT_EQ(d.split, 0.3f);
    EXPECT_EQ(d.features, ZSR_FEAT_GLOW | ZSR_FEAT_FILL | ZSR_FEAT_PEAK_HOLD | ZSR_FEAT_TIME_TICKS |
                              ZSR_FEAT_VIGNETTE | ZSR_FEAT_BAND_STRIP | ZSR_FEAT_BOOKMARKS | ZSR_FEAT_CROSSHAIR);
    EXPECT_FLOAT_EQ(d.spectrum_averaging, 0.3f);
    EXPECT_FLOAT_EQ(d.peak_hold_decay_db_s, 10.0f);
    EXPECT_EQ(d.max_fps, 0);
    EXPECT_EQ(d.theme, ZSR_THEME_DARK);

    zsr_display_settings undersized{};
    undersized.struct_size = 8;
    EXPECT_EQ(zsr_display_defaults(&undersized), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_display_defaults(nullptr), ZSR_ERR_INVALID_ARG);

    Renderer r;
    ASSERT_NE(r.r, nullptr);
    EXPECT_EQ(zsr_set_display(r.r, &d), ZSR_OK) << zsr_last_error();  // the defaults themselves are valid
}

// Final review item 5: a larger caller struct keeps its struct_size and the bytes past v1; a short one is refused and
// left untouched.
TEST(AbiDisplay, DefaultsKeepCallerStructSize) {
    struct Larger {
        zsr_display_settings v1;
        uint8_t future[16];
    };
    Larger big{};
    std::memset(&big, 0xA5, sizeof big);
    big.v1.struct_size = static_cast<uint32_t>(sizeof big);
    ASSERT_EQ(zsr_display_defaults(&big.v1), ZSR_OK) << zsr_last_error();
    EXPECT_EQ(big.v1.struct_size, static_cast<uint32_t>(sizeof big));
    EXPECT_EQ(big.v1.palette, 0);
    EXPECT_EQ(big.v1.theme, ZSR_THEME_DARK);
    for (uint8_t b : big.future) EXPECT_EQ(b, 0xA5) << "bytes past v1 must not be written";

    zsr_display_settings shortSize{};
    std::memset(&shortSize, 0x5A, sizeof shortSize);
    shortSize.struct_size = static_cast<uint32_t>(sizeof shortSize - 4);
    EXPECT_EQ(zsr_display_defaults(&shortSize), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(shortSize.struct_size, static_cast<uint32_t>(sizeof shortSize - 4));
    EXPECT_EQ(shortSize.theme, 0x5A5A5A5A) << "a refused call writes nothing";
}

TEST(AbiDisplay, RejectsInvalid) {
    Renderer r;
    ASSERT_NE(r.r, nullptr);
    struct Case {
        const char* field;
        std::function<void(zsr_display_settings&)> mutate;
    };
    constexpr float inf = std::numeric_limits<float>::infinity();
    const std::vector<Case> cases = {
        {"palette", [](zsr_display_settings& d) { d.palette = -1; }},
        {"palette", [](zsr_display_settings& d) { d.palette = 7; }},
        {"min_db", [](zsr_display_settings& d) { d.min_db = d.max_db; }},
        {"min_db", [](zsr_display_settings& d) { d.min_db = -20; d.max_db = -30; }},
        {"min_db", [](zsr_display_settings& d) { d.min_db = kNaN; }},
        {"min_db", [](zsr_display_settings& d) { d.max_db = inf; }},
        {"contrast", [](zsr_display_settings& d) { d.contrast = 0.2f; }},
        {"contrast", [](zsr_display_settings& d) { d.contrast = 4.5f; }},
        {"contrast", [](zsr_display_settings& d) { d.contrast = kNaN; }},
        {"split", [](zsr_display_settings& d) { d.split = 0.05f; }},
        {"split", [](zsr_display_settings& d) { d.split = 0.9f; }},
        {"split", [](zsr_display_settings& d) { d.split = kNaN; }},
        {"spectrum_averaging", [](zsr_display_settings& d) { d.spectrum_averaging = 0.96f; }},
        {"spectrum_averaging", [](zsr_display_settings& d) { d.spectrum_averaging = -0.1f; }},
        {"peak_hold_decay_db_s", [](zsr_display_settings& d) { d.peak_hold_decay_db_s = 201.0f; }},
        {"peak_hold_decay_db_s", [](zsr_display_settings& d) { d.peak_hold_decay_db_s = -1.0f; }},
        {"max_fps", [](zsr_display_settings& d) { d.max_fps = 1001; }},
        {"max_fps", [](zsr_display_settings& d) { d.max_fps = -1; }},
        {"theme", [](zsr_display_settings& d) { d.theme = 2; }},
        {"theme", [](zsr_display_settings& d) { d.theme = -1; }},
        {"features", [](zsr_display_settings& d) { d.features |= 0x400u; }},
        {"features", [](zsr_display_settings& d) { d.features = 0x80000000u; }},
        {"reduction", [](zsr_display_settings& d) { d.reduction = 2; }},
    };
    for (const Case& c : cases) {
        zsr_display_settings d = defaults();
        c.mutate(d);
        EXPECT_EQ(zsr_set_display(r.r, &d), ZSR_ERR_INVALID_ARG) << c.field;
        EXPECT_NE(std::string(zsr_last_error()).find(c.field), std::string::npos)
            << c.field << ": " << zsr_last_error();
    }
    // Boundary values are accepted.
    zsr_display_settings ok = defaults();
    ok.split = 0.0f;
    ok.contrast = 0.25f;
    ok.spectrum_averaging = 0.95f;
    ok.peak_hold_decay_db_s = 200.0f;
    ok.max_fps = 1000;
    ok.theme = ZSR_THEME_LIGHT;
    EXPECT_EQ(zsr_set_display(r.r, &ok), ZSR_OK) << zsr_last_error();
    ok.split = 0.8f;
    ok.contrast = 4.0f;
    EXPECT_EQ(zsr_set_display(r.r, &ok), ZSR_OK) << zsr_last_error();

    zsr_display_settings undersized = defaults();
    undersized.struct_size = 8;
    EXPECT_EQ(zsr_set_display(r.r, &undersized), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_set_display(r.r, nullptr), ZSR_ERR_INVALID_ARG);
}

TEST(AbiDisplay, PaletteNames) {
    Renderer r;
    ASSERT_NE(r.r, nullptr);
    int32_t count = 0;
    ASSERT_EQ(zsr_palette_count(r.r, &count), ZSR_OK);
    EXPECT_EQ(count, 7);
    EXPECT_EQ(zsr_palette_count(r.r, nullptr), ZSR_ERR_INVALID_ARG);

    char buf[64] = {};
    size_t needed = 0;
    ASSERT_EQ(zsr_palette_name(r.r, 0, buf, sizeof buf, &needed), ZSR_OK);
    EXPECT_STREQ(buf, "Aurora");
    EXPECT_EQ(needed, 7u);
    ASSERT_EQ(zsr_palette_name(r.r, 6, buf, sizeof buf, &needed), ZSR_OK);
    EXPECT_STREQ(buf, "Cividis");

    // Buffer contract: *needed includes the NUL; a short buffer (or NULL) gives ZSR_ERR_BUFFER_TOO_SMALL.
    char tiny[3] = {'x', 'x', 'x'};
    needed = 0;
    EXPECT_EQ(zsr_palette_name(r.r, 0, tiny, sizeof tiny, &needed), ZSR_ERR_BUFFER_TOO_SMALL);
    EXPECT_EQ(needed, 7u);
    EXPECT_EQ(zsr_palette_name(r.r, 0, nullptr, 0, &needed), ZSR_ERR_BUFFER_TOO_SMALL);
    EXPECT_EQ(needed, 7u);
    char exact[7];
    EXPECT_EQ(zsr_palette_name(r.r, 0, exact, sizeof exact, &needed), ZSR_OK);
    EXPECT_STREQ(exact, "Aurora");

    EXPECT_EQ(zsr_palette_name(r.r, -1, buf, sizeof buf, &needed), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_palette_name(r.r, 7, buf, sizeof buf, &needed), ZSR_ERR_INVALID_ARG);
}

TEST(AbiDisplay, ImportReturnsNewIndex) {
    Renderer r;
    ASSERT_NE(r.r, nullptr);
    int32_t index = -1;
    ASSERT_EQ(zsr_import_palette_json(
                  r.r, R"({"name":"Classic","author":"Ryzerth","map":["#000020","#000030","#FFFFFF"]})", &index),
              ZSR_OK)
        << zsr_last_error();
    EXPECT_EQ(index, 7);
    int32_t count = 0;
    zsr_palette_count(r.r, &count);
    EXPECT_EQ(count, 8);
    char buf[64] = {};
    size_t needed = 0;
    ASSERT_EQ(zsr_palette_name(r.r, 7, buf, sizeof buf, &needed), ZSR_OK);
    EXPECT_STREQ(buf, "Classic");
    // The imported palette is selectable.
    zsr_display_settings d = defaults();
    d.palette = 7;
    EXPECT_EQ(zsr_set_display(r.r, &d), ZSR_OK) << zsr_last_error();

    // At most 32 imported palettes: the 33rd gives ZSR_ERR_STATE and nothing changes.
    for (int i = 1; i < 32; ++i) {
        ASSERT_EQ(zsr_import_palette_json(r.r, R"({"name":"P","map":["#000000","#FFFFFF"]})", &index), ZSR_OK) << i;
        EXPECT_EQ(index, 7 + i);
    }
    EXPECT_EQ(zsr_import_palette_json(r.r, R"({"name":"P","map":["#000000","#FFFFFF"]})", &index), ZSR_ERR_STATE);
    EXPECT_NE(std::string(zsr_last_error()), "");
    zsr_palette_count(r.r, &count);
    EXPECT_EQ(count, 39);
}

TEST(AbiDisplay, ImportRejectsHostile) {
    Renderer r;
    ASSERT_NE(r.r, nullptr);
    std::string deep(10000, '[');
    deep += std::string(10000, ']');
    const std::string big =
        std::string(R"({"name":"Big","map":["#000000","#FFFFFF"],"pad":")") + std::string(2u << 20, 'a') + "\"}";
    const std::vector<std::string> hostile = {
        deep,
        big,
        R"({"name":"NaN","stops":[{"pos":NaN,"color":"#000000"},{"pos":1,"color":"#FFFFFF"}]})",
        std::string("{\"name\":\"bad\xC0\xAF\",\"map\":[\"#000000\",\"#FFFFFF\"]}"),
        R"({"name":"One","map":["#000000"]})",
        "not json",
        "",
    };
    for (const std::string& j : hostile) {
        int32_t index = -5;
        EXPECT_EQ(zsr_import_palette_json(r.r, j.c_str(), &index), ZSR_ERR_PARSE) << j.substr(0, 40);
        EXPECT_NE(std::string(zsr_last_error()), "");
        EXPECT_EQ(index, -5);
        int32_t count = 0;
        zsr_palette_count(r.r, &count);
        EXPECT_EQ(count, 7);
    }
    EXPECT_EQ(zsr_import_palette_json(r.r, nullptr, nullptr), ZSR_ERR_INVALID_ARG);
}
