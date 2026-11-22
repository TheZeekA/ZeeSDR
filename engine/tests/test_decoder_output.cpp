// SPDX-License-Identifier: GPL-3.0-or-later
// Decoder protocol 1 (engine/zeesdr/decoders, Phase 4a Task 1): views, rings, pictures, methods and cleanText.
#include <gtest/gtest.h>
#include <zeesdr/decoders/decoder_output.h>
#include <zeesdr/engine.h>
#include <zeesdr/methods/method_registry.h>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace zeesdr::decoders;
using nlohmann::json;

namespace {

ViewSpec tableView() {
    ViewSpec v;
    v.id = "messages";
    v.title = "Messages";
    v.kind = ViewKind::Table;
    v.sensitive = true;
    v.maxRows = 500;
    v.columns = {{"time", "Time", CellKind::Time},       {"address", "Pager number", CellKind::Number},
                 {"function", "Function", CellKind::Number}, {"type", "Kind", CellKind::Text},
                 {"baud", "Speed", CellKind::Number},    {"text", "Message", CellKind::Text}};
    return v;
}
ViewSpec logView(int maxRows = 200) {
    ViewSpec v;
    v.id = "activity";
    v.title = "What's happening";
    v.kind = ViewKind::Log;
    v.maxRows = maxRows;
    return v;
}
ViewSpec imageView(PixelFormat f = PixelFormat::Rgb8, int width = 1568, int maxHeight = 8192, const char* id = "colour") {
    ViewSpec v;
    v.id = id;
    v.title = "Colour";
    v.kind = ViewKind::Image;
    v.width = width;
    v.format = f;
    v.maxHeight = maxHeight;
    return v;
}
ViewSpec meterView() {
    ViewSpec v;
    v.id = "bearing";
    v.title = "Direction";
    v.kind = ViewKind::Meter;
    v.meterStyle = "compass";
    v.meterKeys = {{"value", "bearingDeg"}, {"quality", "qualityPct"}};
    return v;
}
ViewSpec simpleTable(int maxRows) {
    ViewSpec v;
    v.id = "t";
    v.title = "T";
    v.kind = ViewKind::Table;
    v.maxRows = maxRows;
    v.columns = {{"n", "N", CellKind::Number}};
    return v;
}

json call(DecoderOutput& out, const char* method, const json& params, zse_status* st = nullptr) {
    json r;
    zse_status s = ZSE_OK;
    if (std::string(method) == "rows") s = out.rowsJson(params, r);
    else if (std::string(method) == "image") s = out.imageJson(params, r);
    else if (std::string(method) == "clear") s = out.clearJson(params);
    if (st) *st = s;
    return r;
}

// Decodes standard base64 (test only)
std::vector<uint8_t> unbase64(const std::string& s) {
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::vector<uint8_t> out;
    uint32_t acc = 0;
    int bits = 0;
    for (char c : s) {
        const int v = val(c);
        if (v < 0) break;
        acc = (acc << 6) | static_cast<uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<uint8_t>((acc >> bits) & 0xFF));
        }
    }
    return out;
}

}  // namespace

