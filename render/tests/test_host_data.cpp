// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/host_data.h"

#include <gtest/gtest.h>

#include <string>

using namespace zsr;

namespace {
const char* kEngineList =
    R"([{"name":"Radio","offsetHz":-125000.0,"bandwidthHz":12500.0,"minBw":1000.0,"maxBw":200000.0,"snapInterval":2500.0,)"
    R"("reference":1,"bandwidthLocked":false,"selected":true},)"
    R"({"name":"Radio 2","offsetHz":50000,"bandwidthHz":2400,"minBw":500,"maxBw":6000,"snapInterval":0,)"
    R"("reference":0,"bandwidthLocked":true,"selected":false}])";

std::string vfoObj(const std::string& name, const std::string& bw = "1000", const std::string& ref = "1",
                   const std::string& off = "0") {
    return R"({"name":")" + name + R"(","offsetHz":)" + off + R"(,"bandwidthHz":)" + bw + R"(,"minBw":0,"maxBw":0,)" +
           R"("snapInterval":0,"reference":)" + ref + R"(,"bandwidthLocked":false,"selected":false})";
}
}  // namespace

TEST(HostData, ParsesEngineVfoList) {
    std::vector<VfoInfo> v;
    std::string err;
    ASSERT_TRUE(parseVfoList(kEngineList, v, err)) << err;
    ASSERT_EQ(v.size(), 2u);
    EXPECT_EQ(v[0].name, "Radio");
    EXPECT_DOUBLE_EQ(v[0].geom.offsetHz, -125000.0);
    EXPECT_DOUBLE_EQ(v[0].geom.bandwidthHz, 12500.0);
    EXPECT_DOUBLE_EQ(v[0].geom.minBw, 1000.0);
    EXPECT_DOUBLE_EQ(v[0].geom.maxBw, 200000.0);
    EXPECT_EQ(v[0].geom.reference, 1);
    EXPECT_FALSE(v[0].geom.bandwidthLocked);
    EXPECT_TRUE(v[0].selected);
    EXPECT_FALSE(v[0].nameTruncated);
    EXPECT_EQ(v[1].geom.reference, 0);
    EXPECT_TRUE(v[1].geom.bandwidthLocked);
    EXPECT_FALSE(v[1].selected);
}

TEST(HostData, AcceptsEngineDefaultVfo) {
    std::vector<VfoInfo> v;
    std::string err;
    ASSERT_TRUE(parseVfoList(
        R"([{"name":"Radio","offsetHz":0,"bandwidthHz":0,"minBw":0,"maxBw":0,"snapInterval":0,"reference":1,"bandwidthLocked":false,"selected":true}])",
        v, err))
        << err;
    ASSERT_EQ(v.size(), 1u);
    EXPECT_DOUBLE_EQ(v[0].geom.bandwidthHz, 0.0);
    EXPECT_DOUBLE_EQ(v[0].geom.maxBw, 0.0);
}

TEST(HostData, LongNameTruncatedAndFlagged) {
    std::string name;
    for (int i = 0; i < 100; ++i) name += "\xC3\xA9";  // 200 bytes
    std::vector<VfoInfo> v;
    std::string err;
    ASSERT_TRUE(parseVfoList("[" + vfoObj(name) + "]", v, err)) << err;
    ASSERT_EQ(v.size(), 1u);
    EXPECT_EQ(v[0].name.size(), 126u);
    EXPECT_TRUE(v[0].nameTruncated);
    EXPECT_EQ(v[0].name, name.substr(0, 126));
}

TEST(HostData, VfoEventUpsertAndRemove) {
    std::vector<VfoInfo> v;
    std::string err;
    ASSERT_TRUE(parseVfoList("[" + vfoObj("Radio") + "]", v, err));
    ASSERT_TRUE(applyVfoEvent(vfoObj("Other", "2000"), v, err)) << err;
    ASSERT_EQ(v.size(), 2u);
    EXPECT_EQ(v[1].name, "Other");
    ASSERT_TRUE(applyVfoEvent(vfoObj("Radio", "5000", "2", "300"), v, err)) << err;
    ASSERT_EQ(v.size(), 2u);
    EXPECT_DOUBLE_EQ(v[0].geom.bandwidthHz, 5000);
    EXPECT_EQ(v[0].geom.reference, 2);
    EXPECT_DOUBLE_EQ(v[0].geom.offsetHz, 300);
    ASSERT_TRUE(applyVfoEvent(R"({"name":"Radio","removed":true})", v, err));
    ASSERT_EQ(v.size(), 1u);
    EXPECT_EQ(v[0].name, "Other");
    ASSERT_TRUE(applyVfoEvent(R"({"name":"Nope","removed":true})", v, err));
    EXPECT_EQ(v.size(), 1u);
}

