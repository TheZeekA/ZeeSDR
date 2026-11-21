// SPDX-License-Identifier: GPL-3.0-or-later
// Pager decoder module (engine/sdrpp/decoder_modules/pager_decoder, Phase 4a Task 2) against the shared module engine.
// The File source plays synthetic POCSAG recordings made with support/pocsag_encoder.h; every message is synthetic.
// The file source does not pace playback, so a recording loops many times a second: tests check what was decoded,
// never how often. Every test turns the decoder off and stops the source when it ends.
#include "module_env.h"
#include "support/iq_wav.h"
#include "support/pocsag_encoder.h"
#include <signal_path/signal_path.h>
#include <zeesdr/config_repair.h>
#include <zeesdr/engine.h>
#include <zeesdr/settings/lint.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/telemetry/telemetry.h>
#include <zeesdr/view/vfo_registry.h>
#include <fstream>
#include <iterator>
#include <regex>
#include <functional>
#include <set>

using namespace abitest;
using namespace std::chrono_literals;

namespace {

constexpr const char* kOwner = "Pager Decoder";
constexpr double kCenter = 100e6;
constexpr double kOffset = 12500;
constexpr uint32_t kRate = 48000;

// Ruling B2: config.json says the decoder was on last time; it must still start off. All module tests run on this
// config (the defaults plus that flag), so each of them also starts with the decoder off.
const bool g_pre = moduletest::onPreInit([](const fs::path& configDir) {
    if (::testing::GTEST_FLAG(filter) == "Receivers.ConfigWithFiveRadiosLoadsFour") return;  // that test writes its own
    nlohmann::json conf = zeesdr::config::defaultConfig();
    conf["moduleInstances"]["Pager Decoder"]["enabled"] = true;
    std::ofstream f(configDir / "config.json", std::ios::binary);
    f << conf.dump();
});

std::string u8p(const fs::path& p) {
    std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

nlohmann::json tel() {
    std::string buf(1024, '\0');
    for (int i = 0; i < 10; i++) {
        size_t needed = 0;
        const zse_status s = zse_get_telemetry(kOwner, buf.data(), buf.size(), &needed);
        if (s == ZSE_OK) return nlohmann::json::parse(buf.c_str(), nullptr, false);
        if (s != ZSE_ERR_BUFFER_TOO_SMALL) break;
        buf.assign(needed + 64, '\0');
    }
    return nlohmann::json::object();
}
std::string telStr(const char* key) {
    auto t = tel();
    return t.contains(key) && t[key].is_string() ? t[key].get<std::string>() : std::string();
}

bool waitUntil(const std::function<bool()>& pred, std::chrono::milliseconds timeout = 15s) {
    const auto end = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < end) {
        if (pred()) return true;
        std::this_thread::sleep_for(20ms);
    }
    return pred();
}

nlohmann::json callJson(const char* method, const nlohmann::json& params, zse_status* st = nullptr) {
    std::string buf(1 << 20, '\0');
    size_t needed = 0;
    const std::string p = params.dump();
    const zse_status s = zse_call(kOwner, method, p.c_str(), buf.data(), buf.size(), &needed);
    if (st) *st = s;
    return s == ZSE_OK ? nlohmann::json::parse(buf.c_str(), nullptr, false) : nlohmann::json();
}
nlohmann::json rows(int64_t since = 0, int max = 500) {
    return callJson("rows", {{"view", "messages"}, {"sinceSeq", since}, {"max", max}});
}

std::optional<nlohmann::json> testHook() {
    std::string buf(256, '\0');
    size_t needed = 0;
    if (zse_call(kOwner, "_test", "{}", buf.data(), buf.size(), &needed) != ZSE_OK) return std::nullopt;
    return nlohmann::json::parse(buf.c_str());
}

// Plays `iq` (48 kHz float32) through the File source and turns the decoder on at centre + 12.5 kHz.
struct PagerFixture {
    explicit PagerFixture(const std::string& tag, const std::vector<std::complex<float>>& iq, bool enable = true) {
        const fs::path wav = moduletest::root() / (tag + "_100000000Hz.wav");
        zeesdr::test::writeIqWav(wav, iq, kRate, true);
        EXPECT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("source.File", "float32", "true"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("source.File", "path", nlohmann::json(u8p(wav)).dump().c_str()), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value(kOwner, "baud", "\"auto\""), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value(kOwner, "invert", "false"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_start(), ZSE_OK) << zse_last_error();
        if (enable) on();
    }
    void on() {
        EXPECT_EQ(zse_enable_instance(kOwner, 1), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_tune_vfo(kOwner, kCenter + kOffset), ZSE_OK) << zse_last_error();
    }
    ~PagerFixture() {
        zse_enable_instance(kOwner, 0);
        zse_stop();
        zse_set_value(kOwner, "invert", "false");
        zse_set_value(kOwner, "showToneOnly", "false");
    }
};

std::vector<std::complex<float>> page(uint32_t address, int function, const char* text, bool numeric, double baud,
                                      double ppm, uint32_t seed, bool invert = false) {
    return zeesdr::test::fskModulate(zeesdr::test::pocsagCodewords(address, function, text, numeric), baud, kRate, 4500,
                                     ppm, 20, seed, kOffset, 0.25, invert);
}

void append(std::vector<std::complex<float>>& a, const std::vector<std::complex<float>>& b) { a.insert(a.end(), b.begin(), b.end()); }

std::set<std::string> texts(const nlohmann::json& r) {
    std::set<std::string> out;
    if (!r.is_object()) return out;
    for (const auto& row : r["rows"]) out.insert(row["cells"][5].is_string() ? row["cells"][5].get<std::string>() : "");
    return out;
}

}  // namespace

TEST(Decoders, EnabledInConfigStartsOffAndDoesNotCrash) {
    REQUIRE_ENGINE();
    ASSERT_TRUE(zeesdr::settings().hasOwner(kOwner)) << "pager_decoder.dll is not loaded from " << ZEESDR_TEST_MODULES_DIR;
    nlohmann::json mods = fetchJson([](char* b, size_t c, size_t* n) { return zse_list_modules(b, c, n); });
    bool found = false;
    for (const auto& m : mods)
        for (const auto& i : m.value("instanceInfo", nlohmann::json::array()))
            if (i.value("name", std::string()) == kOwner) {
                found = true;
                EXPECT_FALSE(i.value("enabled", true)) << "config.json said enabled, but decoders start off (ruling B2)";
            }
    EXPECT_TRUE(found);
    EXPECT_FALSE(zeesdr::vfos().get(kOwner).has_value());
    // Turning it off again is harmless (idempotent)
    EXPECT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK);
}

