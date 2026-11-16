// SPDX-License-Identifier: GPL-3.0-or-later
// Host-data ABI (VFOs, labels, bookmarks, band plan) through zeesdr_render.dll only. The JSON is untrusted: every
// rejected call returns ZSR_ERR_PARSE and leaves the previous state (and so the rendered frame) unchanged.
// Offscreen 320 x 200 with no ring: the centre and sample rate are set by the host, so overlays have a band to sit in.
#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "support/test_env.h"
#include "zeesdr_render.h"

using namespace zsr_test;

namespace {

constexpr const char* kVfo =
    R"([{"name":"Radio","offsetHz":300000,"bandwidthHz":200000,"minBw":1000,"maxBw":400000,"snapInterval":100000,"reference":1,"bandwidthLocked":false,"selected":true}])";

struct Renderer {
    zsr_renderer* r = nullptr;
    Renderer() {
        zsr_create_desc d = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, 320, 200);
        if (zsr_create(&d, &r) != ZSR_OK) {
            ADD_FAILURE() << zsr_last_error();
            r = nullptr;
            return;
        }
        zsr_display_settings s{};
        s.struct_size = sizeof s;
        zsr_display_defaults(&s);
        s.features = ZSR_FEAT_BAND_STRIP | ZSR_FEAT_BOOKMARKS;
        s.auto_levels = 0;
        EXPECT_EQ(zsr_set_display(r, &s), ZSR_OK) << zsr_last_error();
        EXPECT_EQ(zsr_set_center_frequency(r, 100e6, 0), ZSR_OK);
        EXPECT_EQ(zsr_set_sample_rate(r, 2.048e6), ZSR_OK);
    }
    ~Renderer() { zsr_destroy(r); }
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    std::vector<uint8_t> frame(int64_t now) {
        EXPECT_EQ(zsr_render_frame(r, now), ZSR_OK) << zsr_last_error();
        size_t needed = 0;
        zsr_read_pixels(r, nullptr, 0, &needed, nullptr, nullptr);
        std::vector<uint8_t> px(needed);
        EXPECT_EQ(zsr_read_pixels(r, px.data(), px.size(), &needed, nullptr, nullptr), ZSR_OK);
        return px;
    }
};

}  // namespace

TEST(AbiHostData, VfoEventRemoves) {
    Renderer x;
    ASSERT_NE(x.r, nullptr);
    const std::vector<uint8_t> none = x.frame(1);
    ASSERT_EQ(zsr_set_vfos_json(x.r, kVfo), ZSR_OK) << zsr_last_error();
    const std::vector<uint8_t> withVfo = x.frame(2);
    ASSERT_NE(withVfo, none) << "the VFO list draws nothing";
    // An unknown VFO's removal is a no-op.
    ASSERT_EQ(zsr_apply_vfo_event_json(x.r, R"({"name":"Other","removed":true})"), ZSR_OK) << zsr_last_error();
    EXPECT_EQ(x.frame(3), withVfo);
    ASSERT_EQ(zsr_apply_vfo_event_json(x.r, R"({"name":"Radio","removed":true})"), ZSR_OK) << zsr_last_error();
    EXPECT_EQ(x.frame(4), none) << "a frosted band remains after the VFO was removed";
    // An upsert event adds it back.
    ASSERT_EQ(zsr_apply_vfo_event_json(
                  x.r, R"({"name":"Radio","offsetHz":300000,"bandwidthHz":200000,"reference":1,"selected":true})"),
              ZSR_OK)
        << zsr_last_error();
    EXPECT_NE(x.frame(5), none);
}