TEST(DecoderOutput, SpecLimitsEnforced) {
    std::vector<ViewSpec> many;
    for (int i = 0; i < 17; i++) {
        ViewSpec v = logView();
        v.id = "v" + std::to_string(i);
        many.push_back(v);
    }
    EXPECT_THROW(DecoderOutput("o", "T", many), std::invalid_argument);
    many.pop_back();
    EXPECT_NO_THROW(DecoderOutput("o", "T", many));

    for (const char* bad : {"Bad", "1x", "", "has-dash", "a234567890123456789012345678901234"}) {
        ViewSpec v = logView();
        v.id = bad;
        EXPECT_THROW(DecoderOutput("o", "T", {v}), std::invalid_argument) << bad;
    }
    EXPECT_THROW(DecoderOutput("o", "T", {logView(), logView()}), std::invalid_argument) << "duplicate id";
    EXPECT_THROW(DecoderOutput("o", "T", {imageView(PixelFormat::Gray8, 0)}), std::invalid_argument) << "width 0";
    EXPECT_THROW(DecoderOutput("o", "T", {imageView(PixelFormat::Gray8, 4097)}), std::invalid_argument);
    EXPECT_THROW(DecoderOutput("o", "T", {imageView(PixelFormat::Gray8, 100, 16385)}), std::invalid_argument);
    ViewSpec t = tableView();
    while (t.columns.size() < 13) t.columns.push_back({"c" + std::to_string(t.columns.size()), "C", CellKind::Text});
    EXPECT_THROW(DecoderOutput("o", "T", {t}), std::invalid_argument) << "13 columns";
    EXPECT_THROW(DecoderOutput("o", "T", {simpleTable(0)}), std::invalid_argument) << "maxRows 0";
    EXPECT_THROW(DecoderOutput("o", "T", {simpleTable(2001)}), std::invalid_argument) << "maxRows 2001";
    ViewSpec longTitle = logView();
    longTitle.title = std::string(65, 'x');
    EXPECT_THROW(DecoderOutput("o", "T", {longTitle}), std::invalid_argument);
    ViewSpec m = meterView();
    m.meterStyle = "dial";
    EXPECT_THROW(DecoderOutput("o", "T", {m}), std::invalid_argument);
}

TEST(DecoderOutput, DescribeMatchesContract) {
    DecoderOutput out("o", "Pager messages", {tableView(), logView(), imageView(), meterView()});
    const json expected = json::parse(R"({"protocol": 1, "title": "Pager messages",
 "views": [
  {"id": "messages", "kind": "table", "title": "Messages", "sensitive": true, "maxRows": 500,
   "columns": [{"id": "time", "title": "Time", "kind": "time"}, {"id": "address", "title": "Pager number", "kind": "number"},
               {"id": "function", "title": "Function", "kind": "number"}, {"id": "type", "title": "Kind", "kind": "text"},
               {"id": "baud", "title": "Speed", "kind": "number"}, {"id": "text", "title": "Message", "kind": "text"}]},
  {"id": "activity", "kind": "log", "title": "What's happening", "sensitive": false, "maxRows": 200},
  {"id": "colour", "kind": "image", "title": "Colour", "sensitive": false, "width": 1568, "format": "rgb8", "maxHeight": 8192},
  {"id": "bearing", "kind": "meter", "title": "Direction", "sensitive": false, "style": "compass",
   "keys": {"value": "bearingDeg", "quality": "qualityPct"}}]})");
    EXPECT_EQ(out.describe(), expected) << out.describe().dump(1);
}

TEST(DecoderOutput, RowsSinceAndMax) {
    DecoderOutput out("o", "T", {simpleTable(500)});
    for (int i = 1; i <= 10; i++) out.addRow("t", {i});
    zse_status st;
    json r = call(out, "rows", {{"view", "t"}, {"sinceSeq", 4}, {"max", 3}}, &st);
    ASSERT_EQ(st, ZSE_OK);
    ASSERT_EQ(r["rows"].size(), 3u);
    EXPECT_EQ(r["rows"][0]["seq"], 5);
    EXPECT_EQ(r["rows"][1]["seq"], 6);
    EXPECT_EQ(r["rows"][2]["seq"], 7);
    EXPECT_EQ(r["rows"][0]["cells"], json::array({5}));
    EXPECT_TRUE(r["rows"][0]["whenMs"].is_number_integer());
    EXPECT_EQ(r["lastSeq"], 10);
    EXPECT_EQ(r["firstSeq"], 1);
    EXPECT_EQ(r["generation"], 1);
    // A negative sinceSeq counts as 0; max is clamped to 1..500, default 200
    r = call(out, "rows", {{"view", "t"}, {"sinceSeq", -7}, {"max", 0}}, &st);
    ASSERT_EQ(st, ZSE_OK);
    ASSERT_EQ(r["rows"].size(), 1u);
    EXPECT_EQ(r["rows"][0]["seq"], 1);
    r = call(out, "rows", {{"view", "t"}, {"sinceSeq", 0}}, &st);
    EXPECT_EQ(r["rows"].size(), 10u);
}