TEST(Pager, DisabledStartsNothing) {
    REQUIRE_ENGINE();
    ASSERT_TRUE(zeesdr::settings().hasOwner(kOwner));
    EXPECT_FALSE(zeesdr::vfos().get(kOwner).has_value()) << "no VFO while off";
    if (auto h = testHook()) EXPECT_EQ(*h, (nlohmann::json{{"runningBlocks", 0}, {"threads", 0}}));
    nlohmann::json d = callJson("describe", nlohmann::json::object());
    EXPECT_EQ(d["protocol"], 1);
    EXPECT_EQ(d["views"][0]["id"], "messages");
    EXPECT_EQ(d["views"][0]["sensitive"], true);
    {
        PagerFixture fx("pg_on", std::vector<std::complex<float>>(kRate / 2));
        auto v = zeesdr::vfos().get(kOwner);
        ASSERT_TRUE(v.has_value());
        EXPECT_EQ(v->bandwidthHz, 12500);
        EXPECT_TRUE(v->bandwidthLocked);
        EXPECT_FALSE(v->selectable) << "a decoder VFO is never selectable (ruling I3)";
        EXPECT_NE(zeesdr::vfos().selected(), std::optional<std::string>(kOwner));
        if (auto h = testHook()) EXPECT_EQ(*h, (nlohmann::json{{"runningBlocks", 7}, {"threads", 1}})) << "splitter + 3 chains of 2, tick";
        EXPECT_TRUE(waitUntil([] { return telStr("state") == "waiting"; }, 3s)) << tel().dump();
        const int64_t gen = rows()["generation"].get<int64_t>();
        ASSERT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK);
        EXPECT_FALSE(zeesdr::vfos().get(kOwner).has_value());
        EXPECT_EQ(telStr("state"), "off");
        auto r = rows();
        EXPECT_TRUE(r["rows"].empty());
        EXPECT_GT(r["generation"].get<int64_t>(), gen) << "turning off clears the views";
        if (auto h = testHook()) EXPECT_EQ(*h, (nlohmann::json{{"runningBlocks", 0}, {"threads", 0}}));
    }
}

