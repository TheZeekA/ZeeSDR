// SPDX-License-Identifier: GPL-3.0-or-later
// Recorder module (engine/sdrpp/misc_modules/recorder, Phase 3a Task 9) against the shared module engine. The File
// source plays a synthetic FM tone at 100 MHz (1.024 MS/s); recordings go to folders under the test's config root
// (never the user profile). Every test stops the recording and the source and restores mode, folder and decimation.
#include "module_env.h"
#include "support/iq_wav.h"
#include <signal_path/signal_path.h>
#include <zeesdr/settings/lint.h>
#include <zeesdr/settings/registry.h>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <thread>

using namespace abitest;
using namespace std::chrono_literals;

namespace {

constexpr const char* kOwner = "Recorder";
constexpr const char* kRadio2 = "Rec Radio";

const bool g_hooks = moduletest::onPreInit([](const fs::path&) { SetEnvironmentVariableA("ZEESDR_RECORDER_TEST_HOOKS", "1"); });

const fs::path& recording() {
    static const fs::path p = [] {
        const fs::path path = moduletest::root() / "rec_src_100000000Hz.wav";
        zeesdr::test::writeIqWav(path, zeesdr::test::makeFmTone(1024000, 1000, 5000, 2.0, 0), 1024000, false);
        return path;
    }();
    return p;
}

zse_status set(const char* key, const nlohmann::json& v) { return zse_set_value(kOwner, key, v.dump().c_str()); }
zse_status act(const char* key) { return zse_invoke_action(kOwner, key); }
zse_status call(const char* method, const nlohmann::json& p) {
    char buf[256];
    size_t n = 0;
    return zse_call(kOwner, method, p.dump().c_str(), buf, sizeof buf, &n);
}
// A test-only hook; the test skips in a Release build, which has none (Phase 3b security review).
#define TEST_HOOK(...)                                                                         \
    do {                                                                                       \
        const zse_status hookStatus = call("_test", __VA_ARGS__);                              \
        if (hookStatus == ZSE_ERR_NOT_FOUND) GTEST_SKIP() << "Release build: no test hooks";   \
        ASSERT_EQ(hookStatus, ZSE_OK);                                                         \
    } while (0)

nlohmann::json tel() {
    std::string buf(512, '\0');
    for (int i = 0; i < 10; i++) {
        size_t needed = 0;
        const zse_status s = zse_get_telemetry(kOwner, buf.data(), buf.size(), &needed);
        if (s == ZSE_OK) return nlohmann::json::parse(buf.c_str(), nullptr, false);
        if (s != ZSE_ERR_BUFFER_TOO_SMALL) break;
        buf.assign(needed + 64, '\0');
    }
    return nlohmann::json::object();
}
bool recordingNow() {
    auto t = tel();
    return t.value("recording", false);
}
std::string telStr(const char* k) {
    auto t = tel();
    return t.contains(k) && t[k].is_string() ? t[k].get<std::string>() : std::string();
}

bool waitUntil(const std::function<bool()>& pred, std::chrono::milliseconds timeout = 8s) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(20ms);
    }
    return pred();
}

struct Wav {
    bool ok = false;
    uint16_t format = 0, channels = 0, bits = 0;
    uint32_t rate = 0, riffSize = 0, dataSize = 0;
    uintmax_t fileSize = 0;
};
Wav readWav(const fs::path& p) {
    Wav w;
    std::ifstream f(p, std::ios::binary);
    unsigned char h[44];
    if (!f.read(reinterpret_cast<char*>(h), 44)) return w;
    if (std::memcmp(h, "RIFF", 4) != 0 || std::memcmp(h + 8, "WAVEfmt ", 8) != 0 || std::memcmp(h + 36, "data", 4) != 0) return w;
    std::memcpy(&w.riffSize, h + 4, 4);
    std::memcpy(&w.format, h + 20, 2);
    std::memcpy(&w.channels, h + 22, 2);
    std::memcpy(&w.rate, h + 24, 4);
    std::memcpy(&w.bits, h + 34, 2);
    std::memcpy(&w.dataSize, h + 40, 4);
    std::error_code ec;
    w.fileSize = fs::file_size(p, ec);
    w.ok = true;
    return w;
}
// A finished file: sizes match the file exactly.
bool finalised(const Wav& w) { return w.ok && w.dataSize + 44 == w.fileSize && w.riffSize == w.dataSize + 36; }

std::vector<fs::path> wavsIn(const fs::path& dir) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir, ec))
        if (e.path().extension() == ".wav") out.push_back(e.path());
    std::sort(out.begin(), out.end());
    return out;
}

