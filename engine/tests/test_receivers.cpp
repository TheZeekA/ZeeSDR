// SPDX-License-Identifier: GPL-3.0-or-later
// More than one receiver (Phase 3c, 3a Task 15 carried forward as 3b Task 6), engine side: what the shell relies on
// when the user adds and removes radios. The recorder's removal case is Recorder.ReceiverRemovedStopsRecording.
#include "module_env.h"
#include "support/capture_sink.h"
#include "support/goertzel.h"
#include "support/iq_wav.h"
#include <zeesdr/config_repair.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/view/vfo_registry.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#include <iterator>

using namespace abitest;
using namespace std::chrono_literals;

namespace {

// The audio sink's Debug-build "_test" hook; and, when Receivers.ConfigWithFiveRadiosLoadsFour runs on its own, a
// config.json listing 5 radios (the pager test's hook writes config.json too; it leaves it alone for this test)
bool g_fiveRadios = false;
const bool g_pre = moduletest::onPreInit([](const fs::path& configDir) {
    SetEnvironmentVariableA("ZEESDR_AUDIO_TEST_HOOKS", "1");
    if (::testing::GTEST_FLAG(filter) != "Receivers.ConfigWithFiveRadiosLoadsFour") return;
    g_fiveRadios = true;
    nlohmann::json conf = zeesdr::config::defaultConfig();
    for (const char* r : {"Radio 2", "Radio 3", "Radio 4", "Radio 5"}) conf["moduleInstances"][r] = {{"module", "radio"}, {"enabled", true}};
    std::ofstream f(configDir / "config.json", std::ios::binary);
    f << conf.dump();
});

constexpr double kCenter = 100e6;
constexpr uint32_t kIqRate = 250000;

std::string js(const std::string& s) { return nlohmann::json(s).dump(); }

bool waitUntil(const std::function<bool()>& pred, std::chrono::milliseconds timeout = 8s) {
    const auto end = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < end) {
        if (pred()) return true;
        std::this_thread::sleep_for(20ms);
    }
    return pred();
}

std::vector<std::string> optionValues(const std::string& owner, const std::string& key) {
    std::vector<std::string> out;
    for (const auto& d : zeesdr::settings().descriptors(owner))
        if (d.key == key)
            for (const auto& o : d.options) out.push_back(o.value);
    return out;
}
bool has(const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); }

std::vector<std::string> radioInstances() {
    std::vector<std::string> out;
    nlohmann::json mods = fetchJson([](char* b, size_t c, size_t* n) { return zse_list_modules(b, c, n); });
    for (const auto& m : mods)
        if (m.value("name", std::string()) == "radio")
            for (const auto& i : m.value("instances", nlohmann::json::array())) out.push_back(i.get<std::string>());
    return out;
}

// Deletes every radio but "Radio" when a test ends, and selects "Radio" again
struct OnlyFirstRadio {
    ~OnlyFirstRadio() {
        zse_stop();
        for (const auto& r : radioInstances())
            if (r != "Radio") zse_delete_instance(r.c_str());
        zse_select_vfo("Radio");
    }
};

nlohmann::json telOf(const char* owner) {
    std::string buf(2048, '\0');
    size_t needed = 0;
    if (zse_get_telemetry(owner, buf.data(), buf.size(), &needed) != ZSE_OK) return nlohmann::json::object();
    return nlohmann::json::parse(buf.c_str(), nullptr, false);
}

std::string u8p(const fs::path& p) {
    std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

}  // namespace

TEST(Receivers, CreateSecondRadioAddsVfoAndStream) {
    REQUIRE_ENGINE();
    OnlyFirstRadio cleanup;
    ASSERT_EQ(zse_create_instance("radio", "Radio 2"), ZSE_OK) << zse_last_error();
    auto v = zeesdr::vfos().get("Radio 2");
    ASSERT_TRUE(v.has_value()) << "a radio brings its VFO";
    EXPECT_TRUE(v->selectable);
    EXPECT_NE(moduletest::value("core", "stream.Radio 2.sink").rfind("<status", 0), 0u) << "its stream has a sink setting";
    EXPECT_NE(moduletest::value("core", "stream.Radio 2.volume").rfind("<status", 0), 0u);
    EXPECT_EQ(zeesdr::vfos().selected(), std::optional<std::string>("Radio")) << "adding does not move the selection";
}

