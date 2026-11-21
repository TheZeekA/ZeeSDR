// SPDX-License-Identifier: GPL-3.0-or-later
// file_source module (engine/sdrpp/source_modules/file_source) against a live engine that loads the real module
// DLLs from the build's modules directory (ZEESDR_TEST_MODULES_DIR, see tests/CMakeLists.txt).
// The engine is shared by all module tests (module_env.h).
#include "module_env.h"
#include "support/iq_wav.h"
#include <network_path.h>  // file_source module source dir (tests/CMakeLists.txt)
#include <zeesdr/fft/fft_ring.h>
#include <zeesdr/settings/lint.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/view/vfo_registry.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <fstream>
#include <iterator>
#include <thread>

using namespace abitest;
using namespace std::chrono_literals;

namespace {

constexpr const char* kOwner = "source.File";

// Start-up state: a config written by an earlier run must be loaded (settings survive a restart).
struct FileSourceEnv {
    static inline fs::path root;
    static inline fs::path seedWav;  // persisted in file_source_config.json before zse_init
    static inline std::string pathAtStartup, float32AtStartup;  // registry values right after zse_init
    static inline double viewCenterAtStartup = 0;

    static std::string value(const char* key) { return moduletest::value(kOwner, key); }
};

const bool g_preInit = moduletest::onPreInit([](const fs::path& configDir) {
    FileSourceEnv::root = configDir.parent_path();
    FileSourceEnv::seedWav = FileSourceEnv::root / "seed_7000000Hz.wav";
    zeesdr::test::writeIqWav(FileSourceEnv::seedWav, zeesdr::test::makeFmTone(250000, 1000, 5000, 0.2, 10000), 250000,
                             true);
    std::ofstream cfg(configDir / "file_source_config.json", std::ios::binary);
    cfg << nlohmann::json{{"path", u8(FileSourceEnv::seedWav)}, {"float32", true}}.dump();
});

const bool g_postInit = moduletest::onPostInit([] {
    FileSourceEnv::pathAtStartup = FileSourceEnv::value("path");
    FileSourceEnv::float32AtStartup = FileSourceEnv::value("float32");
    FileSourceEnv::viewCenterAtStartup = zeesdr::vfos().viewCenterHz.load();
});

std::string jsonString(const std::string& s) { return nlohmann::json(s).dump(); }

zse_status setValue(const char* key, const std::string& json) { return zse_set_value(kOwner, key, json.c_str()); }

// Stops the source when a test ends, whatever happened.
struct StopOnExit {
    ~StopOnExit() { zse_stop(); }
};

nlohmann::json readJsonFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return nlohmann::json::parse(text, nullptr, false);
}

int64_t load(const volatile int64_t& v) { return std::atomic_ref<const volatile int64_t>(v).load(); }

// Plays `wav` and waits up to `timeout` for an FFT frame written after zse_start; returns its centre (NaN if none).
double playAndGetFrameCenter(const fs::path& wav, bool float32, std::chrono::milliseconds timeout) {
    EXPECT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(setValue("float32", float32 ? "true" : "false"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(setValue("path", jsonString(u8(wav))), ZSE_OK) << zse_last_error();

    const zse_fft_ring* ring = nullptr;
    EXPECT_EQ(zse_fft_attach(&ring), ZSE_OK);
    if (!ring) return NAN;
    const int64_t before = load(ring->write_seq);

    EXPECT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        const int64_t seq = load(ring->write_seq);
        if (seq >= 0 && seq > before) {
            const zse_fft_slot_header* s = zse_fft_slot(ring, seq);
            const int64_t s1 = load(s->seq);
            const double c = s->center_hz;
            std::atomic_thread_fence(std::memory_order_acquire);
            const int64_t s2 = load(s->seq);
            if (s1 == 2 * seq + 2 && s1 == s2) return c;
        }
        std::this_thread::sleep_for(5ms);
    }
    return NAN;
}

}  // namespace