TEST(Pager, DecodesEachBaud) {
    REQUIRE_ENGINE();
    std::vector<std::complex<float>> iq;
    append(iq, page(1111111, 3, "HELLO 512", false, 512, 200, 1));
    append(iq, page(1234567, 3, "HELLO 1200", false, 1200, -200, 2));
    append(iq, page(222222, 0, "2400", true, 2400, 200, 3));
    Recorder rec;
    PagerFixture fx("pg_bauds", iq);
    EXPECT_TRUE(waitUntil([] { return texts(rows()).size() >= 3; }, 30s)) << rows().dump();
    auto r = rows();
    std::set<std::string> seen;
    for (const auto& row : r["rows"]) {
        const auto& c = row["cells"];
        const std::string text = c[5].get<std::string>();
        seen.insert(text);
        if (text == "HELLO 512") {
            EXPECT_EQ(c[1], 1111111);
            EXPECT_EQ(c[4], 512) << "decoded by the 512 baud chain";
            EXPECT_EQ(c[3], "Text");
        }
        else if (text == "HELLO 1200") {
            EXPECT_EQ(c[1], 1234567);
            EXPECT_EQ(c[2], 3);
            EXPECT_EQ(c[4], 1200);
        }
        else if (text == "2400") {
            EXPECT_EQ(c[1], 222222);
            EXPECT_EQ(c[3], "Numbers");
            EXPECT_EQ(c[4], 2400);
        }
        else {
            ADD_FAILURE() << "unexpected message: " << text;
        }
    }
    EXPECT_EQ(seen, (std::set<std::string>{"HELLO 512", "HELLO 1200", "2400"}));
    EXPECT_TRUE(waitUntil([] { return telStr("state") == "receiving"; }, 3s)) << tel().dump();
    auto act = callJson("rows", {{"view", "activity"}, {"sinceSeq", 0}});
    ASSERT_FALSE(act["rows"].empty());
    int received = 0, heard = 0;
    for (const auto& ar : act["rows"]) {
        const std::string line = ar["cells"][0].get<std::string>();
        received += line.rfind("Message received (", 0) == 0;
        heard += line.rfind("Heard POCSAG at ", 0) == 0;
    }
    EXPECT_EQ(received, 3);
    EXPECT_GE(heard, 1);
    // Privacy: no message text and no address in any event the engine sent (log lines, telemetry, ...)
    for (const auto& e : rec.snapshot()) {
        const std::string s = e.payload.dump();
        EXPECT_EQ(s.find("HELLO"), std::string::npos) << e.type << " " << s;
        EXPECT_EQ(s.find("1234567"), std::string::npos) << e.type << " " << s;
        EXPECT_EQ(s.find("1111111"), std::string::npos) << e.type << " " << s;
    }
}