TEST(DecoderOutput, RingBoundedAndGapReported) {
    DecoderOutput out("o", "T", {simpleTable(5)});
    for (int i = 1; i <= 12; i++) out.addRow("t", {i});
    json r = call(out, "rows", {{"view", "t"}, {"sinceSeq", 2}});
    EXPECT_EQ(r["firstSeq"], 8);
    EXPECT_EQ(r["lastSeq"], 12);
    EXPECT_GT(r["firstSeq"].get<int64_t>(), 2 + 1) << "the gap rule: rows were dropped before the reader saw them";
    ASSERT_EQ(r["rows"].size(), 5u);
    EXPECT_EQ(r["rows"][0]["seq"], 8);
}

TEST(DecoderOutput, CellsValidatedPerKind) {
    DecoderOutput out("o", "T", {tableView(), logView()});
    out.addRow("messages", {1795600000000.0, NAN, "not a number", "Text", 1200, std::string(5000, 'x')});
    json r = call(out, "rows", {{"view", "messages"}, {"sinceSeq", 0}});
    ASSERT_EQ(r["rows"].size(), 1u);
    const json& c = r["rows"][0]["cells"];
    EXPECT_EQ(c[0], 1795600000000.0);
    EXPECT_TRUE(c[1].is_null()) << "NaN number";
    EXPECT_TRUE(c[2].is_null()) << "a string in a number column";
    EXPECT_EQ(c[3], "Text");
    EXPECT_EQ(c[4], 1200);
    EXPECT_LE(c[5].get<std::string>().size(), 1024u);
    // A multi-byte text is cut on a UTF-8 boundary
    std::string e;
    for (int i = 0; i < 2000; i++) e += "\xC3\xA9";
    out.addRow("messages", {0, 1, 2, "Text", 3, e});
    r = call(out, "rows", {{"view", "messages"}, {"sinceSeq", 1}});
    const std::string cut = r["rows"][0]["cells"][5].get<std::string>();
    EXPECT_LE(cut.size(), 1024u);
    EXPECT_EQ(cut.size() % 2, 0u) << "cut inside a character";
    // A wrong cell count drops the row and counts it
    out.addRow("messages", {1, 2, 3});
    EXPECT_EQ(out.malformedRows(), 1);
    r = call(out, "rows", {{"view", "messages"}, {"sinceSeq", 0}});
    EXPECT_EQ(r["rows"].size(), 2u);
    // A log row: one text cell of at most 300 bytes
    out.log(std::string(1000, 'y'));
    r = call(out, "rows", {{"view", "activity"}, {"sinceSeq", 0}});
    ASSERT_EQ(r["rows"].size(), 1u);
    EXPECT_LE(r["rows"][0]["cells"][0].get<std::string>().size(), 300u);
    out.addRow("colour", {1});  // not a table or log (no such view here either)
    EXPECT_EQ(out.malformedRows(), 2);
}