TEST(FileSource, ModuleLoadsFromModulesDir) {
    REQUIRE_ENGINE();
    nlohmann::json mods = fetchJson([](char* b, size_t c, size_t* n) { return zse_list_modules(b, c, n); });
    auto it = std::find_if(mods.begin(), mods.end(), [](const nlohmann::json& m) { return m.value("name", "") == "file_source"; });
    ASSERT_NE(it, mods.end()) << mods.dump();
    EXPECT_TRUE((*it)["loaded"].get<bool>()) << mods.dump();
    EXPECT_EQ((*it)["instances"], nlohmann::json::array({"File Source"})) << mods.dump();

    nlohmann::json sources = fetchJson([](char* b, size_t c, size_t* n) { return zse_list_sources(b, c, n); });
    EXPECT_NE(std::find(sources.begin(), sources.end(), "File"), sources.end()) << sources.dump();
}

TEST(FileSource, SchemaLintClean) {
    REQUIRE_ENGINE();
    auto descs = zeesdr::settings().descriptors(kOwner);
    ASSERT_FALSE(descs.empty()) << "owner " << kOwner << " not registered";
    for (const auto& e : zeesdr::lintOwner(kOwner, descs)) ADD_FAILURE() << e.key << ": " << e.message;

    auto find = [&](const std::string& key) {
        return std::find_if(descs.begin(), descs.end(), [&](const auto& d) { return d.key == key; });
    };
    auto path = find("path");
    ASSERT_NE(path, descs.end());
    EXPECT_EQ(path->type, zeesdr::SettingType::File);
    EXPECT_EQ(path->tier, zeesdr::Tier::Simple);
    EXPECT_EQ(path->help.shortText, "A recording of radio signals to play back instead of a live device.");
    auto f32 = find("float32");
    ASSERT_NE(f32, descs.end());
    EXPECT_EQ(f32->type, zeesdr::SettingType::Bool);
    EXPECT_EQ(f32->tier, zeesdr::Tier::Advanced);
    EXPECT_EQ(descs.size(), 2u);
}

TEST(FileSource, PlaysFileAndProducesFft) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    const fs::path wav = FileSourceEnv::root / "test_100000000Hz.wav";
    zeesdr::test::writeIqWav(wav, zeesdr::test::makeFmTone(1024000, 1000, 5000, 2.0, 100000), 1024000, false);

    EXPECT_EQ(playAndGetFrameCenter(wav, false, 1000ms), 100e6);
    EXPECT_TRUE(zeesdr::vfos().centerFrequencyLocked.load()) << "a recording's centre frequency cannot be tuned";
}

TEST(FileSource, PlaysFloat32File) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    const fs::path wav = FileSourceEnv::root / "float_144800000Hz.wav";
    zeesdr::test::writeIqWav(wav, zeesdr::test::makeUsbTone(250000, 1000, 1.0, 20000), 250000, true);
    EXPECT_EQ(playAndGetFrameCenter(wav, true, 1000ms), 144.8e6);
}

TEST(FileSource, StartWithMissingFileFails) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    ASSERT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
    const fs::path missing = FileSourceEnv::root / "does_not_exist_100000000Hz.wav";
    ASSERT_EQ(setValue("path", jsonString(u8(missing))), ZSE_OK) << zse_last_error();

    EXPECT_EQ(zse_start(), ZSE_ERR_DEVICE);
    const std::string err = zse_last_error();
    EXPECT_NE(err.find("File"), std::string::npos) << err;
    EXPECT_NE(err.find("not found"), std::string::npos) << err;

    // The engine keeps working
    nlohmann::json sources = fetchJson([](char* b, size_t c, size_t* n) { return zse_list_sources(b, c, n); });
    EXPECT_NE(std::find(sources.begin(), sources.end(), "File"), sources.end());
    EXPECT_EQ(zse_stop(), ZSE_OK);
}

TEST(FileSource, StartWithInvalidFileFails) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    const fs::path junk = FileSourceEnv::root / "junk_100000000Hz.wav";
    {
        std::ofstream f(junk, std::ios::binary);
        f << "this is not a wav file, just some text that is long enough to fill a header";
    }
    ASSERT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setValue("path", jsonString(u8(junk))), ZSE_OK) << zse_last_error();
    EXPECT_EQ(zse_start(), ZSE_ERR_DEVICE);
    EXPECT_NE(std::string(zse_last_error()).find("WAV"), std::string::npos) << zse_last_error();
}