TEST(HostData, LabelSurvivesUpdate) {
    std::vector<VfoInfo> v;
    std::string err;
    ASSERT_TRUE(parseVfoList("[" + vfoObj("Radio") + "]", v, err));
    v[0].label = "WFM";
    ASSERT_TRUE(applyVfoEvent(vfoObj("Radio", "9000"), v, err));
    EXPECT_EQ(v[0].label, "WFM");
    EXPECT_DOUBLE_EQ(v[0].geom.bandwidthHz, 9000);
}

TEST(HostData, BandPlanSdrppFormat) {
    std::vector<BandSegment> b;
    std::string err;
    ASSERT_TRUE(parseBandPlan(
        R"({"name":"Test","country_name":"X","bands":[{"name":"2 m","type":"amateur","start":144000000,"end":148000000,"hint":"FM repeaters"},)"
        R"({"name":"FM","type":"broadcast","start":88e6,"end":108e6}]})",
        b, err))
        << err;
    ASSERT_EQ(b.size(), 2u);
    EXPECT_EQ(b[0].name, "2 m");
    EXPECT_EQ(b[0].type, "amateur");
    EXPECT_EQ(b[0].hint, "FM repeaters");
    EXPECT_DOUBLE_EQ(b[0].startHz, 144e6);
    EXPECT_DOUBLE_EQ(b[0].endHz, 148e6);
    EXPECT_EQ(b[1].hint, "");
}