// The recorder's audioStream and the scanner's vfo list every radio, also right after one is added or removed
TEST(Receivers, EnumsListEveryRadio) {
    REQUIRE_ENGINE();
    OnlyFirstRadio cleanup;
    Recorder rec;
    ASSERT_EQ(zse_create_instance("radio", "Radio 2"), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(waitUntil([] { return has(optionValues("Recorder", "audioStream"), "Radio 2"); })) << "recorder";
    EXPECT_TRUE(waitUntil([] { return has(optionValues("Scanner", "vfo"), "Radio 2"); })) << "scanner";
    EXPECT_TRUE(has(optionValues("Recorder", "audioStream"), "Radio"));
    EXPECT_TRUE(has(optionValues("Scanner", "vfo"), "Radio"));
    for (const char* owner : {"Recorder", "Scanner"}) {
        auto ev = rec.waitFor([&](const Recorder::Event& e) { return e.type == ZSE_EVT_SCHEMA_CHANGED && e.owner == owner; });
        EXPECT_EQ(ev.type, ZSE_EVT_SCHEMA_CHANGED) << owner << " announced its new options";
    }
    ASSERT_EQ(zse_delete_instance("Radio 2"), ZSE_OK);
    EXPECT_TRUE(waitUntil([] { return !has(optionValues("Recorder", "audioStream"), "Radio 2"); }));
    EXPECT_TRUE(waitUntil([] { return !has(optionValues("Scanner", "vfo"), "Radio 2"); }));
    // Phase 3c review: a decoder's VFO is not a receiver. Turning the VOR receiver on adds a VFO, never an option
    struct VorOff {
        ~VorOff() { zse_enable_instance("VOR Receiver", 0); }
    } vorOff;
    ASSERT_EQ(zse_enable_instance("VOR Receiver", 1), ZSE_OK) << zse_last_error();
    ASSERT_TRUE(zeesdr::vfos().get("VOR Receiver").has_value());
    ASSERT_EQ(zse_create_instance("radio", "Radio 3"), ZSE_OK) << zse_last_error();  // forces a refresh of the options
    EXPECT_TRUE(waitUntil([] { return has(optionValues("Scanner", "vfo"), "Radio 3"); }));
    EXPECT_FALSE(has(optionValues("Scanner", "vfo"), "VOR Receiver"));
    EXPECT_FALSE(has(optionValues("Recorder", "audioStream"), "VOR Receiver"));
    // ... the scanner refuses it, and it can't be selected
    EXPECT_EQ(zse_set_value("Scanner", "vfo", "\"VOR Receiver\""), ZSE_ERR_OUT_OF_RANGE) << "not an option";
    EXPECT_EQ(zse_select_vfo("VOR Receiver"), ZSE_ERR_REJECTED);
    EXPECT_STREQ(zse_last_error(), "'VOR Receiver' belongs to a decoder, not a receiver, so it can't be selected.");
}

TEST(Receivers, SelectionMovesOnRemove) {
    REQUIRE_ENGINE();
    OnlyFirstRadio cleanup;
    ASSERT_EQ(zse_create_instance("radio", "Radio 2"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_select_vfo("Radio 2"), ZSE_OK);
    EXPECT_EQ(zeesdr::vfos().selected(), std::optional<std::string>("Radio 2"));
    ASSERT_EQ(zse_delete_instance("Radio 2"), ZSE_OK);
    EXPECT_EQ(zeesdr::vfos().selected(), std::optional<std::string>("Radio")) << "back to the first receiver";
}

TEST(Receivers, SelectedVfoSurvivesRestart) {
    REQUIRE_ENGINE();
    OnlyFirstRadio cleanup;
    ASSERT_EQ(zse_create_instance("radio", "Radio 3"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_select_vfo("Radio 3"), ZSE_OK);
    // Saved in config.json ...
    const fs::path cfg = moduletest::root() / "config" / "config.json";
    nlohmann::json conf;
    EXPECT_TRUE(waitUntil([&] {
        std::ifstream f(cfg, std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        conf = nlohmann::json::parse(text, nullptr, false);
        return conf.is_object() && conf.value("selectedVfo", std::string()) == "Radio 3";
    })) << "selectedVfo was not saved";
    // ... and selected again at the next start when the receiver exists again (the restore rule)
    EXPECT_EQ(zeesdr::config::selectedVfoToRestore(conf, {"Radio", "Radio 3"}), std::optional<std::string>("Radio 3"));
    EXPECT_EQ(zeesdr::config::selectedVfoToRestore(conf, {"Radio"}), std::nullopt) << "gone: the default selection stays";
}

TEST(Receivers, RemovingScannedVfoStopsScanner) {
    REQUIRE_ENGINE();
    OnlyFirstRadio cleanup;
    struct ResetScanner {
        ~ResetScanner() {
            zse_invoke_action("Scanner", "stop");
            zse_set_value("Scanner", "vfo", "\"\"");
        }
    } reset;
    ASSERT_EQ(zse_create_instance("radio", "Radio 2"), ZSE_OK) << zse_last_error();
    // Any steady source will do: the scanner only has to be running on Radio 2
    const fs::path wav = moduletest::root() / "receivers_scan_100000000Hz.wav";
    zeesdr::test::writeIqWav(wav, zeesdr::test::makeFmTone(kIqRate, 1000, 5000, 1.0, 50000), kIqRate, true);
    ASSERT_EQ(zse_select_source("File"), ZSE_OK);
    ASSERT_EQ(zse_set_value("source.File", "float32", "true"), ZSE_OK);
    ASSERT_EQ(zse_set_value("source.File", "path", js(u8p(wav)).c_str()), ZSE_OK);
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    ASSERT_TRUE(waitUntil([] { return has(optionValues("Scanner", "vfo"), "Radio 2"); }));
    ASSERT_EQ(zse_set_value("Scanner", "target", "\"range\""), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_set_value("Scanner", "startHz", "99900000"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_set_value("Scanner", "stopHz", "100100000"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_set_value("Scanner", "vfo", "\"Radio 2\""), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_invoke_action("Scanner", "start"), ZSE_OK) << zse_last_error();
    ASSERT_TRUE(waitUntil([] { return telOf("Scanner").value("state", std::string()) != "idle"; }));
    ASSERT_EQ(zse_delete_instance("Radio 2"), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(waitUntil([] { return telOf("Scanner").value("notice", std::string()) == "Scan stopped because its receiver was removed."; }))
        << telOf("Scanner").dump();
    EXPECT_EQ(telOf("Scanner").value("state", std::string()), "idle");
}

// At most 4 receivers (P11): CPU, and the waterfall's colours stay distinct
TEST(Receivers, AtMostFour) {
    REQUIRE_ENGINE();
    OnlyFirstRadio cleanup;
    for (const char* name : {"Radio 2", "Radio 3", "Radio 4"}) ASSERT_EQ(zse_create_instance("radio", name), ZSE_OK) << name << ": " << zse_last_error();
    EXPECT_EQ(radioInstances().size(), 4u);
    EXPECT_EQ(zse_create_instance("radio", "Radio 5"), ZSE_ERR_REJECTED);
    EXPECT_STREQ(zse_last_error(), "Up to 4 receivers at once. Remove one first.");
    EXPECT_FALSE(zeesdr::vfos().get("Radio 5").has_value());
    // A disabled receiver still counts (it can be turned back on)
    ASSERT_EQ(zse_enable_instance("Radio 4", 0), ZSE_OK);
    EXPECT_EQ(zse_create_instance("radio", "Radio 5"), ZSE_ERR_REJECTED);
    ASSERT_EQ(zse_delete_instance("Radio 4"), ZSE_OK);
    EXPECT_EQ(zse_create_instance("radio", "Radio 5"), ZSE_OK) << "room again after a removal: " << zse_last_error();
}

// Feasibility gate (P11), first half: two radios produce audio at the same time, each its own tone in its own stream.
TEST(Receivers, TwoStreamsPlayToCaptureSinks) {
    REQUIRE_ENGINE();
    OnlyFirstRadio cleanup;
    struct RestoreSinks {
        ~RestoreSinks() {
            zse_stop();
            zse_set_value("core", "stream.Radio.sink", "\"None\"");
        }
    } restoreSinks;
    zeesdr::test::registerCaptureSink();
    ASSERT_EQ(zse_create_instance("radio", "Radio 2"), ZSE_OK) << zse_last_error();
    // Two NFM carriers: a 700 Hz tone at -100 kHz and a 1700 Hz tone at +100 kHz
    auto a = zeesdr::test::makeFmTone(kIqRate, 700, 2500, 2.0, -100000);
    auto b = zeesdr::test::makeFmTone(kIqRate, 1700, 2500, 2.0, 100000);
    for (size_t i = 0; i < a.size(); i++) a[i] += b[i];
    const fs::path wav = moduletest::root() / "receivers_two_100000000Hz.wav";
    zeesdr::test::writeIqWav(wav, a, kIqRate, true);
    for (const char* r : {"Radio", "Radio 2"}) {
        ASSERT_EQ(zse_set_value(r, "mode", "\"NFM\""), ZSE_OK) << r << ": " << zse_last_error();
        ASSERT_EQ(zse_set_value(r, "squelchEnabled", "false"), ZSE_OK) << zse_last_error();
        const std::string key = std::string("stream.") + r + ".sink";
        ASSERT_EQ(zse_set_value("core", key.c_str(), js(zeesdr::test::kCaptureProvider).c_str()), ZSE_OK) << zse_last_error();
    }
    ASSERT_EQ(zse_select_source("File"), ZSE_OK);
    ASSERT_EQ(zse_set_value("source.File", "float32", "true"), ZSE_OK);
    ASSERT_EQ(zse_set_value("source.File", "path", js(u8p(wav)).c_str()), ZSE_OK);
    ASSERT_EQ(zse_tune_vfo("Radio", kCenter - 100000), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_tune_vfo("Radio 2", kCenter + 100000), ZSE_OK) << zse_last_error();
    zeesdr::test::takeCapturedAudio("Radio");
    zeesdr::test::takeCapturedAudio("Radio 2");
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    // Collect 1 s of audio from each stream (after 0.5 s of settling)
    std::vector<float> l1, l2;
    auto mono = [](const std::vector<float>& st, std::vector<float>& out) {
        for (size_t i = 0; i + 1 < st.size(); i += 2) out.push_back(st[i]);
    };
    const size_t want = static_cast<size_t>(1.5 * zeesdr::test::kCaptureSampleRate);
    EXPECT_TRUE(waitUntil([&] {
        mono(zeesdr::test::takeCapturedAudio("Radio"), l1);
        mono(zeesdr::test::takeCapturedAudio("Radio 2"), l2);
        return l1.size() >= want && l2.size() >= want;
    }, 30s)) << l1.size() << " / " << l2.size() << " samples";
    ASSERT_GE(l1.size(), want);
    ASSERT_GE(l2.size(), want);
    const size_t skip = static_cast<size_t>(0.5 * zeesdr::test::kCaptureSampleRate), n = want - skip;
    std::vector<float> s1(l1.begin() + skip, l1.begin() + skip + n), s2(l2.begin() + skip, l2.begin() + skip + n);
    const auto w = zeesdr::test::detail::hann(n);
    const double sr = zeesdr::test::kCaptureSampleRate;
    const double r1own = zeesdr::test::detail::goertzelPower(s1, w, sr, 700), r1other = zeesdr::test::detail::goertzelPower(s1, w, sr, 1700);
    const double r2own = zeesdr::test::detail::goertzelPower(s2, w, sr, 1700), r2other = zeesdr::test::detail::goertzelPower(s2, w, sr, 700);
    EXPECT_GT(r1own, 0.01) << "Radio plays its tone";
    EXPECT_GT(r2own, 0.01) << "Radio 2 plays its tone";
    // goertzelPower returns an AMPLITUDE (support/goertzel.h: 2 sqrt(re^2 + im^2) / sum w), so 10x is 20 dB
    EXPECT_GT(r1own, 10 * r1other) << "Radio hears only its own carrier";
    EXPECT_GT(r2own, 10 * r2other) << "Radio 2 hears only its own carrier";
}

// Feasibility gate (P11), second half: the RtAudio sink opens two output streams at once. Tests never make a sound on
// the speakers: this one runs only when ZEESDR_ALLOW_AUDIO=1 is set (every test executable otherwise keeps the audio
// sink on its null device, support/no_audio.cpp), and even then both streams play at volume 0 (checked before the
// source starts). Skipped also on a machine with no output device.
TEST(Receivers, TwoStreamsOpenAudioSink) {
    REQUIRE_ENGINE();
    {
        char v[4] = {};
        if (GetEnvironmentVariableA("ZEESDR_TEST_NO_AUDIO", v, sizeof v) == 1 && v[0] == '1')
            GTEST_SKIP() << "opens the real audio device: run it only with ZEESDR_ALLOW_AUDIO=1 (it plays at volume 0)";
    }
    OnlyFirstRadio cleanup;
    struct RestoreSinks {
        ~RestoreSinks() {
            zse_stop();
            zse_set_value("core", "stream.Radio.sink", "\"None\"");
            zse_set_value("core", "stream.Radio.volume", "1.0");
        }
    } restoreSinks;
    ASSERT_EQ(zse_create_instance("radio", "Radio 2"), ZSE_OK) << zse_last_error();
    for (const char* r : {"Radio", "Radio 2"}) {
        const std::string base = std::string("stream.") + r;
        ASSERT_EQ(zse_set_value("core", (base + ".volume").c_str(), "0"), ZSE_OK) << zse_last_error();
        ASSERT_EQ(zse_set_value("core", (base + ".sink").c_str(), "\"Audio\""), ZSE_OK) << zse_last_error();
    }
    // A real output device must be chosen for both streams
    for (const char* owner : {"sink.Radio.Audio", "sink.Radio 2.Audio"}) {
        const auto devices = optionValues(owner, "device");
        const std::string dev = moduletest::value(owner, "device");
        if (devices.size() <= 1 || dev == "\"none\"" || dev.rfind("<status", 0) == 0)
            GTEST_SKIP() << "no audio output device on this machine (" << owner << " device " << dev << ")";
    }
    const fs::path wav = moduletest::root() / "receivers_audio_100000000Hz.wav";
    zeesdr::test::writeIqWav(wav, zeesdr::test::makeFmTone(kIqRate, 1000, 2500, 1.0, 50000), kIqRate, true);
    ASSERT_EQ(zse_select_source("File"), ZSE_OK);
    ASSERT_EQ(zse_set_value("source.File", "float32", "true"), ZSE_OK);
    ASSERT_EQ(zse_set_value("source.File", "path", js(u8p(wav)).c_str()), ZSE_OK);
    // Silent: both streams at volume 0 before anything plays (the samples reaching the device are zeros)
    for (const char* r : {"Radio", "Radio 2"}) {
        const std::string key = std::string("stream.") + r + ".volume";
        ASSERT_EQ(std::stod(moduletest::value("core", key.c_str())), 0.0) << key;
    }
    Recorder rec;
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    // Opening fails with a DEVICE_LOST event "Could not open the audio device ..." (audio_sink doStart)
    auto ev = rec.waitFor([](const Recorder::Event& e) {
        return e.type == ZSE_EVT_DEVICE_LOST && e.payload.value("message", std::string()).find("Could not open the audio device") != std::string::npos;
    }, 3s);
    EXPECT_EQ(ev.type, 0) << "a second output stream failed to open: " << ev.owner << " " << ev.payload.dump();
    // Phase 3c review: positively, both RtAudio streams are open and running (the Debug-build "_test" hook)
    for (const char* owner : {"sink.Radio.Audio", "sink.Radio 2.Audio"}) {
        std::string buf(128, '\0');
        size_t needed = 0;
        const zse_status s = zse_call(owner, "_test", "{}", buf.data(), buf.size(), &needed);
        if (s == ZSE_ERR_NOT_FOUND) GTEST_SKIP() << "no audio test hook in this build";
        ASSERT_EQ(s, ZSE_OK) << zse_last_error();
        const auto st = nlohmann::json::parse(buf.c_str());
        EXPECT_EQ(st.value("open", false), true) << owner << " " << st.dump();
        EXPECT_EQ(st.value("running", false), true) << owner << " " << st.dump();
    }
}

// More radios in config.json than receivers allowed: the first 4 load, the rest are left out with a plain sentence
// (Phase 3c review). The config is written only when this test runs alone (ctest runs one test per process).
TEST(Receivers, ConfigWithFiveRadiosLoadsFour) {
    REQUIRE_ENGINE();
    if (!g_fiveRadios) GTEST_SKIP() << "runs only on its own (--gtest_filter=Receivers.ConfigWithFiveRadiosLoadsFour)";
    const auto radios = radioInstances();
    EXPECT_EQ(radios.size(), 4u) << nlohmann::json(radios).dump();
    EXPECT_TRUE(has(radios, "Radio"));
    EXPECT_FALSE(zeesdr::vfos().get("Radio 5").has_value());
}