// Hostile or broken WAV headers: playback must refuse to start with a helpful message, never hang or crash.
namespace {

template <class T>
void putLe(std::string& s, T v) {
    s.append(reinterpret_cast<const char*>(&v), sizeof v);
}

// 44-byte WAV header + 4096 zero bytes of data
// format 0: 3 (IEEE float) for 32-bit, 1 (PCM) otherwise
std::string wavBytes(uint16_t channels, uint32_t sampleRate, uint16_t bits, uint16_t format = 0) {
    std::string s = "RIFF";
    putLe<uint32_t>(s, 36 + 4096);
    s += "WAVEfmt ";
    putLe<uint32_t>(s, 16);
    putLe<uint16_t>(s, format != 0 ? format : (bits == 32 ? 3 : 1));
    putLe<uint16_t>(s, channels);
    putLe<uint32_t>(s, sampleRate);
    putLe<uint32_t>(s, static_cast<uint32_t>(uint64_t(sampleRate) * channels * bits / 8));
    putLe<uint16_t>(s, static_cast<uint16_t>(channels * bits / 8));
    putLe<uint16_t>(s, bits);
    s += "data";
    putLe<uint32_t>(s, 4096);
    s.append(4096, '\0');
    return s;
}

struct BadWav {
    const char* name;
    std::string bytes;
    const char* expect;  // substring of zse_last_error
};

void PrintTo(const BadWav& b, std::ostream* os) { *os << b.name; }

class FileSourceBadWav : public ::testing::TestWithParam<BadWav> {};

}  // namespace

TEST_P(FileSourceBadWav, StartFailsWithHelpfulMessage) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    const BadWav& p = GetParam();
    const fs::path wav = FileSourceEnv::root / (std::string("bad_") + p.name + "_100000000Hz.wav");
    {
        std::ofstream f(wav, std::ios::binary);
        f.write(p.bytes.data(), static_cast<std::streamsize>(p.bytes.size()));
    }
    ASSERT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setValue("float32", "false"), ZSE_OK);
    ASSERT_EQ(setValue("path", jsonString(u8(wav))), ZSE_OK) << zse_last_error();
    const auto t0 = std::chrono::steady_clock::now();
    EXPECT_EQ(zse_start(), ZSE_ERR_DEVICE);
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 2s);
    const std::string err = zse_last_error();
    EXPECT_NE(err.find(p.expect), std::string::npos) << err;
}

INSTANTIATE_TEST_SUITE_P(
    FileSource, FileSourceBadWav,
    ::testing::Values(BadWav{"truncated", std::string("RIFF\0\0\0\0WAVEfmt \0\0\0\0", 20), "not a WAV recording"},
                      BadWav{"rate100Hz", wavBytes(2, 100, 16), "sample rate"},
                      BadWav{"rate0", wavBytes(2, 0, 16), "sample rate"},
                      BadWav{"rate200MHz", wavBytes(2, 200000000, 16), "sample rate"},
                      BadWav{"mono", wavBytes(1, 250000, 16), "channel"},
                      BadWav{"bits8", wavBytes(2, 250000, 8), "bit"},
                      BadWav{"int32", wavBytes(2, 250000, 32, 1), "32-bit whole-number"},
                      BadWav{"float16", wavBytes(2, 250000, 16, 3), "16-bit samples are compressed"},
                      BadWav{"adpcm16", wavBytes(2, 250000, 16, 2), "16-bit samples are compressed"}),
    [](const ::testing::TestParamInfo<BadWav>& i) { return std::string(i.param.name); });