TEST(Pager, InvertedSignalDecodesWithoutSetting) {
    REQUIRE_ENGINE();
    // The decoder tries both tone orders itself; the "Swap the two tones" setting is no longer needed
    PagerFixture fx("pg_inv", page(1234567, 3, "INVERTED", false, 1200, 0, 4, true));
    EXPECT_TRUE(waitUntil([] { return texts(rows()).count("INVERTED") == 1; }, 20s)) << rows().dump();
    EXPECT_TRUE(waitUntil([] { return telStr("status").find("1200 baud") != std::string::npos; }, 5s)) << tel().dump();
}

TEST(Pager, NoiseMakesNoMessages) {
    REQUIRE_ENGINE();
    // 2 s of noise only, looped for several seconds (well over 60 s of noise through the three chains)
    std::vector<std::complex<float>> iq = zeesdr::test::fskModulate({}, 1200, kRate, 4500, 0, 20, 77, kOffset, 1.0);
    PagerFixture fx("pg_noise", iq);
    std::this_thread::sleep_for(5s);
    EXPECT_TRUE(rows()["rows"].empty()) << rows().dump();
    EXPECT_EQ(telStr("state"), "waiting");
}

TEST(Pager, BurstStaysBounded) {
    REQUIRE_ENGINE();
    auto iq = zeesdr::test::fskModulate(zeesdr::test::pocsagBurst(1000), 2400, kRate, 4500, 0, 25, 5, kOffset, 0.1);
    PagerFixture fx("pg_burst", iq);
    EXPECT_TRUE(waitUntil([] { return rows(0, 1)["lastSeq"].get<int64_t>() >= 1000; }, 60s)) << rows(0, 1).dump();
    auto r = rows(0, 500);
    const int64_t last = r["lastSeq"].get<int64_t>(), first = r["firstSeq"].get<int64_t>();
    EXPECT_GE(first, 501) << "the ring keeps the newest 500";
    EXPECT_LE(last - first + 1, 500);
    EXPECT_GT(first, 0 + 1) << "the gap rule tells a reader from 0 that rows were dropped";
    EXPECT_LE(r["rows"].size(), 500u);
}

TEST(Pager, ToneOnlyHiddenUnlessAsked) {
    REQUIRE_ENGINE();
    std::vector<std::complex<float>> iq;
    append(iq, page(333333, 1, "", false, 1200, 0, 6));
    append(iq, page(444444, 3, "AFTER TONE", false, 1200, 0, 7));
    PagerFixture fx("pg_tone", iq);
    EXPECT_TRUE(waitUntil([] { return texts(rows()).count("AFTER TONE") == 1; }, 20s));
    const nlohmann::json first = rows();  // (a range-for over rows()["rows"] would outlive the temporary)
    for (const auto& row : first["rows"]) EXPECT_NE(row["cells"][3], "Tone only");
    ASSERT_EQ(zse_set_value(kOwner, "showToneOnly", "true"), ZSE_OK);
    EXPECT_TRUE(waitUntil([] {
        const nlohmann::json r = rows();
        for (const auto& row : r["rows"])
            if (row["cells"][3] == "Tone only" && row["cells"][1] == 333333) return true;
        return false;
    }, 20s)) << rows().dump();
}

// The VFO is moved outside the band behind the engine's back (the API always clamps): the decoder says so
TEST(Pager, OutOfBandState) {
    REQUIRE_ENGINE();
    PagerFixture fx("pg_oob", std::vector<std::complex<float>>(kRate));
    EXPECT_TRUE(waitUntil([] { return telStr("state") == "waiting"; }, 5s)) << tel().dump();
    {
        std::lock_guard<std::recursive_mutex> api(zeesdr::Engine::apiMutex());
        sigpath::vfoManager.setOffset(kOwner, 200000);  // the band is +-24 kHz
    }
    EXPECT_TRUE(waitUntil([] { return telStr("state") == "outOfBand"; }, 5s)) << tel().dump();
    EXPECT_EQ(telStr("status"), "The decoder's frequency is outside what the radio is receiving.");
}