// Plays the recording and points the recorder at a fresh folder under the config root.
struct RecFixture {
    fs::path dir;
    explicit RecFixture(const std::string& tag, const char* mode = "audio") {
        dir = moduletest::root() / "rec" / tag;
        std::error_code ec;
        fs::remove_all(dir, ec);
        act("stop");
        call("_test", {{"maxDataBytes", 0xF0000000ull}, {"freeBytes", nullptr}, {"failWrites", false}});  // absent in Release builds (no test hooks)
        EXPECT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("source.File", "float32", "false"), ZSE_OK);
        EXPECT_EQ(zse_set_value("source.File", "path", nlohmann::json(u8(recording())).dump().c_str()), ZSE_OK) << zse_last_error();
        EXPECT_EQ(set("mode", mode), ZSE_OK) << zse_last_error();
        EXPECT_EQ(set("folder", u8(dir)), ZSE_OK) << zse_last_error();
        EXPECT_EQ(set("sampleType", "int16"), ZSE_OK);
        EXPECT_EQ(set("stereo", true), ZSE_OK);
        EXPECT_EQ(set("nameTemplate", "$t_$y-$M-$d_$h-$m-$s_$f_$n"), ZSE_OK);
        EXPECT_EQ(call("setLabel", {{"text", ""}}), ZSE_OK);
        EXPECT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    }
    ~RecFixture() {
        act("stop");
        zse_stop();
        zse_set_value("core", "iq.decimation", "\"1\"");
        call("_test", {{"maxDataBytes", 0xF0000000ull}, {"freeBytes", nullptr}, {"failWrites", false}});
        set("mode", "audio");
    }
};

}  // namespace

TEST(Recorder, SchemaAdvancedWithHelp) {
    REQUIRE_ENGINE();
    ASSERT_TRUE(zeesdr::settings().hasOwner(kOwner)) << "recorder.dll is not loaded from " << ZEESDR_TEST_MODULES_DIR;
    const auto descs = zeesdr::settings().descriptors(kOwner);
    for (const auto& err : zeesdr::lintOwner(kOwner, descs)) ADD_FAILURE() << err.key << ": " << err.message;
    std::vector<std::string> keys;
    for (const auto& d : descs) {
        keys.push_back(d.key);
        EXPECT_EQ(d.tier, zeesdr::Tier::Advanced) << d.key;
        EXPECT_FALSE(d.help.shortText.empty()) << d.key;
        if (d.readOnly) continue;
        EXPECT_FALSE(d.help.detail.empty()) << d.key;
        EXPECT_FALSE(d.help.effect.empty()) << d.key;
        EXPECT_FALSE(d.help.whenToChange.empty()) << d.key;
        if (d.key == "sampleType") {  // ruling I4
            ASSERT_EQ(d.options.size(), 2u);
            EXPECT_EQ(d.options[0].value, "int16");
            EXPECT_EQ(d.options[1].value, "float32");
        }
        if (d.key == "folder") EXPECT_EQ(d.type, zeesdr::SettingType::Folder);
    }
    EXPECT_EQ(keys, (std::vector<std::string>{"mode", "folder", "audioStream", "stereo", "sampleType", "skipSilence",
                                              "nameTemplate", "timezone", "start", "stop", "recording", "elapsedSec",
                                              "fileBytes", "freeBytes", "filePath", "levelDb", "lastStop"}));
}

TEST(Recorder, StartRefusedWhileStopped) {
    REQUIRE_ENGINE();
    ASSERT_EQ(zse_stop(), ZSE_OK);
    EXPECT_EQ(act("start"), ZSE_ERR_REJECTED);
    EXPECT_STREQ(zse_last_error(), "Press Start first: there's nothing to record while the radio is stopped.");
    EXPECT_FALSE(recordingNow());
}

TEST(Recorder, FolderRules) {
    REQUIRE_ENGINE();
    EXPECT_EQ(set("folder", "\\\\nas\\share\\rec"), ZSE_ERR_OUT_OF_RANGE) << "UNC (ruling I3)";
    EXPECT_EQ(set("folder", "C:\\CON\\rec"), ZSE_ERR_OUT_OF_RANGE);
    EXPECT_EQ(set("folder", "rec"), ZSE_ERR_OUT_OF_RANGE);
    EXPECT_EQ(set("folder", ""), ZSE_OK) << "unset = the default folder";
}