TEST(FileSource, PathChangeWhilePlayingIsRejected) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    const fs::path wav = FileSourceEnv::root / "running_100000000Hz.wav";
    zeesdr::test::writeIqWav(wav, zeesdr::test::makeAmTone(250000, 1000, 0.5, 0), 250000, false);
    ASSERT_EQ(zse_select_source("File"), ZSE_OK);
    ASSERT_EQ(setValue("float32", "false"), ZSE_OK);
    ASSERT_EQ(setValue("path", jsonString(u8(wav))), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    EXPECT_EQ(setValue("path", jsonString(u8(FileSourceEnv::seedWav))), ZSE_ERR_REJECTED);
    EXPECT_EQ(FileSourceEnv::value("path"), jsonString(u8(wav)));
    ASSERT_EQ(zse_stop(), ZSE_OK);
    EXPECT_EQ(setValue("path", jsonString(u8(FileSourceEnv::seedWav))), ZSE_OK) << zse_last_error();
}

TEST(FileSource, SettingsLoadedFromConfigAtStartup) {
    REQUIRE_ENGINE();
    EXPECT_EQ(FileSourceEnv::pathAtStartup, jsonString(u8(FileSourceEnv::seedWav)));
    EXPECT_EQ(FileSourceEnv::float32AtStartup, "true");
    // File is the only source, so it is selected at start-up: the view is centred on the recording, not on the
    // config's "frequency" (100 MHz by default)
    EXPECT_EQ(FileSourceEnv::viewCenterAtStartup, 7e6);
}

TEST(FileSource, TuneIsRejectedWhileSelected) {
    REQUIRE_ENGINE();
    const fs::path wav = FileSourceEnv::root / "tune_100000000Hz.wav";
    zeesdr::test::writeIqWav(wav, zeesdr::test::makeAmTone(250000, 1000, 0.1, 0), 250000, false);
    ASSERT_EQ(zse_select_source("File"), ZSE_OK);
    ASSERT_EQ(setValue("path", jsonString(u8(wav))), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zeesdr::vfos().viewCenterHz.load(), 100e6);

    EXPECT_EQ(zse_tune(50e6), ZSE_ERR_REJECTED);
    EXPECT_NE(std::string(zse_last_error()).find("fixed"), std::string::npos) << zse_last_error();
    EXPECT_EQ(zeesdr::vfos().viewCenterHz.load(), 100e6);
}

TEST(FileSource, SettingsArePersisted) {
    REQUIRE_ENGINE();
    const fs::path wav = FileSourceEnv::root / "persist_433920000Hz.wav";
    zeesdr::test::writeIqWav(wav, zeesdr::test::makeAmTone(250000, 1000, 0.1, 0), 250000, false);
    ASSERT_EQ(setValue("path", jsonString(u8(wav))), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setValue("float32", "false"), ZSE_OK) << zse_last_error();

    // The module's own config (autosaved about once a second)
    const fs::path cfg = FileSourceEnv::root / "config" / "file_source_config.json";
    nlohmann::json j;
    for (int i = 0; i < 60; i++) {
        j = readJsonFile(cfg);
        if (j.is_object() && j.value("path", "") == u8(wav) && j.value("float32", true) == false) break;
        std::this_thread::sleep_for(100ms);
    }
    EXPECT_EQ(j.value("path", ""), u8(wav)) << j.dump();
    EXPECT_EQ(j.value("float32", true), false) << j.dump();
}

TEST(FileSource, RejectsWrongTypes) {
    REQUIRE_ENGINE();
    EXPECT_EQ(setValue("path", "42"), ZSE_ERR_TYPE_MISMATCH);
    EXPECT_EQ(setValue("float32", "\"yes\""), ZSE_ERR_TYPE_MISMATCH);
}