TEST(DecoderOutput, ImageChunksAndCap) {
    DecoderOutput out("o", "T", {imageView(PixelFormat::Gray8, 1568, 400, "ch1")});
    std::vector<uint8_t> px(300 * 1568);
    for (size_t i = 0; i < px.size(); i++) px[i] = static_cast<uint8_t>(i * 7 + 3);
    ASSERT_TRUE(out.appendImageRows("ch1", px.data(), 300));
    zse_status st;
    json r = call(out, "image", {{"view", "ch1"}, {"fromRow", 0}}, &st);
    ASSERT_EQ(st, ZSE_OK);
    EXPECT_EQ(r["width"], 1568);
    EXPECT_EQ(r["height"], 300);
    EXPECT_EQ(r["format"], "gray8");
    EXPECT_EQ(r["fromRow"], 0);
    EXPECT_EQ(r["rowCount"], 250) << "floor(393216 / 1568)";
    const std::vector<uint8_t> data = unbase64(r["data"].get<std::string>());
    ASSERT_EQ(data.size(), 250u * 1568u);
    EXPECT_TRUE(std::equal(data.begin(), data.end(), px.begin()));
    r = call(out, "image", {{"view", "ch1"}, {"fromRow", 250}, {"maxRows", 10}});
    EXPECT_EQ(r["rowCount"], 10);
    r = call(out, "image", {{"view", "ch1"}, {"fromRow", 300}});
    EXPECT_EQ(r["rowCount"], 0);
    EXPECT_EQ(r["data"], "");
    // The cap: 400 rows; 101 more would pass it, so nothing is appended
    EXPECT_FALSE(out.appendImageRows("ch1", px.data(), 101));
    EXPECT_TRUE(out.appendImageRows("ch1", px.data(), 100));
    EXPECT_FALSE(out.appendImageRows("ch1", px.data(), 1));
    r = call(out, "image", {{"view", "ch1"}, {"fromRow", 0}, {"maxRows", 1}});
    EXPECT_EQ(r["height"], 400);
    const int64_t gen = r["generation"].get<int64_t>();
    out.newPicture("ch1");
    r = call(out, "image", {{"view", "ch1"}, {"fromRow", 0}});
    EXPECT_EQ(r["generation"], gen + 1);
    EXPECT_EQ(r["height"], 0);
    // rgb8: 3 bytes per pixel
    DecoderOutput rgb("o", "T", {imageView(PixelFormat::Rgb8, 1568)});
    std::vector<uint8_t> line(1568 * 3 * 100, 9);
    ASSERT_TRUE(rgb.appendImageRows("colour", line.data(), 100));
    r = call(rgb, "image", {{"view", "colour"}, {"fromRow", 0}});
    EXPECT_EQ(r["rowCount"], 83) << "floor(393216 / (1568 * 3))";
}

TEST(DecoderOutput, ClearBumpsGenerationAndDoorbell) {
    DecoderOutput out("o", "T", {simpleTable(5), imageView(PixelFormat::Gray8, 10)});
    for (int i = 0; i < 7; i++) out.addRow("t", {i});
    const uint8_t px[10] = {};
    out.appendImageRows("colour", px, 1);
    const int64_t bell = out.outSeq();
    EXPECT_EQ(bell, 8) << "every row and picture change rings";
    zse_status st;
    call(out, "clear", json(), &st);
    EXPECT_EQ(st, ZSE_OK);
    EXPECT_GT(out.outSeq(), bell);
    json r = call(out, "rows", {{"view", "t"}, {"sinceSeq", 0}});
    EXPECT_EQ(r["generation"], 2);
    EXPECT_TRUE(r["rows"].empty());
    EXPECT_EQ(r["lastSeq"], 7) << "seq never restarts (ruling M3)";
    out.addRow("t", {99});
    r = call(out, "rows", {{"view", "t"}, {"sinceSeq", 0}});
    ASSERT_EQ(r["rows"].size(), 1u);
    EXPECT_EQ(r["rows"][0]["seq"], 8);
    EXPECT_LE(r["firstSeq"].get<int64_t>(), 1) << "no row of this generation was dropped: no gap for a reader from 0";
    r = call(out, "image", {{"view", "colour"}, {"fromRow", 0}});
    EXPECT_EQ(r["generation"], 2);
    EXPECT_EQ(r["height"], 0);
    // One view only
    call(out, "clear", {{"view", "t"}}, &st);
    EXPECT_EQ(st, ZSE_OK);
    r = call(out, "image", {{"view", "colour"}, {"fromRow", 0}});
    EXPECT_EQ(r["generation"], 2);
    out.clear();
    r = call(out, "rows", {{"view", "t"}, {"sinceSeq", 0}});
    EXPECT_EQ(r["generation"], 4);
}