TEST(HostData, BookmarkDefaultColor) {
    std::vector<Bookmark> b;
    std::string err;
    ASSERT_TRUE(
        parseBookmarks(R"([{"name":"A","frequency":100.1e6},{"name":"B","frequency":7e6,"color":"#FF0000"}])", b, err))
        << err;
    ASSERT_EQ(b.size(), 2u);
    EXPECT_EQ(b[0].rgba, 0x22D3EEFFu);
    EXPECT_DOUBLE_EQ(b[0].hz, 100.1e6);
    EXPECT_EQ(b[1].rgba, 0xFF0000FFu);
}

TEST(HostData, Colors) {
    EXPECT_EQ(vfoAccent(0), 0x22D3EEFFu);
    EXPECT_EQ(vfoAccent(1), 0xF472B6FFu);
    EXPECT_EQ(vfoAccent(6), vfoAccent(0));
    EXPECT_EQ(bandTypeColor("amateur"), 0x8B5CF6FFu);
    EXPECT_EQ(bandTypeColor("reserved"), 0x64748BFFu);
    EXPECT_EQ(bandTypeColor("unused"), 0x64748BFFu);
    EXPECT_EQ(bandTypeColor("whatever"), 0x94A3B8FFu);
}

TEST(HostData, RejectsHostileInput) {
    std::string err;
    {
        std::vector<VfoInfo> v;
        ASSERT_TRUE(parseVfoList("[" + vfoObj("Keep") + "]", v, err));
        auto bad = [&](const std::string& json) {
            err.clear();
            EXPECT_FALSE(parseVfoList(json, v, err)) << json.substr(0, 80);
            EXPECT_FALSE(err.empty());
            ASSERT_EQ(v.size(), 1u);
            EXPECT_EQ(v[0].name, "Keep");
        };
        bad(std::string(10000, '[') + std::string(10000, ']'));
        bad("[" + vfoObj("A") + std::string(2u << 20, ' ') + "]");
        bad("[" + vfoObj("A", "1000", "1", "1e400") + "]");
        bad("[" + vfoObj("A", "1000", "3") + "]");
        bad("[" + vfoObj("A", "-1") + "]");
        bad("[" + vfoObj("A\xFF") + "]");
        bad("not json");
        bad("{}");
        std::string seventeen = "[";
        for (int i = 0; i < 17; ++i) seventeen += (i ? "," : "") + vfoObj("V" + std::to_string(i));
        bad(seventeen + "]");
        bad(R"([{"name":"A","offsetHz":0,"bandwidthHz":1,"minBw":-1,"maxBw":0,"reference":1}])");
        bad(R"([{"name":"A","offsetHz":0,"bandwidthHz":1,"minBw":0,"maxBw":-5,"reference":1}])");
        // an event that would exceed the limit, or is invalid, leaves the list unchanged
        std::vector<VfoInfo> full;
        std::string sixteen = "[";
        for (int i = 0; i < 16; ++i) sixteen += (i ? "," : "") + vfoObj("V" + std::to_string(i));
        ASSERT_TRUE(parseVfoList(sixteen + "]", full, err));
        EXPECT_FALSE(applyVfoEvent(vfoObj("X"), full, err));
        EXPECT_EQ(full.size(), 16u);
        EXPECT_FALSE(applyVfoEvent(vfoObj("V0", "-3"), full, err));
        EXPECT_DOUBLE_EQ(full[0].geom.bandwidthHz, 1000);
    }
    {
        std::vector<BandSegment> b{{"keep", "t", "h", 1, 2}};
        auto bad = [&](const std::string& json) {
            err.clear();
            EXPECT_FALSE(parseBandPlan(json, b, err)) << json.substr(0, 80);
            EXPECT_FALSE(err.empty());
            ASSERT_EQ(b.size(), 1u);
            EXPECT_EQ(b[0].name, "keep");
        };
        bad(R"({"bands":[{"name":"a","type":"x","start":1e400,"end":2}]})");
        bad(R"({"bands":[{"name":"a","type":"x","start":5,"end":5}]})");
        bad(R"({"bands":[{"name":"a","type":"x","start":9,"end":5}]})");
        bad(std::string(10000, '[') + std::string(10000, ']'));
        bad("{\"bands\":[{\"name\":\"a\xFF\",\"type\":\"x\",\"start\":1,\"end\":2}]}");
    }
    {
        std::vector<Bookmark> b{{"keep", 1, 2}};
        err.clear();
        EXPECT_FALSE(parseBookmarks(R"([{"name":"a","frequency":1e400}])", b, err));
        EXPECT_FALSE(err.empty());
        EXPECT_FALSE(parseBookmarks(R"([{"name":"a","frequency":1,"color":"red"}])", b, err));
        EXPECT_FALSE(parseBookmarks(std::string(2u << 20, ' '), b, err));
        ASSERT_EQ(b.size(), 1u);
        EXPECT_EQ(b[0].name, "keep");
    }
}

TEST(HostData, BookmarkAndBandNamesTruncated) {
    std::string name;
    for (int i = 0; i < 100; ++i) name += "\xC3\xA9";  // 200 bytes
    std::string err;
    std::vector<Bookmark> bm;
    ASSERT_TRUE(parseBookmarks("[{\"name\":\"" + name + "\",\"frequency\":1e6}]", bm, err)) << err;
    ASSERT_EQ(bm.size(), 1u);
    EXPECT_EQ(bm[0].name, name.substr(0, 126));
    std::vector<BandSegment> bands;
    ASSERT_TRUE(parseBandPlan("{\"bands\":[{\"name\":\"" + name + "\",\"type\":\"" + name + "\",\"hint\":\"" + name +
                                  "\",\"start\":1,\"end\":2}]}",
                              bands, err))
        << err;
    ASSERT_EQ(bands.size(), 1u);
    EXPECT_EQ(bands[0].name, name.substr(0, 126));
    EXPECT_EQ(bands[0].type, name.substr(0, 126));
    EXPECT_EQ(bands[0].hint, name);  // hints are capped at 512 bytes, not 127 (Task 11: hover-card text)
    // A hint over 512 bytes is cut at a UTF-8 boundary: 300 two-byte characters (600 bytes) -> 256 characters.
    std::string hint;
    for (int i = 0; i < 300; ++i) hint += "\xC3\xA9";
    ASSERT_TRUE(parseBandPlan("{\"bands\":[{\"name\":\"b\",\"hint\":\"" + hint + "\",\"start\":1,\"end\":2}]}", bands,
                              err))
        << err;
    ASSERT_EQ(bands.size(), 1u);
    EXPECT_EQ(bands[0].hint, hint.substr(0, 512));
    // "a" + 300 x U+00E9 = 601 bytes: byte 512 is a continuation byte, so the cut is at 511.
    ASSERT_TRUE(parseBandPlan("{\"bands\":[{\"name\":\"b\",\"hint\":\"a" + hint + "\",\"start\":1,\"end\":2}]}",
                              bands, err))
        << err;
    EXPECT_EQ(bands[0].hint, ("a" + hint).substr(0, 511));
}

// Renderer ABI v2: bookmark label priority (int 0..9, default 0).
TEST(HostData, BookmarkPriorityParsed) {
    std::vector<Bookmark> b;
    std::string err;
    ASSERT_TRUE(parseBookmarks(R"([{"name":"A","frequency":1e6},{"name":"B","frequency":2e6,"priority":9},)"
                               R"({"name":"C","frequency":3e6,"priority":0},{"name":"D","frequency":4e6,"priority":5}])",
                               b, err))
        << err;
    ASSERT_EQ(b.size(), 4u);
    EXPECT_EQ(b[0].priority, 0);
    EXPECT_EQ(b[1].priority, 9);
    EXPECT_EQ(b[2].priority, 0);
    EXPECT_EQ(b[3].priority, 5);
}

// Ruling B3: an out-of-range priority is clamped, not a parse error; a fraction rounds. A non-number is still refused.
TEST(HostData, BookmarkPriorityOutOfRangeClamped) {
    std::vector<Bookmark> b;
    std::string err;
    ASSERT_TRUE(parseBookmarks(R"([{"name":"A","frequency":1e6,"priority":-3},{"name":"B","frequency":2e6,"priority":42},)"
                               R"({"name":"C","frequency":3e6,"priority":4.6},{"name":"D","frequency":4e6,"priority":1e300}])",
                               b, err))
        << err;
    ASSERT_EQ(b.size(), 4u);
    EXPECT_EQ(b[0].priority, 0);
    EXPECT_EQ(b[1].priority, 9);
    EXPECT_EQ(b[2].priority, 5);
    EXPECT_EQ(b[3].priority, 9);
    const std::vector<Bookmark> before = b;
    EXPECT_FALSE(parseBookmarks(R"([{"name":"A","frequency":1e6,"priority":"high"}])", b, err));
    EXPECT_NE(err.find("priority"), std::string::npos) << err;
    EXPECT_FALSE(parseBookmarks(R"([{"name":"A","frequency":1e6,"priority":true}])", b, err));
    EXPECT_EQ(b.size(), before.size()) << "a refused list leaves the bookmarks unchanged";
}

// Unknown keys are ignored, so a host can send fields a newer renderer reads ("hint" is not drawn in ABI v2).
TEST(HostData, BookmarkUnknownKeysIgnored) {
    std::vector<Bookmark> b;
    std::string err;
    ASSERT_TRUE(parseBookmarks(R"([{"name":"A","frequency":1e6,"hint":"In your list 'FM'","notes":{"x":[1,2]},)"
                               R"("list":"FM","color":"#F59E0B","priority":3}])",
                               b, err))
        << err;
    ASSERT_EQ(b.size(), 1u);
    EXPECT_EQ(b[0].name, "A");
    EXPECT_EQ(b[0].rgba, 0xF59E0BFFu);
    EXPECT_EQ(b[0].priority, 3);
}

// Renderer ABI v3: the bookmark hint (the chip's hover card) is parsed, cut at 512 bytes on a UTF-8 boundary
TEST(HostData, BookmarkHintParsedAndClipped) {
    std::vector<Bookmark> b;
    std::string err;
    ASSERT_TRUE(parseBookmarks(R"([{"name":"A","frequency":1,"hint":"Local news and talk"},{"name":"B","frequency":2}])", b, err))
        << err;
    ASSERT_EQ(b.size(), 2u);
    EXPECT_EQ(b[0].hint, "Local news and talk");
    EXPECT_TRUE(b[1].hint.empty());
    // 300 two-byte characters = 600 bytes: cut to 512 bytes without splitting a character
    std::string longHint;
    for (int i = 0; i < 300; i++) longHint += "\xC3\xA9";
    ASSERT_TRUE(parseBookmarks("[{\"name\":\"C\",\"frequency\":3,\"hint\":\"" + longHint + "\"}]", b, err)) << err;
    EXPECT_EQ(b[0].hint.size(), 512u);
    EXPECT_EQ(b[0].hint, longHint.substr(0, 512));
    // A hint that is not a string is a parse error, and the list is left as it was
    EXPECT_FALSE(parseBookmarks(R"([{"name":"D","frequency":4,"hint":7}])", b, err));
    ASSERT_EQ(b.size(), 1u);
    EXPECT_EQ(b[0].name, "C");
}