// A float recording containing NaN and infinity still plays, and the non-finite samples never reach the spectrum.
TEST(FileSource, NonFiniteFloatSamplesAreZeroed) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    const fs::path wav = FileSourceEnv::root / "nan_100000000Hz.wav";
    auto iq = zeesdr::test::makeFmTone(250000, 1000, 5000, 1.0, 20000);
    for (size_t i = 0; i < iq.size(); i += 7) iq[i] = {NAN, INFINITY};
    for (size_t i = 3; i < iq.size(); i += 11) iq[i] = {-INFINITY, NAN};
    zeesdr::test::writeIqWav(wav, iq, 250000, true);

    ASSERT_EQ(playAndGetFrameCenter(wav, true, 2000ms), 100e6);
    const zse_fft_ring* ring = nullptr;
    ASSERT_EQ(zse_fft_attach(&ring), ZSE_OK);
    // Several frames computed from the file: every bin is a finite, plausible dB value. (volk's power spectrum maps a
    // NaN or infinite input to a huge finite value, about +385 dB, rather than NaN, so check the magnitude too.)
    std::vector<float> bins;
    zse_fft_slot_header hdr{};
    int checked = 0;
    int64_t last = -1;
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (checked < 5 && std::chrono::steady_clock::now() < deadline) {
        const int64_t seq = load(ring->write_seq);
        if (seq > last && zeesdr::FftRing::readFrom(ring, seq, bins, hdr)) {
            last = seq;
            checked++;
            const auto bad = std::find_if(bins.begin(), bins.end(), [](float v) { return !std::isfinite(v) || v > 50.0f; });
            EXPECT_EQ(bad, bins.end()) << "frame " << seq << " bin " << (bad - bins.begin()) << " = " << (bad == bins.end() ? 0.0f : *bad) << " dB";
        }
        std::this_thread::sleep_for(20ms);
    }
    EXPECT_GE(checked, 5);
}

// The shell's file picker filters on the descriptor's extensions (schema "fileExtensions").
TEST(FileSource, PathHasWavExtensionFilter) {
    REQUIRE_ENGINE();
    auto descs = zeesdr::settings().descriptors(kOwner);
    auto path = std::find_if(descs.begin(), descs.end(), [](const auto& d) { return d.key == "path"; });
    ASSERT_NE(path, descs.end());
    EXPECT_EQ(path->fileExtensions, std::vector<std::string>{".wav"});
    nlohmann::json schema = fetchJson([](char* b, size_t c, size_t* n) { return zse_get_schema(kOwner, b, c, n); });
    bool found = false;
    for (const auto& s : schema["settings"]) {
        if (s["key"] != "path") continue;
        found = true;
        EXPECT_EQ(s["fileExtensions"], nlohmann::json::array({".wav"})) << s.dump();
        EXPECT_EQ(s["readOnly"], false);
        EXPECT_EQ(s["visible"], true);
    }
    EXPECT_TRUE(found) << schema.dump();
}

// Per-VFO signal meter: while a recording with a carrier plays, the Radio VFO's signalDbfs/snrDb telemetry arrives;
// after zse_stop both keys go null and the snapshot is empty.
TEST(FileSource, RadioVfoMeterTelemetry) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    ASSERT_TRUE(zeesdr::vfos().get("Radio").has_value()) << "the default config creates a Radio instance with a VFO";
    const fs::path wav = FileSourceEnv::root / "meter_100000000Hz.wav";
    zeesdr::test::writeIqWav(wav, zeesdr::test::makeFmTone(1024000, 1000, 5000, 3.0, 100000), 1024000, false);
    ASSERT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setValue("float32", "false"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setValue("path", jsonString(u8(wav))), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_vfo_set_offset("Radio", 100000), ZSE_OK) << zse_last_error();

    Recorder rec;
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    auto isMeter = [](const Recorder::Event& e, const char* key) {
        return e.type == ZSE_EVT_TELEMETRY && e.owner == "Radio" && e.payload.value("key", std::string()) == key;
    };
    auto sig = rec.waitFor([&](const Recorder::Event& e) { return isMeter(e, "signalDbfs") && e.payload["value"].is_number(); });
    ASSERT_EQ(sig.type, ZSE_EVT_TELEMETRY) << "no signalDbfs telemetry for the Radio VFO";
    auto snr = rec.waitFor([&](const Recorder::Event& e) { return isMeter(e, "snrDb") && e.payload["value"].is_number(); });
    ASSERT_EQ(snr.type, ZSE_EVT_TELEMETRY) << "no snrDb telemetry for the Radio VFO";
    EXPECT_GT(snr.payload["value"].get<double>(), 10.0) << "the carrier sits inside the VFO passband";
    const double v = sig.payload["value"].get<double>();
    EXPECT_EQ(std::round(v * 10) / 10, v) << "rounded to 0.1";

    ASSERT_EQ(zse_stop(), ZSE_OK) << zse_last_error();
    for (const char* key : {"signalDbfs", "snrDb"}) {
        auto ev = rec.waitFor([&](const Recorder::Event& e) { return isMeter(e, key) && e.payload["value"].is_null(); });
        EXPECT_EQ(ev.type, ZSE_EVT_TELEMETRY) << "no null for " << key << " after stop";
    }
    nlohmann::json snap = fetchJson([](char* b, size_t c, size_t* n) { return zse_get_telemetry("Radio", b, c, n); });
    EXPECT_FALSE(snap.contains("signalDbfs")) << snap.dump();
    EXPECT_FALSE(snap.contains("snrDb")) << snap.dump();
}