TEST(Pager, FixtureDecodesThroughFileSource) {
    REQUIRE_ENGINE();
    const fs::path fixture = fs::path(ZEESDR_TEST_DATA_DIR) / "decoders" / "pocsag-synthetic-48k.wav";
    // Regenerate with: zeesdr_module_tests --gtest_filter=Pager.FixtureDecodesThroughFileSource --write-fixture
    bool write = false;
    for (const auto& a : ::testing::internal::GetArgvs()) write |= a == "--write-fixture";
    if (write) {
        fs::create_directories(fixture.parent_path());
        zeesdr::test::writeIqWav(fixture, page(1234567, 3, "ZEESDR TEST 1", false, 1200, 0, 1234), kRate, false);
    }
    ASSERT_TRUE(fs::exists(fixture)) << fixture;
    // The file name has no frequency: the source plays it at whatever centre; the decoder goes 12.5 kHz above it
    const fs::path copy = moduletest::root() / "pocsag_fixture_100000000Hz.wav";
    fs::copy_file(fixture, copy, fs::copy_options::overwrite_existing);
    ASSERT_EQ(zse_select_source("File"), ZSE_OK);
    ASSERT_EQ(zse_set_value("source.File", "float32", "false"), ZSE_OK);
    ASSERT_EQ(zse_set_value("source.File", "path", nlohmann::json(u8p(copy)).dump().c_str()), ZSE_OK);
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    struct Off {
        ~Off() {
            zse_enable_instance(kOwner, 0);
            zse_stop();
        }
    } off;
    ASSERT_EQ(zse_enable_instance(kOwner, 1), ZSE_OK);
    ASSERT_EQ(zse_tune_vfo(kOwner, kCenter + kOffset), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(waitUntil([] { return texts(rows()).count("ZEESDR TEST 1") == 1; }, 10s)) << rows().dump();
    EXPECT_LE(fs::file_size(fixture), 4u * 48000u * 4u + 44u) << "at most 4 s of 16-bit IQ";
}

// Turning the decoder on and off while the recording plays never deadlocks. Run it with --repeat until-fail:20.
TEST(Decoders, ToggleWhileStreamingNoDeadlock) {
    REQUIRE_ENGINE();
    PagerFixture fx("pg_toggle", page(1234567, 3, "TOGGLE", false, 1200, 0, 8), false);
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 20; i++) {
        ASSERT_EQ(zse_enable_instance(kOwner, 1), ZSE_OK);
        if (i % 3 == 0) ASSERT_EQ(zse_set_value(kOwner, "baud", i % 2 ? "\"1200\"" : "\"auto\""), ZSE_OK);
        std::this_thread::sleep_for(std::chrono::milliseconds(i % 7));
        ASSERT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK);
    }
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 20s);
    EXPECT_FALSE(zeesdr::vfos().get(kOwner).has_value());
    EXPECT_EQ(telStr("state"), "off");
}

// A settings change in flight and the instance deleted while it decodes: no crash (the hard rule)
TEST(Pager, DeleteWhilePostingHardRule) {
    REQUIRE_ENGINE();
    {
        PagerFixture fx("pg_delete", page(1234567, 3, "DELETE", false, 1200, 0, 9));
        for (int i = 0; i < 5; i++) {
            ASSERT_EQ(zse_set_value(kOwner, "baud", i % 2 ? "\"2400\"" : "\"auto\""), ZSE_OK);
            std::this_thread::sleep_for(std::chrono::milliseconds(20 * i));
            ASSERT_EQ(zse_delete_instance(kOwner), ZSE_OK) << zse_last_error();
            EXPECT_FALSE(zeesdr::vfos().get(kOwner).has_value());
            ASSERT_EQ(zse_create_instance("pager_decoder", kOwner), ZSE_OK) << zse_last_error();
            fx.on();
        }
    }
    ASSERT_TRUE(zeesdr::settings().hasOwner(kOwner));
    EXPECT_EQ(zse_set_value(kOwner, "baud", "\"auto\""), ZSE_OK);
}