TEST(DecoderOutput, BadParamsErrors) {
    DecoderOutput out("o", "T", {simpleTable(5), imageView(PixelFormat::Gray8, 10), logView()});
    zse_status st;
    call(out, "rows", {{"view", "nope"}, {"sinceSeq", 0}}, &st);
    EXPECT_EQ(st, ZSE_ERR_OUT_OF_RANGE);
    call(out, "rows", {{"view", "colour"}, {"sinceSeq", 0}}, &st);
    EXPECT_EQ(st, ZSE_ERR_OUT_OF_RANGE) << "rows of an image view";
    call(out, "rows", {{"view", "t"}, {"sinceSeq", "x"}}, &st);
    EXPECT_EQ(st, ZSE_ERR_TYPE_MISMATCH);
    call(out, "rows", {{"view", 3}}, &st);
    EXPECT_EQ(st, ZSE_ERR_TYPE_MISMATCH);
    call(out, "rows", json::array(), &st);
    EXPECT_EQ(st, ZSE_ERR_TYPE_MISMATCH);
    call(out, "image", {{"view", "colour"}, {"fromRow", -1}}, &st);
    EXPECT_EQ(st, ZSE_ERR_OUT_OF_RANGE);
    call(out, "image", {{"view", "t"}, {"fromRow", 0}}, &st);
    EXPECT_EQ(st, ZSE_ERR_OUT_OF_RANGE);
    call(out, "image", {{"view", "colour"}, {"fromRow", "0"}}, &st);
    EXPECT_EQ(st, ZSE_ERR_TYPE_MISMATCH);
    call(out, "clear", {{"view", "nope"}}, &st);
    EXPECT_EQ(st, ZSE_ERR_OUT_OF_RANGE);
    call(out, "clear", {{"view", 1}}, &st);
    EXPECT_EQ(st, ZSE_ERR_TYPE_MISMATCH);
}

TEST(DecoderOutput, CleanTextRules) {
    EXPECT_EQ(cleanText("A\x1b[31mB", 100), "AB");
    EXPECT_EQ(cleanText("A\x1b" "B", 100), "AB") << "a lone ESC";
    EXPECT_EQ(cleanText(std::string("HI\x03\x00", 4), 100), "HI");
    EXPECT_EQ(cleanText("a\tb\r\nc", 100), "a b c");
    EXPECT_EQ(cleanText("\xff", 100), "\xEF\xBF\xBD");
    EXPECT_EQ(cleanText("x\xC3", 100), "x\xEF\xBF\xBD") << "a truncated sequence";
    EXPECT_EQ(cleanText("L\xE2\x80\xAER", 100), "LR") << "U+202E";
    EXPECT_EQ(cleanText("L\xE2\x80\x8E\xE2\x81\xA6R", 100), "LR") << "U+200E, U+2066";
    EXPECT_EQ(cleanText("a\xE2\x80\x8B" "b\xE2\x80\x8D" "c\xE2\x81\xA0" "d\xEF\xBB\xBF" "e\xD8\x9C" "f", 100), "abcdef")
        << "U+200B, U+200D, U+2060, U+FEFF, U+061C (review M-d)";
    EXPECT_EQ(cleanText("a\xC2\xAD" "b\xE1\xA0\x8E" "c\xE2\x81\xA2" "d\xE2\x81\xA3" "e\xE2\x81\xA4" "f\xE2\x81\xA1" "g", 100), "abcdefg")
        << "U+00AD, U+180E, U+2061-2064";
    EXPECT_EQ(cleanText("a\xEF\xBF\xB9" "b\xEF\xBF\xBA" "c\xEF\xBF\xBB" "d", 100), "abcd") << "U+FFF9-FFFB";
    EXPECT_EQ(cleanText("a\xF3\xA0\x80\x80" "b\xF3\xA0\x81\x81" "c\xF3\xA0\x81\xBF" "d", 100), "abcd")
        << "tag characters U+E0000, U+E0041, U+E007F";
    EXPECT_EQ(cleanText("a\xEF\xB8\x80" "b\xEF\xB8\x8F" "c\xF3\xA0\x84\x80" "d\xF3\xA0\x87\xAF" "e", 100), "abcde")
        << "variation selectors U+FE00, U+FE0F, U+E0100, U+E01EF";
    EXPECT_EQ(cleanText("a\xEF\xB8\xA0" "b\xF3\xA0\x82\x80" "c\xF3\xA0\x87\xB0" "d", 100), "a\xEF\xB8\xA0" "b\xF3\xA0\x82\x80" "c\xF3\xA0\x87\xB0" "d")
        << "neighbours kept: U+FE20, U+E0080, U+E01F0";
    EXPECT_EQ(cleanText("a\xE2\x80\xA8" "b\xE2\x80\xA9" "c", 100), "a b c") << "U+2028/2029 become a space (ruling M4)";
    EXPECT_EQ(cleanText("a\x7f\x01" "b\xC2\x85" "c", 100), "abc") << "DEL, C0 and C1 (U+0085)";
    EXPECT_EQ(cleanText("  a    b  ", 100), "a b");
    std::string e;
    for (int i = 0; i < 2000; i++) e += "\xC3\xA9";
    const std::string cut = cleanText(e, 1001);
    EXPECT_EQ(cut.size(), 1000u) << "cut on a boundary";
    EXPECT_EQ(cleanText("caf\xC3\xA9 \xE2\x82\xAC", 100), "caf\xC3\xA9 \xE2\x82\xAC") << "valid UTF-8 stays";
    EXPECT_EQ(cleanText("\xF0\x9F\x93\x9F", 100), "\xF0\x9F\x93\x9F") << "4-byte character";
    EXPECT_EQ(cleanText("\xED\xA0\x80", 100).find("\xED"), std::string::npos) << "a surrogate is invalid UTF-8";
}