// At start-up the file source opens only a local drive path from its config (allowlist); every other spelling (UNC,
// NT/device namespaces, relative) could reach another machine and is opened by the first Start instead.
TEST(FileSource, OnlyLocalDrivePathsOpenAtStartup) {
    for (const char* p : {"C:\\rec\\x.wav", "C:/rec/x.wav", "z:\\x.wav", "\\\\?\\C:\\rec\\x.wav", "//?/c:/rec/x.wav"}) {
        EXPECT_TRUE(zeesdr::isLocalDrivePath(p)) << p;
    }
    for (const char* p : {"", "x.wav", "rec\\x.wav", "..\\x.wav", "\\rec\\x.wav", "/rec/x.wav", "C:x.wav", "C:",
                          "\\\\host\\share\\x.wav", "//host/share", "//host/share/x.wav", "\\/host/x.wav",
                          "\\??\\UNC\\host\\share\\x.wav", "\\??\\C:\\x.wav", "\\\\?\\UNC\\host\\share\\x.wav",
                          "//?/UNC/host/x.wav", "\\\\.\\UNC\\host\\share\\x.wav", "\\\\.\\D:\\x.wav", "\\\\.\\pipe\\x",
                          "\\\\?\\Volume{0}\\x.wav", "\\\\?\\GLOBALROOT\\Device\\Mup\\host\\x.wav", "\\\\", "\\\\?\\"}) {
        EXPECT_FALSE(zeesdr::isLocalDrivePath(p)) << p;
    }
}

// ---- the playback clock (pacer.h): a file plays at its own sample rate, whatever consumes it ----
#include "pacer.h"

TEST(FilePacer, WaitsUntilTheSamplesAreDue) {
    using namespace std::chrono;
    zeesdr::Pacer p(1000.0);  // 1000 samples a second
    const auto t0 = steady_clock::now();
    EXPECT_EQ(duration_cast<milliseconds>(p.sleepFor(100, t0)).count(), 100) << "100 samples are 100 ms of signal";
    EXPECT_EQ(duration_cast<milliseconds>(p.sleepFor(100, t0 + 100ms)).count(), 100) << "on time: the next 100 ms";
    EXPECT_EQ(duration_cast<milliseconds>(p.sleepFor(100, t0 + 350ms)).count(), 0) << "50 ms late: no sleep";
    EXPECT_EQ(duration_cast<milliseconds>(p.sleepFor(100, t0 + 360ms)).count(), 40) << "back on the clock";
}

TEST(FilePacer, AStallIsNotMadeUpWithABurst) {
    using namespace std::chrono;
    zeesdr::Pacer p(1000.0);
    const auto t0 = steady_clock::now();
    p.sleepFor(100, t0);
    EXPECT_EQ(p.sleepFor(100, t0 + 5s).count(), 0) << "stalled 5 s: restarts the clock";
    EXPECT_EQ(duration_cast<milliseconds>(p.sleepFor(100, t0 + 5s)).count(), 100) << "then plays at real time again";
}

TEST(FilePacer, BadRateIsSafe) {
    zeesdr::Pacer p(0.0);
    EXPECT_GE(p.sleepFor(10, std::chrono::steady_clock::now()).count(), 0);
}