TEST(Recorder, AudioRecordsPlayableWav) {
    REQUIRE_ENGINE();
    RecFixture fx("audio");
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(recordingNow());
    EXPECT_FALSE(fs::exists(fx.dir / "x")) << "sanity";
    std::this_thread::sleep_for(3s);
    ASSERT_EQ(act("stop"), ZSE_OK) << zse_last_error();
    EXPECT_FALSE(recordingNow());
    EXPECT_EQ(telStr("lastStop"), "") << "a user stop leaves no reason";
    const auto files = wavsIn(fx.dir);
    ASSERT_EQ(files.size(), 1u);
    EXPECT_EQ(u8(files[0]), telStr("filePath"));
    EXPECT_EQ(files[0].filename().u8string().rfind(u8"audio_", 0), 0u);
    const Wav w = readWav(files[0]);
    ASSERT_TRUE(finalised(w)) << "data " << w.dataSize << " file " << w.fileSize;
    EXPECT_EQ(w.format, 1);
    EXPECT_EQ(w.channels, 2);
    EXPECT_EQ(w.bits, 16);
    EXPECT_EQ(w.rate, static_cast<uint32_t>(std::lround(sigpath::sinkManager.getStreamSampleRate("Radio"))));
    const double secs = static_cast<double>(w.dataSize) / (w.rate * 4.0);
    auto t = tel();
    ASSERT_TRUE(t.contains("elapsedSec"));
    EXPECT_NEAR(secs, t["elapsedSec"].get<double>(), 0.5);
    EXPECT_NEAR(secs, 3.0, 1.0);
    // Not silent
    std::ifstream f(files[0], std::ios::binary);
    f.seekg(44 + w.rate * 4);  // skip the first second
    std::vector<int16_t> s(w.rate * 2);
    f.read(reinterpret_cast<char*>(s.data()), static_cast<std::streamsize>(s.size() * 2));
    double sum = 0;
    for (int16_t v : s) sum += double(v) * v;
    EXPECT_GT(std::sqrt(sum / s.size()), 50.0) << "the recording is silent";
}

// Ruling I1: the sizes are rewritten every 2 s while recording.
// A File source plays at its own sample rate whatever consumes it: with the audio output on "None" nothing else
// paces the stream, and a 3 s recording once held 5 minutes of signal ("5:00 - 58 MB" in the recordings list).
TEST(Recorder, FileSourceRecordingMatchesTheClockWithoutAnAudioOutput) {
    REQUIRE_ENGINE();
    constexpr const char* kSinkKey = "stream.Radio.sink";
    const std::string before = moduletest::value("core", kSinkKey);
    ASSERT_EQ(zse_set_value("core", kSinkKey, "\"None\""), ZSE_OK) << zse_last_error();
    {
        RecFixture fx("realtime");
        ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
        std::this_thread::sleep_for(3s);
        ASSERT_EQ(act("stop"), ZSE_OK) << zse_last_error();
        const auto files = wavsIn(fx.dir);
        ASSERT_EQ(files.size(), 1u);
        const Wav w = readWav(files[0]);
        ASSERT_TRUE(finalised(w));
        const double secs = static_cast<double>(w.dataSize) / (w.rate * w.channels * (w.bits / 8.0));
        EXPECT_NEAR(secs, 3.0, 1.0) << "the file holds " << secs << " s of signal for 3 s of wall time (" << w.dataSize << " bytes)";
        EXPECT_NEAR(tel().value("elapsedSec", 0.0), secs, 0.3) << "the readout and the file disagree";
    }
    zse_set_value("core", kSinkKey, before.c_str());
}

TEST(Recorder, HeaderPatchedWhileRecording) {
    REQUIRE_ENGINE();
    RecFixture fx("patch", "baseband");
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    const std::string fp = telStr("filePath");
    const fs::path file = fs::path(std::u8string(fp.begin(), fp.end()));
    std::this_thread::sleep_for(2600ms);
    const Wav w = readWav(file);
    ASSERT_TRUE(w.ok);
    EXPECT_GT(w.dataSize, 0u) << "the header still says 0 after 2.6 s";
    EXPECT_EQ(w.riffSize, w.dataSize + 36);
    EXPECT_LE(w.dataSize + 44, w.fileSize);
}

TEST(Recorder, BasebandRateMatchesEffectiveRate) {
    REQUIRE_ENGINE();
    RecFixture fx("baseband", "baseband");
    ASSERT_EQ(zse_set_value("core", "iq.decimation", "\"2\""), ZSE_OK) << zse_last_error();
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    std::this_thread::sleep_for(1s);
    ASSERT_EQ(act("stop"), ZSE_OK);
    const auto files = wavsIn(fx.dir);
    ASSERT_EQ(files.size(), 1u);
    EXPECT_NE(u8(files[0].filename()).find("100000000Hz"), std::string::npos) << u8(files[0]);
    const Wav w = readWav(files[0]);
    ASSERT_TRUE(finalised(w));
    EXPECT_EQ(w.channels, 2);
    EXPECT_EQ(w.rate, 512000u) << "header rate = the effective rate after decimation 2";
    EXPECT_EQ(w.rate, static_cast<uint32_t>(sigpath::iqFrontEnd.getSampleRate()));
    // ZeeSDR's File source plays it back at its frequency
    ASSERT_EQ(zse_stop(), ZSE_OK);
    ASSERT_EQ(zse_set_value("source.File", "path", nlohmann::json(u8(files[0])).dump().c_str()), ZSE_OK) << zse_last_error();
    EXPECT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    double hz = 0;
    ASSERT_EQ(zse_get_center_frequency(&hz, nullptr), ZSE_OK);
    EXPECT_DOUBLE_EQ(hz, 100e6);
}