TEST(AbiHostData, ParseErrorKeepsState) {
    Renderer x;
    ASSERT_NE(x.r, nullptr);
    ASSERT_EQ(zsr_set_vfos_json(x.r, kVfo), ZSR_OK) << zsr_last_error();
    ASSERT_EQ(zsr_set_band_plan_json(x.r, R"({"name":"t","bands":[{"name":"FM","type":"broadcast","start":99.5e6,"end":100.2e6}]})"),
              ZSR_OK)
        << zsr_last_error();
    ASSERT_EQ(zsr_set_bookmarks_json(x.r, R"([{"name":"A","frequency":100.5e6,"color":"#F472B6"}])"), ZSR_OK)
        << zsr_last_error();
    const std::vector<uint8_t> valid = x.frame(1);

    const std::string deep(10000, '[');
    const std::string huge = "[" + std::string(2u << 20, ' ') + "]";
    const char* bad[] = {"{not json", "[{\"name\":\"Radio\"}]", "[1,2", "\xff\xfe", deep.c_str(), huge.c_str()};
    for (const char* j : bad) {
        EXPECT_EQ(zsr_set_vfos_json(x.r, j), ZSR_ERR_PARSE);
        EXPECT_STRNE(zsr_last_error(), "");
        EXPECT_EQ(zsr_apply_vfo_event_json(x.r, j), ZSR_ERR_PARSE);
        EXPECT_EQ(zsr_set_bookmarks_json(x.r, j), ZSR_ERR_PARSE);
        EXPECT_EQ(zsr_set_band_plan_json(x.r, j), ZSR_ERR_PARSE);
    }
    // Semantically invalid input is a parse error too: negative bandwidth, a band ending before it starts, NaN-like
    // numbers, a bad colour, more than 16 VFOs.
    EXPECT_EQ(zsr_set_vfos_json(x.r, R"([{"name":"R","offsetHz":0,"bandwidthHz":-1}])"), ZSR_ERR_PARSE);
    EXPECT_EQ(zsr_set_band_plan_json(x.r, R"({"bands":[{"name":"x","start":2e6,"end":1e6}]})"), ZSR_ERR_PARSE);
    EXPECT_EQ(zsr_set_bookmarks_json(x.r, R"([{"name":"x","frequency":1e999}])"), ZSR_ERR_PARSE);
    EXPECT_EQ(zsr_set_bookmarks_json(x.r, R"([{"name":"x","frequency":1e8,"color":"red"}])"), ZSR_ERR_PARSE);
    std::string many = "[";
    for (int i = 0; i < 17; ++i)
        many += (i ? ",{\"name\":\"V" : "{\"name\":\"V") + std::to_string(i) + "\",\"offsetHz\":0,\"bandwidthHz\":1000}";
    many += "]";
    EXPECT_EQ(zsr_set_vfos_json(x.r, many.c_str()), ZSR_ERR_PARSE);
    // NULL is an argument error, not a parse error; also leaves the state alone.
    EXPECT_EQ(zsr_set_vfos_json(x.r, nullptr), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_apply_vfo_event_json(x.r, nullptr), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_set_bookmarks_json(x.r, nullptr), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_set_band_plan_json(x.r, nullptr), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_set_vfos_json(nullptr, kVfo), ZSR_ERR_INVALID_ARG);

    EXPECT_EQ(x.frame(2), valid) << "a rejected call changed the rendered state";
    // Sanity: the valid state is not the empty one.
    ASSERT_EQ(zsr_set_vfos_json(x.r, "[]"), ZSR_OK);
    EXPECT_NE(x.frame(3), valid);
}

TEST(AbiHostData, LabelUnknownVfo) {
    Renderer x;
    ASSERT_NE(x.r, nullptr);
    EXPECT_EQ(zsr_set_vfo_label(x.r, "Radio", "WFM"), ZSR_ERR_NOT_FOUND);
    EXPECT_STRNE(zsr_last_error(), "");
    ASSERT_EQ(zsr_set_vfos_json(x.r, kVfo), ZSR_OK);
    EXPECT_EQ(zsr_set_vfo_label(x.r, "Nope", "WFM"), ZSR_ERR_NOT_FOUND);
    EXPECT_EQ(zsr_set_vfo_label(x.r, "Radio", "WFM"), ZSR_OK) << zsr_last_error();
    EXPECT_STREQ(zsr_last_error(), "");
    EXPECT_EQ(zsr_set_vfo_label(x.r, "Radio", std::string(32, 'x').c_str()), ZSR_OK);
    EXPECT_EQ(zsr_set_vfo_label(x.r, "Radio", std::string(33, 'x').c_str()), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_set_vfo_label(x.r, "Radio", "\xc3\x28"), ZSR_ERR_INVALID_ARG);  // invalid UTF-8
    EXPECT_EQ(zsr_set_vfo_label(x.r, "Radio", ""), ZSR_OK);                      // clears the label
    EXPECT_EQ(zsr_set_vfo_label(x.r, nullptr, "WFM"), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_set_vfo_label(x.r, "Radio", nullptr), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_set_vfo_label(nullptr, "Radio", "WFM"), ZSR_ERR_INVALID_ARG);
}