TEST(Lint, PagerOwnerClean) {
    REQUIRE_ENGINE();
    const auto descs = zeesdr::settings().descriptors(kOwner);
    ASSERT_FALSE(descs.empty());
    for (const auto& e : zeesdr::lintOwner(kOwner, descs)) ADD_FAILURE() << e.key << ": " << e.message;
    for (const auto& d : descs) EXPECT_EQ(d.tier, zeesdr::Tier::Advanced) << d.key;
}

// Review (privacy): a future flog of decoded content must fail a test. The pager sources may not call flog at all.
TEST(Pager, SourcesNeverLog) {
    const fs::path src = fs::path(ZEESDR_TEST_DATA_DIR) / ".." / "engine" / "sdrpp" / "decoder_modules" / "pager_decoder" / "src";
    // Every source file that is built (Phase 3c review: globbed, so a new file is checked too). flex/ is upstream's FLEX
    // stub, kept but not built (pager_decoder/CMakeLists.txt).
    int files = 0;
    for (const auto& e : fs::recursive_directory_iterator(src)) {
        const fs::path rel = fs::relative(e.path(), src);
        if (!e.is_regular_file() || *rel.begin() == "flex") continue;
        const auto ext = e.path().extension();
        if (ext != ".cpp" && ext != ".h") continue;
        std::ifstream f(e.path(), std::ios::binary);
        ASSERT_TRUE(f.good()) << e.path();
        const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        // Comments may name flog (to say it is not used); code may not. // and /* */ comments are dropped, and string and
        // character literals are skipped while looking for them (a "//" inside a string is not a comment), then dropped
        std::string code;
        for (size_t i = 0; i < text.size();) {
            const char ch = text[i];
            if (ch == '"' || ch == '\'') {
                size_t j = i + 1;
                while (j < text.size() && text[j] != ch && text[j] != '\n') j += text[j] == '\\' ? 2 : 1;
                code += ch;  // the literal's content is not code
                code += ch;
                i = std::min(j + 1, text.size());
            }
            else if (text.compare(i, 2, "//") == 0) {
                const size_t nl = text.find('\n', i);
                i = nl == std::string::npos ? text.size() : nl;
            }
            else if (text.compare(i, 2, "/*") == 0) {
                const size_t end = text.find("*/", i + 2);
                i = end == std::string::npos ? text.size() : end + 2;
            }
            else {
                code += ch;
                i++;
            }
        }
        files++;
        // Any way of writing text out (second review M-7, Phase 3c review)
        static const std::regex kOutput(
            R"(\bprintf\s*\(|fprintf\s*\(\s*std(out|err)|\bputs\s*\(|\bfwrite\s*\(|std::cout|std::cerr|std::clog|OutputDebugString|flog::)");
        std::smatch hit;
        EXPECT_FALSE(std::regex_search(code, hit, kOutput)) << rel.string() << " writes text out (" << hit.str()
                                                             << "): decoded content must never be logged";
    }
    EXPECT_GE(files, 7) << "main.cpp, decoder.h and the five pocsag/ files";
}

// B3 (engine side of the shell's Pager.LastMessageFetchedAfterSourceStop): stopping the source keeps the rows, so the
// shell's fetch round on SOURCE_STOPPED still gets the last message
TEST(Pager, RowsSurviveSourceStop) {
    REQUIRE_ENGINE();
    PagerFixture fx("pg_stop", page(1234567, 3, "LAST ONE", false, 1200, 0, 10));
    ASSERT_TRUE(waitUntil([] { return texts(rows()).count("LAST ONE") == 1; }, 20s)) << rows().dump();
    ASSERT_EQ(zse_stop(), ZSE_OK);
    EXPECT_EQ(texts(rows()).count("LAST ONE"), 1u) << "the rows outlive the source";
}