TEST(Recorder, RateChangeStartsNewPart) {
    REQUIRE_ENGINE();
    RecFixture fx("ratechange", "baseband");
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    std::this_thread::sleep_for(500ms);
    ASSERT_EQ(zse_set_value("core", "iq.decimation", "\"2\""), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(waitUntil([&] { return wavsIn(fx.dir).size() == 2; }, 5s)) << "no second part";
    std::this_thread::sleep_for(500ms);
    ASSERT_EQ(act("stop"), ZSE_OK);
    const auto files = wavsIn(fx.dir);
    ASSERT_EQ(files.size(), 2u);
    const fs::path* part2 = nullptr;
    const fs::path* part1 = nullptr;
    for (const auto& f : files) (u8(f.filename()).find("_part2") != std::string::npos ? part2 : part1) = &f;
    ASSERT_TRUE(part1 && part2);
    const Wav a = readWav(*part1), b = readWav(*part2);
    EXPECT_TRUE(finalised(a));
    EXPECT_TRUE(finalised(b));
    EXPECT_EQ(a.rate, 1024000u);
    EXPECT_EQ(b.rate, 512000u);
}

TEST(Recorder, RollsOverBeforeWavLimit) {
    REQUIRE_ENGINE();
    RecFixture fx("rollover", "baseband");
    TEST_HOOK({{"maxDataBytes", 1 << 20}});
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(waitUntil([&] { return wavsIn(fx.dir).size() >= 2; }, 5s));
    ASSERT_EQ(act("stop"), ZSE_OK);
    for (const auto& f : wavsIn(fx.dir)) {
        const Wav w = readWav(f);
        EXPECT_TRUE(finalised(w)) << u8(f);
        EXPECT_LE(w.dataSize, 1u << 20) << u8(f);
    }
}

TEST(Recorder, DiskFullStopsAndKeepsValidFile) {
    REQUIRE_ENGINE();
    RecFixture fx("diskfull");
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    const std::string path = telStr("filePath");
    TEST_HOOK({{"freeBytes", 100ll << 20}});
    EXPECT_TRUE(waitUntil([] { return !recordingNow(); }, 5s));
    EXPECT_EQ(telStr("lastStop"), "Recording stopped: the drive is almost full. What was recorded is saved in " + path + ".");
    const auto files = wavsIn(fx.dir);
    ASSERT_EQ(files.size(), 1u);
    EXPECT_TRUE(finalised(readWav(files[0])));
    // And with under 200 MB free, start is refused
    EXPECT_EQ(act("start"), ZSE_ERR_REJECTED);
    EXPECT_NE(std::string(zse_last_error()).find("less than 200 MB free"), std::string::npos) << zse_last_error();
}

TEST(Recorder, WriteFailureStopsWithSentence) {
    REQUIRE_ENGINE();
    RecFixture fx("writefail");
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    const std::string path = telStr("filePath");
    TEST_HOOK({{"failWrites", true}});
    EXPECT_TRUE(waitUntil([] { return !recordingNow(); }, 5s));
    EXPECT_EQ(telStr("lastStop"), "Recording stopped: ZeeSDR couldn't write to " + path + ". Was the drive removed?");
}

TEST(Recorder, SourceStopEndsRecording) {
    REQUIRE_ENGINE();
    RecFixture fx("sourcestop");
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    const std::string path = telStr("filePath");
    ASSERT_EQ(zse_stop(), ZSE_OK);
    EXPECT_TRUE(waitUntil([] { return !recordingNow(); }, 5s));
    EXPECT_EQ(telStr("lastStop"), "Recording stopped because the radio stopped. What was recorded is saved in " + path + ".");
    EXPECT_TRUE(finalised(readWav(wavsIn(fx.dir).at(0))));
}

TEST(Recorder, FolderNotWritableRefused) {
    REQUIRE_ENGINE();
    RecFixture fx("notwritable");
    const fs::path blocker = moduletest::root() / "rec" / "a_file";
    fs::create_directories(blocker.parent_path());
    {
        std::ofstream out(blocker, std::ios::binary);
        out << "x";
    }
    ASSERT_TRUE(fs::is_regular_file(blocker));
    ASSERT_EQ(set("folder", u8(blocker / "sub")), ZSE_OK);
    EXPECT_EQ(act("start"), ZSE_ERR_REJECTED);
    EXPECT_EQ(std::string(zse_last_error()), "ZeeSDR can't save recordings in \xE2\x80\x9C" + u8(blocker / "sub") +
                                                 "\xE2\x80\x9D. Pick another folder in the Recorder settings.");
}

TEST(Recorder, SetLabelNamesFile) {
    REQUIRE_ENGINE();
    RecFixture fx("label");
    ASSERT_EQ(call("setLabel", {{"text", "Test FM 100300000Hz"}}), ZSE_OK);
    EXPECT_EQ(call("setLabel", {{"text", 5}}), ZSE_ERR_TYPE_MISMATCH);
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(act("stop"), ZSE_OK);
    const auto files = wavsIn(fx.dir);
    ASSERT_EQ(files.size(), 1u);
    const std::string name = u8(files[0].filename());
    EXPECT_NE(name.find("_Test FM.wav"), std::string::npos) << name;
}

// Ruling I2: the same name in the same second never overwrites; " (2)" is added.
TEST(Recorder, SameSecondDoesNotOverwrite) {
    REQUIRE_ENGINE();
    RecFixture fx("samesecond");
    ASSERT_EQ(set("nameTemplate", "$t_fixed"), ZSE_OK);
    for (int i = 0; i < 2; i++) {
        ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
        ASSERT_EQ(act("stop"), ZSE_OK);
    }
    const auto files = wavsIn(fx.dir);
    ASSERT_EQ(files.size(), 2u);
    EXPECT_TRUE(fs::exists(fx.dir / "audio_fixed.wav"));
    EXPECT_TRUE(fs::exists(fx.dir / "audio_fixed (2).wav"));
}

// Ruling I2: a folder with non-ASCII characters (the config root is "zeesdr_tëst_用户_...").
TEST(Recorder, NonAsciiFolder) {
    REQUIRE_ENGINE();
    RecFixture fx("non_ascii");
    const fs::path dir = fx.dir / fs::path(u8"Aufnahmen \u00e9\u7528");
    ASSERT_EQ(set("folder", u8(dir)), ZSE_OK) << zse_last_error();
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(act("stop"), ZSE_OK);
    ASSERT_EQ(wavsIn(dir).size(), 1u) << "no file in " << u8(dir);
    EXPECT_TRUE(finalised(readWav(wavsIn(dir)[0])));
}

TEST(Recorder, ModeAndFolderLockedWhileRecording) {
    REQUIRE_ENGINE();
    RecFixture fx("locked");
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(set("mode", "baseband"), ZSE_ERR_REJECTED);
    EXPECT_STREQ(zse_last_error(), "Stop the recording before changing this.");
    EXPECT_EQ(set("folder", u8(fx.dir / "other")), ZSE_ERR_REJECTED);
    EXPECT_EQ(set("nameTemplate", "a/b"), ZSE_ERR_REJECTED);
    char buf[128];
    size_t n = 0;
    ASSERT_EQ(zse_call(kOwner, "estimate", "{}", buf, sizeof buf, &n), ZSE_OK);
    EXPECT_GT(nlohmann::json::parse(buf)["bytesPerSecond"].get<double>(), 0.0);
}

TEST(Recorder, SettingsPersist) {
    REQUIRE_ENGINE();
    ASSERT_EQ(act("stop"), ZSE_OK);
    const fs::path dir = moduletest::root() / "rec" / "persist";
    ASSERT_EQ(set("folder", u8(dir)), ZSE_OK);
    ASSERT_EQ(set("sampleType", "float32"), ZSE_OK);
    const fs::path cfg = moduletest::root() / "config" / "recorder_config.json";
    EXPECT_TRUE(waitUntil([&] {
        std::ifstream f(cfg, std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        auto j = nlohmann::json::parse(text, nullptr, false);
        return j.is_object() && j.contains(kOwner) && j[kOwner].value("folder", std::string()) == u8(dir) &&
               j[kOwner].value("sampleType", std::string()) == "float32" && !j[kOwner].contains("recPath");
    }));
    set("sampleType", "int16");
    EXPECT_FALSE(fs::exists(dir)) << "the folder is created only at Start (ruling I3)";
}

// Ruling B1 and review I1: an automatic stop racing a user stop, and deleting the instance while its threads post,
// never deadlock and always leave a finished file. Run it with ctest --repeat until-fail:20 after changing the
// recorder's threading.
TEST(Recorder, AutoStopRacesUserStop) {
    REQUIRE_ENGINE();
    {
        RecFixture fx("race");
        for (int i = 0; i < 4; i++) {
            ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
            TEST_HOOK({{"freeBytes", 100ll << 20}});
            std::this_thread::sleep_for(std::chrono::milliseconds(500 * i + 1700));  // around the 2 s tick
            ASSERT_EQ(act("stop"), ZSE_OK);
            EXPECT_FALSE(recordingNow());
            TEST_HOOK({{"freeBytes", nullptr}});
        }
        for (const auto& f : wavsIn(fx.dir)) EXPECT_TRUE(finalised(readWav(f))) << u8(f);
        // Delete the instance mid-recording (a write-failure post may be in flight), then recreate it
        ASSERT_EQ(set("mode", "baseband"), ZSE_OK);
        for (int i = 0; i < 3; i++) {
            ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
            TEST_HOOK({{"failWrites", true}});
            std::this_thread::sleep_for(std::chrono::milliseconds(20 * i));
            ASSERT_EQ(zse_delete_instance(kOwner), ZSE_OK) << zse_last_error();
            ASSERT_EQ(zse_create_instance("recorder", kOwner), ZSE_OK) << zse_last_error();
        }
    }
    EXPECT_TRUE(zeesdr::settings().hasOwner(kOwner));
    EXPECT_FALSE(recordingNow());
}

TEST(Recorder, ShutdownFinalisesFile) {
    REQUIRE_ENGINE();
    RecFixture fx("delete");
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    std::this_thread::sleep_for(700ms);
    ASSERT_EQ(zse_delete_instance(kOwner), ZSE_OK) << zse_last_error();  // as engine shutdown does
    const auto files = wavsIn(fx.dir);
    ASSERT_EQ(files.size(), 1u);
    EXPECT_TRUE(finalised(readWav(files[0])));
    ASSERT_EQ(zse_create_instance("recorder", kOwner), ZSE_OK) << zse_last_error();
}

// ---- Review of Task 9 ----

namespace {
// "\\?\" + the absolute path, so the test can read files past MAX_PATH.
fs::path lp(const fs::path& p) { return fs::path(L"\\\\?\\" + fs::absolute(p).lexically_normal().wstring()); }
uint16_t alignOf(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    unsigned char h[44];
    if (!f.read(reinterpret_cast<char*>(h), 44)) return 0;
    uint16_t a;
    std::memcpy(&a, h + 32, 2);
    return a;
}
uint64_t framesOf(const Wav& w) { return w.channels && w.bits ? w.dataSize / (w.channels * (w.bits / 8)) : 0; }
}  // namespace

// I1: a rate change rolls over at once: part 1 holds exactly the time before the change, and a change and a change back
// within one 2 s tick give three parts.
TEST(Recorder, RateChangeRollsOverAtOnce) {
    REQUIRE_ENGINE();
    RecFixture fx("ratechange_now", "baseband");
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    const auto t0 = std::chrono::steady_clock::now();
    std::this_thread::sleep_for(1000ms);
    ASSERT_EQ(zse_set_value("core", "iq.decimation", "\"2\""), ZSE_OK) << zse_last_error();
    const double before = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::this_thread::sleep_for(500ms);
    ASSERT_EQ(zse_set_value("core", "iq.decimation", "\"1\""), ZSE_OK) << zse_last_error();
    std::this_thread::sleep_for(500ms);
    ASSERT_EQ(act("stop"), ZSE_OK);
    const auto files = wavsIn(fx.dir);
    ASSERT_EQ(files.size(), 3u) << "change and change back within 2 s must give three parts";
    std::vector<Wav> parts(3);
    for (const auto& f : files) {
        const std::string n = u8(f.filename());
        const size_t i = n.find("_part3") != std::string::npos ? 2 : n.find("_part2") != std::string::npos ? 1 : 0;
        parts[i] = readWav(f);
        EXPECT_TRUE(finalised(parts[i])) << n;
    }
    EXPECT_EQ(parts[0].rate, 1024000u);
    EXPECT_EQ(parts[1].rate, 512000u);
    EXPECT_EQ(parts[2].rate, 1024000u);
    // Part 1 holds the time before the change. The wall clock here and the recorder's sample clock only agree to within
    // the scheduling latency of the start and of the rate change, which is unbounded on a loaded machine, so this is
    // not a tight NEAR. What it must still prove is that the rollover happened at once and not at the next 2 s tick (a
    // tick-aligned rollover would make part 1 about 2 s long, however fast the machine is) and that part 1 is not empty.
    const double part1 = static_cast<double>(framesOf(parts[0])) / parts[0].rate;
    EXPECT_GT(part1, 0.25) << "part 1 holds the time before the change";
    EXPECT_LT(part1, std::min(before + 0.75, 1.9)) << "the rollover waited for the 2 s tick instead of happening at once";
}

// I2: a folder around 240 characters deep, rolling over to part 2 (both names past MAX_PATH).
TEST(Recorder, LongFolderPathAndParts) {
    REQUIRE_ENGINE();
    RecFixture fx("longpath", "baseband");
    fs::path dir = fx.dir;
    while (u8(dir).size() < 240) dir /= "deep_folder_name";
    ASSERT_EQ(set("folder", u8(dir)), ZSE_OK) << zse_last_error();
    TEST_HOOK({{"maxDataBytes", 1 << 20}});
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(waitUntil([&] { return wavsIn(lp(dir)).size() >= 2; }, 5s));
    ASSERT_EQ(act("stop"), ZSE_OK);
    const auto files = wavsIn(lp(dir));
    ASSERT_GE(files.size(), 2u);
    for (const auto& f : files) EXPECT_TRUE(finalised(readWav(f))) << u8(f);
    EXPECT_GT(u8(files.back()).size(), 260u) << "the test must exceed MAX_PATH";
}

TEST(Recorder, Float32BasebandHeaderAndPlayback) {
    REQUIRE_ENGINE();
    RecFixture fx("float32", "baseband");
    ASSERT_EQ(set("sampleType", "float32"), ZSE_OK);
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    std::this_thread::sleep_for(700ms);
    ASSERT_EQ(act("stop"), ZSE_OK);
    const auto files = wavsIn(fx.dir);
    ASSERT_EQ(files.size(), 1u);
    const Wav w = readWav(files[0]);
    ASSERT_TRUE(finalised(w));
    EXPECT_EQ(w.format, 3);
    EXPECT_EQ(w.bits, 32);
    EXPECT_EQ(alignOf(files[0]), 8);
    // "Play in ZeeSDR": the File source with float32 on plays it at its frequency
    ASSERT_EQ(zse_stop(), ZSE_OK);
    ASSERT_EQ(zse_set_value("source.File", "float32", "true"), ZSE_OK);
    ASSERT_EQ(zse_set_value("source.File", "path", nlohmann::json(u8(files[0])).dump().c_str()), ZSE_OK) << zse_last_error();
    EXPECT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    double hz = 0;
    ASSERT_EQ(zse_get_center_frequency(&hz, nullptr), ZSE_OK);
    EXPECT_DOUBLE_EQ(hz, 100e6);
    zse_stop();
    zse_set_value("source.File", "float32", "false");
}

TEST(Recorder, MonoAudio) {
    REQUIRE_ENGINE();
    RecFixture fx("mono");
    ASSERT_EQ(set("stereo", false), ZSE_OK);
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    std::this_thread::sleep_for(700ms);
    ASSERT_EQ(act("stop"), ZSE_OK);
    const auto files = wavsIn(fx.dir);
    ASSERT_EQ(files.size(), 1u);
    const Wav w = readWav(files[0]);
    ASSERT_TRUE(finalised(w));
    EXPECT_EQ(w.channels, 1);
    EXPECT_EQ(alignOf(files[0]), 2);
}

// Frames continue across parts: together the parts hold the whole recording.
TEST(Recorder, FramesContinueAcrossParts) {
    REQUIRE_ENGINE();
    RecFixture fx("continuity", "baseband");
    TEST_HOOK({{"maxDataBytes", 1 << 20}});
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    std::this_thread::sleep_for(1500ms);
    ASSERT_EQ(act("stop"), ZSE_OK);
    const double elapsed = tel().value("elapsedSec", 0.0);
    uint64_t frames = 0;
    const auto files = wavsIn(fx.dir);
    ASSERT_GE(files.size(), 3u);
    for (const auto& f : files) {
        const Wav w = readWav(f);
        EXPECT_TRUE(finalised(w));
        EXPECT_EQ(w.dataSize % 4, 0u) << "a part ends on a whole frame";
        frames += framesOf(w);
    }
    EXPECT_NEAR(static_cast<double>(frames) / 1024000.0, elapsed, 0.05) << "parts lost or repeated samples";
    EXPECT_NEAR(elapsed, 1.5, 0.6);
}

TEST(Recorder, ReceiverRemovedStopsRecording) {
    REQUIRE_ENGINE();
    RecFixture fx("receiver");
    struct Cleanup {
        ~Cleanup() {
            if (zeesdr::settings().hasOwner(kRadio2)) zse_delete_instance(kRadio2);
            set("audioStream", "");
        }
    } cleanup;
    ASSERT_EQ(zse_create_instance("radio", kRadio2), ZSE_OK) << zse_last_error();
    ASSERT_EQ(set("audioStream", kRadio2), ZSE_OK) << zse_last_error();
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    const std::string path = telStr("filePath");
    std::this_thread::sleep_for(300ms);
    ASSERT_EQ(zse_delete_instance(kRadio2), ZSE_OK) << zse_last_error();
    EXPECT_FALSE(recordingNow());
    EXPECT_EQ(telStr("lastStop"), "Recording stopped because its receiver was removed. What was recorded is saved in " + path + ".");
    EXPECT_TRUE(finalised(readWav(wavsIn(fx.dir).at(0))));
}

// skipSilence leaves out what the squelch mutes.
TEST(Recorder, SkipSilenceWritesNothingWhileMuted) {
    REQUIRE_ENGINE();
    RecFixture fx("silence");
    const std::string sqOn = moduletest::value("Radio", "squelchEnabled"), sqLevel = moduletest::value("Radio", "squelchLevel");
    struct Restore {
        std::string on, level;
        ~Restore() {
            zse_set_value("Radio", "squelchEnabled", on.c_str());
            zse_set_value("Radio", "squelchLevel", level.c_str());
            set("skipSilence", false);
        }
    } restore{sqOn, sqLevel};
    ASSERT_EQ(zse_set_value("Radio", "squelchEnabled", "true"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_set_value("Radio", "squelchLevel", "0"), ZSE_OK) << zse_last_error();  // never opens
    std::this_thread::sleep_for(300ms);
    ASSERT_EQ(set("skipSilence", true), ZSE_OK);
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    std::this_thread::sleep_for(1500ms);
    ASSERT_EQ(act("stop"), ZSE_OK);
    auto files = wavsIn(fx.dir);
    ASSERT_EQ(files.size(), 1u);
    const Wav quiet = readWav(files[0]);
    ASSERT_TRUE(finalised(quiet));
    EXPECT_LT(quiet.dataSize, quiet.rate * 4u / 4u) << "more than 0.25 s of silence was written";
    // The same without skipSilence writes it all
    ASSERT_EQ(set("skipSilence", false), ZSE_OK);
    ASSERT_EQ(set("nameTemplate", "$t_loud"), ZSE_OK);
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    std::this_thread::sleep_for(1500ms);
    ASSERT_EQ(act("stop"), ZSE_OK);
    ASSERT_TRUE(fs::exists(fx.dir / "audio_loud.wav"));
    EXPECT_GT(readWav(fx.dir / "audio_loud.wav").dataSize, quiet.rate * 4u);
}

// Review M2: parts are named after part 1's actual name, " (n)" included.
TEST(Recorder, PartsKeepTheUniqueSuffix) {
    REQUIRE_ENGINE();
    RecFixture fx("unique_parts", "baseband");
    ASSERT_EQ(set("nameTemplate", "$t_fixed_$f"), ZSE_OK);
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(act("stop"), ZSE_OK);
    TEST_HOOK({{"maxDataBytes", 1 << 20}});
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(waitUntil([&] { return fs::exists(fx.dir / "baseband_fixed_100000000Hz (2)_part2.wav"); }, 5s));
    ASSERT_EQ(act("stop"), ZSE_OK);
    EXPECT_TRUE(fs::exists(fx.dir / "baseband_fixed_100000000Hz.wav"));
    EXPECT_TRUE(fs::exists(fx.dir / "baseband_fixed_100000000Hz (2).wav"));
    EXPECT_FALSE(fs::exists(fx.dir / "baseband_fixed_100000000Hz_part2.wav")) << "part 2 took the name of the first recording";
}

// After a write failure the file is still readable: its header describes no more than the file holds.
TEST(Recorder, FileReadableAfterWriteFailure) {
    REQUIRE_ENGINE();
    RecFixture fx("readable", "baseband");
    ASSERT_EQ(act("start"), ZSE_OK) << zse_last_error();
    std::this_thread::sleep_for(2500ms);  // one header patch
    TEST_HOOK({{"failWrites", true}});
    EXPECT_TRUE(waitUntil([] { return !recordingNow(); }, 5s));
    const auto files = wavsIn(fx.dir);
    ASSERT_EQ(files.size(), 1u);
    const Wav w = readWav(files[0]);
    ASSERT_TRUE(w.ok);
    EXPECT_GT(w.dataSize, 0u) << "the 2 s patch wrote the sizes";
    EXPECT_EQ(w.riffSize, w.dataSize + 36);
    EXPECT_LE(w.dataSize + 44, w.fileSize);
}

TEST(Recorder, StartRefusedWhileDisabled) {
    REQUIRE_ENGINE();
    RecFixture fx("disabled");
    struct ReEnable {
        ~ReEnable() { zse_enable_instance(kOwner, 1); }
    } reEnable;
    ASSERT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK) << zse_last_error();
    EXPECT_EQ(act("start"), ZSE_ERR_REJECTED);
    EXPECT_STREQ(zse_last_error(), "The recorder is turned off. Turn it on first.");
}