TEST(DecoderOutput, Base64) {
    const uint8_t a[] = {'M', 'a', 'n'};
    EXPECT_EQ(base64(a, 3), "TWFu");
    EXPECT_EQ(base64(a, 2), "TWE=");
    EXPECT_EQ(base64(a, 1), "TQ==");
    EXPECT_EQ(base64(a, 0), "");
}

TEST(DecoderOutput, AddRowNeverTakesApiMutex) {
    DecoderOutput out("o", "T", {simpleTable(100), logView()});
    std::unique_lock<std::recursive_mutex> api(zeesdr::Engine::apiMutex());
    std::atomic<bool> done{false};
    std::thread t([&] {
        for (int i = 0; i < 1000; i++) out.addRow("t", {i});
        out.log("line");
        done = true;
    });
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (!done && std::chrono::steady_clock::now() < end) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const bool finished = done.load();
    api.unlock();
    t.join();
    EXPECT_TRUE(finished) << "addRow waited for the API mutex";
}

TEST(DecoderOutput, MethodsRegisteredOnTheOwner) {
    DecoderOutput out("DecoderOutputTestOwner", "T", {simpleTable(5)});
    ASSERT_TRUE(out.registerMethods());
    EXPECT_FALSE(out.registerMethods()) << "already registered";
    out.addRow("t", {42});
    json r;
    ASSERT_EQ(zeesdr::methods().call("DecoderOutputTestOwner", "describe", json::object(), r), ZSE_OK);
    EXPECT_EQ(r["protocol"], 1);
    ASSERT_EQ(zeesdr::methods().call("DecoderOutputTestOwner", "rows", {{"view", "t"}, {"sinceSeq", 0}}, r), ZSE_OK);
    EXPECT_EQ(r["rows"].size(), 1u);
    ASSERT_EQ(zeesdr::methods().call("DecoderOutputTestOwner", "clear", json(), r), ZSE_OK);
    EXPECT_TRUE(r.is_null());
    zeesdr::methods().unregisterOwner("DecoderOutputTestOwner");
}
