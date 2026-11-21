// SPDX-License-Identifier: GPL-3.0-or-later
// radio module (engine/sdrpp/decoder_modules/radio): golden-tone tests. A synthetic IQ recording (support/iq_wav)
// is played by file_source, demodulated by the "Radio" instance and routed to the in-memory "Capture" sink
// (support/capture_sink) through the core setting stream.Radio.sink. The first 0.5 s of audio is skipped (filters,
// AGC and de-emphasis settle), then the dominant tone and its SNR (SINAD) are measured (support/goertzel.h).
// The engine is shared by all module tests (module_env.h).
#include "module_env.h"
#include "support/capture_sink.h"
#include "support/goertzel.h"
#include "support/iq_wav.h"
#include <core.h>
#include <zeesdr/settings/lint.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/settings/visible_when.h>
#include <zeesdr/telemetry/telemetry.h>
#include <zeesdr/view/vfo_registry.h>
#include <algorithm>
#include <fstream>
#include <iterator>
#include <numbers>
#include <optional>
#include <random>
#include <set>
#include <thread>

using namespace abitest;
using namespace std::chrono_literals;

namespace {

constexpr const char* kRadio = "Radio";
constexpr const char* kSinkKey = "stream.Radio.sink";
constexpr uint32_t kIqRate = 250000;
constexpr double kCarrierOffset = 20000;  // carrier 20 kHz above the recording's centre; the VFO is tuned there
constexpr double kSkipSeconds = 0.5;
constexpr double kMeasureSeconds = 1.0;

// Start-up state: an earlier run left a radio config (NFM selected, power squelch on at -50 dB, 10 kHz) and a
// wrong-typed value the module must survive.
struct RadioEnv {
    static inline std::string modeAtStartup, bandwidthAtStartup, squelchEnabledAtStartup, squelchLevelAtStartup;
};

const bool g_preInit = moduletest::onPreInit([](const fs::path& configDir) {
    SetEnvironmentVariableA("ZEESDR_RADIO_TEST_HOOKS", "1");  // the radio's Debug-build "_test" method
    nlohmann::json cfg;
    cfg["Radio"]["selectedDemodId"] = 0;  // upstream id 0 = NFM
    cfg["Radio"]["FM"] = {{"bandwidth", 10000.0},  {"snapInterval", 2500.0},  {"squelchMode", "power"},
                          {"squelchLevel", -50.0}, {"squelchEnabled", true}};
    cfg["Radio"]["AM"] = {{"agcAttack", "fast"}};  // wrong type: ignored, default used
    std::ofstream f(configDir / "radio_config.json", std::ios::binary);
    f << cfg.dump();
});

const bool g_postInit = moduletest::onPostInit([] {
    RadioEnv::modeAtStartup = moduletest::value(kRadio, "mode");
    RadioEnv::bandwidthAtStartup = moduletest::value(kRadio, "bandwidth");
    RadioEnv::squelchEnabledAtStartup = moduletest::value(kRadio, "squelchEnabled");
    RadioEnv::squelchLevelAtStartup = moduletest::value(kRadio, "squelchLevel");
    zeesdr::test::registerCaptureSink();
});

std::string js(const std::string& s) { return nlohmann::json(s).dump(); }

zse_status setRadio(const char* key, const std::string& json) { return zse_set_value(kRadio, key, json.c_str()); }
zse_status setCore(const char* key, const std::string& json) { return zse_set_value("core", key, json.c_str()); }

struct StopOnExit {
    ~StopOnExit() { zse_stop(); }
};

nlohmann::json readJsonFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return nlohmann::json::parse(text, nullptr, false);
}

const zeesdr::SettingDescriptor* findDesc(const std::vector<zeesdr::SettingDescriptor>& descs, const std::string& key) {
    auto it = std::find_if(descs.begin(), descs.end(), [&](const auto& d) { return d.key == key; });
    return it == descs.end() ? nullptr : &*it;
}

// The engine-evaluated "visible" flag of a Radio setting in zse_get_schema (null if the key is missing).
nlohmann::json schemaVisible(const std::string& key) {
    nlohmann::json schema = fetchJson([](char* b, size_t c, size_t* n) { return zse_get_schema(kRadio, b, c, n); });
    for (const auto& s : schema["settings"])
        if (s["key"] == key) return s.value("visible", nlohmann::json());
    return nullptr;
}

// Evaluates a Radio descriptor's visibleWhen against the registry's current Radio values.
bool visible(const std::string& key) {
    auto descs = zeesdr::settings().descriptors(kRadio);
    const zeesdr::SettingDescriptor* d = findDesc(descs, key);
    EXPECT_NE(d, nullptr) << key;
    if (!d) return false;
    auto parsed = zeesdr::VisibleWhen::parse(d->visibleWhen);
    auto* vw = std::get_if<zeesdr::VisibleWhen>(&parsed);
    EXPECT_NE(vw, nullptr) << key << ": " << d->visibleWhen;
    if (!vw) return false;
    zeesdr::VisibleWhenContext ctx;
    ctx.lookup = [](std::string_view id) { return zeesdr::settings().get(kRadio, std::string(id)); };
    return vw->evaluate(ctx);
}

struct ToneResult {
    double dominantHz = 0;
    double snrDb = -400, sinadDb = -400;
    size_t frames = 0;  // stereo frames captured
};

// Plays `iq` (sample rate `rate`, centre 100 MHz) through file_source -> Radio -> Capture and measures the 1 kHz tone
// in the demodulated audio. The Radio VFO is put on the carrier by `tune`, called once the recording is open (its
// centre is then fixed); by default the VFO offset is set to kCarrierOffset.
ToneResult playAndMeasure(const std::string& tag, const std::vector<std::complex<float>>& iq, uint32_t rate = kIqRate,
                          const std::function<void()>& tune = {}) {
    ToneResult r;
    const fs::path wav = moduletest::root() / (tag + "_100000000Hz.wav");
    zeesdr::test::writeIqWav(wav, iq, rate, true);

    EXPECT_EQ(setCore(kSinkKey, js(zeesdr::test::kCaptureProvider)), ZSE_OK) << zse_last_error();
    EXPECT_EQ(setRadio("volume", "1.0"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(setCore("stream.Radio.muted", "false"), ZSE_OK) << zse_last_error();
    if (!tune) EXPECT_EQ(zse_vfo_set_offset(kRadio, kCarrierOffset), ZSE_OK) << zse_last_error();
    EXPECT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(zse_set_value("source.File", "float32", "true"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(zse_set_value("source.File", "path", js(u8(wav)).c_str()), ZSE_OK) << zse_last_error();
    if (tune) tune();

    zeesdr::test::takeCapturedAudio(kRadio);  // drop anything left from earlier playback
    EXPECT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    std::vector<float> audio;
    const size_t wanted = static_cast<size_t>((kSkipSeconds + kMeasureSeconds + 0.2) * zeesdr::test::kCaptureSampleRate) * 2;
    const auto deadline = std::chrono::steady_clock::now() + 30s;
    while (audio.size() < wanted && std::chrono::steady_clock::now() < deadline) {
        std::vector<float> chunk = zeesdr::test::takeCapturedAudio(kRadio);
        audio.insert(audio.end(), chunk.begin(), chunk.end());
        std::this_thread::sleep_for(10ms);
    }
    EXPECT_EQ(zse_stop(), ZSE_OK) << zse_last_error();
    r.frames = audio.size() / 2;
    EXPECT_GE(audio.size(), wanted) << "not enough audio captured";

    const size_t skip = static_cast<size_t>(kSkipSeconds * zeesdr::test::kCaptureSampleRate);
    const size_t len = static_cast<size_t>(kMeasureSeconds * zeesdr::test::kCaptureSampleRate);
    if (r.frames < skip + len) return r;
    std::vector<float> mono(len);
    for (size_t i = 0; i < len; i++) mono[i] = 0.5f * (audio[2 * (skip + i)] + audio[2 * (skip + i) + 1]);
    r.dominantHz = zeesdr::test::dominantToneHz(mono, zeesdr::test::kCaptureSampleRate, 100, 10000);
    r.snrDb = zeesdr::test::snrDb(mono, zeesdr::test::kCaptureSampleRate, 1000);
    r.sinadDb = zeesdr::test::sinadDb(mono, zeesdr::test::kCaptureSampleRate, 1000);
    std::printf("[ measure  ] %s: dominant %.2f Hz, SNR %.1f dB, SINAD %.1f dB, tone %.1f dB\n", tag.c_str(),
                r.dominantHz, r.snrDb, r.sinadDb, zeesdr::test::tonePowerDb(mono, zeesdr::test::kCaptureSampleRate, 1000));
    return r;
}

// SNR > 30 dB as the brief asks. snrDb leaves the tone's harmonics out (they are distortion, not noise): with NFM
// at 5 kHz deviation in a 12.5 kHz channel the channel filter clips the outer FM sidebands, which shows up as
// harmonics (SINAD about 27.5 dB, SNR well above 30 dB). SINAD > 20 dB still catches a badly distorting demod.
void expectTone1k(const ToneResult& r) {
    EXPECT_NEAR(r.dominantHz, 1000.0, 10.0);
    EXPECT_GT(r.snrDb, 30.0);
    EXPECT_GT(r.sinadDb, 20.0);
}

void commonRadioSetup(const char* mode) {
    ASSERT_EQ(setRadio("mode", js(mode)), ZSE_OK) << zse_last_error();
    if (std::string(mode) != "CW" && std::string(mode) != "RAW") {
        ASSERT_EQ(setRadio("squelchEnabled", "false"), ZSE_OK) << zse_last_error();
    }
}

}  // namespace

TEST(Radio, WfmTone1k) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    commonRadioSetup("WFM");
    ASSERT_EQ(setRadio("bandwidth", "150000"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("stereo", "false"), ZSE_OK) << zse_last_error();
    expectTone1k(playAndMeasure("wfm", zeesdr::test::makeFmTone(kIqRate, 1000, 75000, 1.0, kCarrierOffset)));
}

// Click-to-tune on a recording: the WFM carrier is 200 kHz above the centre of a 1.024 MS/s file and the Radio VFO is
// put on it with zse_tune_vfo (WFM snaps to 100 kHz, so the carrier sits on the snap grid). The file source has a fixed
// centre, so the VFO moves inside the recording and nothing is retuned.
TEST(Radio, WfmOffCarrierViaTuneVfo) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    commonRadioSetup("WFM");
    ASSERT_EQ(setRadio("bandwidth", "150000"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("stereo", "false"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_vfo_set_offset(kRadio, 0), ZSE_OK) << zse_last_error();
    constexpr uint32_t rate = 1024000;
    constexpr double carrier = 200e3;
    double centerAtTune = 0, offsetAfterTune = 0;
    int lockedAtTune = 0;
    auto r = playAndMeasure("wfm_off", zeesdr::test::makeFmTone(rate, 1000, 75000, 1.0, carrier), rate, [&] {
        EXPECT_EQ(zse_get_center_frequency(&centerAtTune, &lockedAtTune), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_tune_vfo(kRadio, 100e6 + carrier), ZSE_OK) << zse_last_error();
        const std::optional<zeesdr::VfoState> st = zeesdr::vfos().get(kRadio);
        ASSERT_TRUE(st.has_value()) << "VFO " << kRadio << " is gone";
        offsetAfterTune = st->offsetHz;
    });
    EXPECT_EQ(centerAtTune, 100e6);
    EXPECT_EQ(lockedAtTune, 1);
    EXPECT_EQ(offsetAfterTune, carrier);
    expectTone1k(r);
}

TEST(Radio, NfmTone1k) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    commonRadioSetup("NFM");
    ASSERT_EQ(setRadio("bandwidth", "12500"), ZSE_OK) << zse_last_error();
    expectTone1k(playAndMeasure("nfm", zeesdr::test::makeFmTone(kIqRate, 1000, 5000, 1.0, kCarrierOffset)));
}

TEST(Radio, AmTone1k) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    commonRadioSetup("AM");
    ASSERT_EQ(setRadio("bandwidth", "10000"), ZSE_OK) << zse_last_error();
    expectTone1k(playAndMeasure("am", zeesdr::test::makeAmTone(kIqRate, 1000, 1.0, kCarrierOffset)));
}

TEST(Radio, UsbTone1k) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    commonRadioSetup("USB");
    ASSERT_EQ(setRadio("bandwidth", "2800"), ZSE_OK) << zse_last_error();
    // VFO offset = suppressed carrier (USB: the VFO's reference is its lower edge); the tone is 1 kHz above it
    expectTone1k(playAndMeasure("usb", zeesdr::test::makeUsbTone(kIqRate, 1000, 1.0, kCarrierOffset)));
}

TEST(Radio, ModeSwitchHidesSettings) {
    REQUIRE_ENGINE();
    ASSERT_EQ(setRadio("mode", js("WFM")), ZSE_OK) << zse_last_error();
    EXPECT_EQ(schemaVisible("deemphasis"), true);
    Recorder rec;  // after WFM is set: only the switch to USB below may flip deemphasis
    std::set<std::string> keysWfm;
    for (const auto& d : zeesdr::settings().descriptors(kRadio)) keysWfm.insert(d.key);
    EXPECT_TRUE(visible("deemphasis"));
    EXPECT_TRUE(visible("stereo"));

    ASSERT_EQ(setRadio("mode", js("USB")), ZSE_OK) << zse_last_error();
    EXPECT_EQ(moduletest::value(kRadio, "mode"), js("USB"));
    // The engine evaluates visibleWhen itself: the schema flag flips and the shell is told which keys flipped
    EXPECT_EQ(schemaVisible("deemphasis"), false);
    EXPECT_EQ(schemaVisible("agcAttack"), true);
    auto flip = rec.waitFor([](const Recorder::Event& e) {
        return e.type == ZSE_EVT_VISIBILITY_CHANGED && e.owner == kRadio && e.payload.contains("visible") &&
               e.payload["visible"].contains("deemphasis");
    });
    ASSERT_EQ(flip.type, ZSE_EVT_VISIBILITY_CHANGED) << "no VISIBILITY_CHANGED for Radio";
    EXPECT_EQ(flip.payload["visible"]["deemphasis"], false) << flip.payload.dump();
    EXPECT_EQ(flip.payload["visible"]["stereo"], false) << flip.payload.dump();
    EXPECT_EQ(flip.payload["visible"]["agcAttack"], true) << flip.payload.dump();
    EXPECT_FALSE(visible("deemphasis"));
    EXPECT_FALSE(visible("stereo"));
    EXPECT_FALSE(visible("rds"));
    EXPECT_FALSE(visible("cwTone"));
    EXPECT_TRUE(visible("agcAttack"));
    EXPECT_TRUE(visible("agcDecay"));

    // One stable schema for every mode (the union of all demodulator settings, gated by visibleWhen)
    std::set<std::string> keysUsb;
    for (const auto& d : zeesdr::settings().descriptors(kRadio)) keysUsb.insert(d.key);
    EXPECT_EQ(keysWfm, keysUsb);

    // Settings of another mode are rejected while hidden
    EXPECT_EQ(setRadio("stereo", "true"), ZSE_ERR_REJECTED);
    EXPECT_EQ(setRadio("deemphasis", js("75us")), ZSE_ERR_REJECTED);

    ASSERT_EQ(setRadio("mode", js("CW")), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(visible("cwTone"));
    EXPECT_FALSE(visible("squelchEnabled"));
}

TEST(Radio, SchemaLintClean) {
    REQUIRE_ENGINE();
    auto descs = zeesdr::settings().descriptors(kRadio);
    ASSERT_FALSE(descs.empty()) << "owner " << kRadio << " not registered";
    for (const auto& e : zeesdr::lintOwner(kRadio, descs)) ADD_FAILURE() << e.key << ": " << e.message;

    struct Expect {
        const char* key;
        zeesdr::SettingType type;
        zeesdr::Tier tier;
        const char* visibleWhen;  // nullptr = not checked
    };
    using T = zeesdr::SettingType;
    const zeesdr::Tier S = zeesdr::Tier::Simple, A = zeesdr::Tier::Advanced;
    const char* agc = "mode=='AM' || mode=='USB' || mode=='LSB' || mode=='DSB' || mode=='CW'";
    const Expect expected[] = {
        {"mode", T::Enum, S, ""},
        {"bandwidth", T::Frequency, S, nullptr},
        {"squelchEnabled", T::Bool, S, nullptr},
        {"squelchLevel", T::Float, S, nullptr},
        {"volume", T::Float, S, ""},
        {"snapInterval", T::Int, A, nullptr},
        {"deemphasis", T::Enum, A, "mode=='WFM' || mode=='NFM'"},
        {"stereo", T::Bool, A, "mode=='WFM'"},
        {"rds", T::Bool, A, "mode=='WFM'"},
        {"lowPass", T::Bool, A, nullptr},
        {"highPass", T::Bool, A, nullptr},
        {"noiseBlankerEnabled", T::Bool, A, nullptr},
        {"noiseBlankerLevel", T::Float, A, nullptr},
        {"agcAttack", T::Float, A, agc},
        {"agcDecay", T::Float, A, agc},
        {"cwTone", T::Int, A, "mode=='CW'"},
        // Reduce hiss & static (Phase 5b)
        {"noiseReduction", T::Enum, S, "mode=='WFM' || mode=='NFM' || mode=='AM' || mode=='DSB' || mode=='USB' || mode=='LSB'"},
        {"hissReduction", T::Float, A, nullptr},
        {"staticBlanker", T::Float, A, nullptr},
        {"trebleCutEnabled", T::Bool, A, nullptr},
        {"trebleCutHz", T::Float, A, nullptr},
        {"autoNotch", T::Bool, A, nullptr},
        {"hissCutDb", T::Float, A, nullptr},
        {"clicksPerSec", T::Int, A, nullptr},
        {"notchedHz", T::String, A, nullptr},
        // The rest of the upstream menu
        {"squelchMode", T::Enum, A, nullptr},
        {"ctcssTone", T::Enum, A, nullptr},
        {"ifNoiseReduction", T::Bool, A, nullptr},
        {"ifNoiseReductionPreset", T::Enum, A, nullptr},
        {"carrierAgc", T::Bool, A, nullptr},
        {"rdsIncremental", T::Bool, A, nullptr},
        {"rdsAdvanced", T::Bool, A, nullptr},
        {"rdsRegion", T::Enum, A, nullptr},
        // Read-only readouts (values arrive as telemetry)
        {"signalDbfs", T::Float, S, ""},
        {"snrDb", T::Float, S, ""},
        {"squelchOpen", T::Bool, S, nullptr},
        {"ctcssDetected", T::String, A, nullptr},
        {"rdsPI", T::String, A, "mode=='WFM' && rds"},
        {"rdsPS", T::String, A, "mode=='WFM' && rds"},
        {"rdsRT", T::String, A, "mode=='WFM' && rds"},
        {"rdsProgramType", T::String, A, "mode=='WFM' && rds && rdsAdvanced"},
        {"rdsCoverage", T::String, A, "mode=='WFM' && rds && rdsAdvanced"},
        {"rdsCallsign", T::String, A, "mode=='WFM' && rds && rdsAdvanced && rdsRegion=='na'"},
    };
    for (const auto& e : expected) {
        const zeesdr::SettingDescriptor* d = findDesc(descs, e.key);
        if (!d) {
            ADD_FAILURE() << "missing setting " << e.key;
            continue;
        }
        EXPECT_EQ(d->type, e.type) << e.key;
        EXPECT_EQ(d->tier, e.tier) << e.key;
        if (e.visibleWhen) EXPECT_EQ(d->visibleWhen, e.visibleWhen) << e.key;
    }
    EXPECT_EQ(descs.size(), std::size(expected));

    const zeesdr::SettingDescriptor* mode = findDesc(descs, "mode");
    ASSERT_NE(mode, nullptr);
    std::vector<std::string> modes;
    for (const auto& o : mode->options) modes.push_back(o.value);
    EXPECT_EQ(modes, (std::vector<std::string>{"WFM", "NFM", "AM", "DSB", "USB", "CW", "LSB", "RAW"}));

    const zeesdr::SettingDescriptor* deemp = findDesc(descs, "deemphasis");
    ASSERT_NE(deemp, nullptr);
    std::vector<std::string> deemps;
    for (const auto& o : deemp->options) deemps.push_back(o.value);
    EXPECT_EQ(deemps, (std::vector<std::string>{"none", "22us", "50us", "75us"}));
}

TEST(Radio, StreamSinkIsACoreSetting) {
    REQUIRE_ENGINE();
    auto descs = zeesdr::settings().descriptors("core");
    for (const auto& e : zeesdr::lintOwner("core", descs)) ADD_FAILURE() << e.key << ": " << e.message;
    const zeesdr::SettingDescriptor* sink = findDesc(descs, kSinkKey);
    ASSERT_NE(sink, nullptr);
    EXPECT_EQ(sink->type, zeesdr::SettingType::Enum);
    EXPECT_EQ(sink->tier, zeesdr::Tier::Simple);
    EXPECT_EQ(sink->help.shortText, "Where this audio goes: your speakers, or another program.");
    std::vector<std::string> opts;
    for (const auto& o : sink->options) opts.push_back(o.value);
    EXPECT_NE(std::find(opts.begin(), opts.end(), "None"), opts.end());
    EXPECT_NE(std::find(opts.begin(), opts.end(), zeesdr::test::kCaptureProvider), opts.end())
        << "options follow the registered sink providers";

    ASSERT_EQ(setCore(kSinkKey, js("None")), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setCore(kSinkKey, js(zeesdr::test::kCaptureProvider)), ZSE_OK) << zse_last_error();
    EXPECT_EQ(moduletest::value("core", kSinkKey), js(zeesdr::test::kCaptureProvider));
    EXPECT_EQ(setCore(kSinkKey, js("NoSuchSink")), ZSE_ERR_OUT_OF_RANGE);

    // Persisted in the core config like upstream (streams.<name>.sink)
    const fs::path cfg = moduletest::root() / "config" / "config.json";
    nlohmann::json j;
    for (int i = 0; i < 60; i++) {
        j = readJsonFile(cfg);
        if (j.is_object() && j["streams"]["Radio"].value("sink", "") == zeesdr::test::kCaptureProvider) break;
        std::this_thread::sleep_for(100ms);
    }
    EXPECT_EQ(j["streams"]["Radio"].value("sink", ""), zeesdr::test::kCaptureProvider) << j.dump();
}

TEST(Radio, SettingsLoadedFromConfigAtStartup) {
    REQUIRE_ENGINE();
    EXPECT_EQ(RadioEnv::modeAtStartup, js("NFM"));
    EXPECT_EQ(RadioEnv::bandwidthAtStartup, "10000");
    EXPECT_EQ(RadioEnv::squelchEnabledAtStartup, "true");
    EXPECT_EQ(RadioEnv::squelchLevelAtStartup, "-50.0");
    // The wrong-typed AM value was replaced by the default
    ASSERT_EQ(setRadio("mode", js("AM")), ZSE_OK) << zse_last_error();
    EXPECT_EQ(moduletest::value(kRadio, "agcAttack"), "50.0");
}

TEST(Radio, SettingsArePersistedPerMode) {
    REQUIRE_ENGINE();
    ASSERT_EQ(setRadio("mode", js("NFM")), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("squelchLevel", "-42.0"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("mode", js("AM")), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("squelchLevel", "-77.0"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("agcAttack", "120.0"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("mode", js("NFM")), ZSE_OK) << zse_last_error();
    EXPECT_EQ(moduletest::value(kRadio, "squelchLevel"), "-42.0") << "each mode keeps its own values, as upstream";

    // The module's config is autosaved about once a second; until then the file may still hold the seeded values
    // (including the wrong-typed one), so read numbers defensively.
    auto num = [](const nlohmann::json& j, const char* demod, const char* key) {
        const nlohmann::json* p = &j;
        for (const char* k : {"Radio", demod, key}) {
            if (!k) continue;
            if (!p->is_object() || !p->contains(k)) return double(NAN);
            p = &(*p)[k];
        }
        return p->is_number() ? p->get<double>() : double(NAN);
    };
    const fs::path cfg = moduletest::root() / "config" / "radio_config.json";
    nlohmann::json j;
    for (int i = 0; i < 60; i++) {
        j = readJsonFile(cfg);
        if (num(j, "AM", "agcAttack") == 120.0 && num(j, nullptr, "selectedDemodId") == 0) break;
        std::this_thread::sleep_for(100ms);
    }
    EXPECT_EQ(num(j, "AM", "agcAttack"), 120.0) << j.dump();
    EXPECT_EQ(num(j, "AM", "squelchLevel"), -77.0) << j.dump();
    EXPECT_EQ(num(j, "FM", "squelchLevel"), -42.0) << j.dump();
    EXPECT_EQ(num(j, nullptr, "selectedDemodId"), 0) << j.dump();
}

TEST(Radio, BandwidthFollowsModeLimitsAndVfo) {
    REQUIRE_ENGINE();
    ASSERT_EQ(setRadio("mode", js("WFM")), ZSE_OK) << zse_last_error();
    EXPECT_EQ(setRadio("bandwidth", "5000"), ZSE_ERR_REJECTED) << "below WFM's 50 kHz minimum";
    ASSERT_EQ(setRadio("bandwidth", "180000"), ZSE_OK) << zse_last_error();
    auto vfo = zeesdr::vfos().get(kRadio);
    ASSERT_TRUE(vfo.has_value());
    EXPECT_EQ(vfo->bandwidthHz, 180000);
    EXPECT_EQ(vfo->reference, zeesdr::VfoRef::Center);

    // Dragging the VFO edge in the UI changes the radio's bandwidth
    ASSERT_EQ(zse_vfo_set_bandwidth(kRadio, 120000), ZSE_OK) << zse_last_error();
    EXPECT_EQ(moduletest::value(kRadio, "bandwidth"), "120000");

    ASSERT_EQ(setRadio("mode", js("USB")), ZSE_OK) << zse_last_error();
    vfo = zeesdr::vfos().get(kRadio);
    ASSERT_TRUE(vfo.has_value());
    EXPECT_EQ(vfo->reference, zeesdr::VfoRef::Lower);
    ASSERT_EQ(setRadio("mode", js("LSB")), ZSE_OK) << zse_last_error();
    EXPECT_EQ(zeesdr::vfos().get(kRadio)->reference, zeesdr::VfoRef::Upper);

    ASSERT_EQ(setRadio("mode", js("RAW")), ZSE_OK) << zse_last_error();
    EXPECT_FALSE(visible("bandwidth"));
    EXPECT_EQ(setRadio("bandwidth", "48000"), ZSE_ERR_REJECTED) << "RAW's bandwidth is fixed";
}

TEST(Radio, VolumeMirrorsStreamVolume) {
    REQUIRE_ENGINE();
    ASSERT_EQ(setRadio("volume", "0.25"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(moduletest::value("core", "stream.Radio.volume"), "0.25");
    ASSERT_EQ(setCore("stream.Radio.volume", "0.75"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(moduletest::value(kRadio, "volume"), "0.75");
    ASSERT_EQ(setRadio("volume", "1.0"), ZSE_OK) << zse_last_error();
}

// A stream's saved config (streams.<name>) with wrong types or an absurd volume must not take the engine down when
// the stream registers (SinkManager::loadStreamConfig): wrong types fall back, the volume is clamped to [0, 1].
TEST(Radio, StreamConfigWithWrongTypesIsRepaired) {
    REQUIRE_ENGINE();
    core::configManager.acquire();
    core::configManager.conf["streams"]["Vol A"] = {{"sink", 5}, {"volume", 30}, {"muted", "yes"}};
    core::configManager.conf["streams"]["Vol B"] = {{"sink", "None"}, {"volume", 1e30}, {"muted", true}};
    core::configManager.conf["streams"]["Vol C"] = {{"volume", -2.0}};
    core::configManager.release(true);
    auto num = [](const std::string& stream, const char* field) {
        return nlohmann::json::parse(moduletest::value("core", ("stream." + stream + "." + field).c_str()), nullptr, false);
    };
    for (const char* name : {"Vol A", "Vol B", "Vol C"}) ASSERT_EQ(zse_create_instance("radio", name), ZSE_OK) << zse_last_error();
    EXPECT_EQ(num("Vol A", "volume"), 1.0);
    EXPECT_EQ(num("Vol A", "muted"), false);
    EXPECT_TRUE(num("Vol A", "sink").is_string());
    EXPECT_EQ(num("Vol B", "volume"), 1.0);
    EXPECT_EQ(num("Vol B", "muted"), true);
    EXPECT_EQ(num("Vol B", "sink"), "None");
    EXPECT_EQ(num("Vol C", "volume"), 0.0);
    // A radio's own volume setting stays within the stream range too
    EXPECT_EQ(nlohmann::json::parse(moduletest::value("Vol A", "volume"), nullptr, false), 1.0);
    for (const char* name : {"Vol A", "Vol B", "Vol C"}) EXPECT_EQ(zse_delete_instance(name), ZSE_OK) << zse_last_error();
}

// An instance name that is not UTF-8 is refused before it reaches the module, the registry or config.json.
TEST(Radio, NonUtf8InstanceNameIsRejected) {
    REQUIRE_ENGINE();
    EXPECT_EQ(zse_create_instance("radio", "R\xFF\xFE"), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_create_instance("radio\xFF", "R"), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_delete_instance("R\xFF\xFE"), ZSE_ERR_INVALID_ARG);
    // config.json is still valid JSON after the next save
    ASSERT_EQ(zse_create_instance("radio", "Utf8 Check"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_delete_instance("Utf8 Check"), ZSE_OK) << zse_last_error();
    const fs::path cfg = moduletest::root() / "config" / "config.json";
    nlohmann::json j;
    for (int i = 0; i < 60; i++) {
        j = readJsonFile(cfg);
        if (j.is_object() && j["moduleInstances"].is_object() && !j["moduleInstances"].contains("Utf8 Check")) break;
        std::this_thread::sleep_for(100ms);
    }
    ASSERT_TRUE(j.is_object());
    EXPECT_FALSE(j["moduleInstances"].contains("Utf8 Check"));
}

// ---- Radio telemetry (squelch, CTCSS, RDS readouts; signal meter from the engine) ----------------------------------

namespace {

constexpr auto kTelemetryWait = 10s;  // DSP-timing based: generous deadlines

// Plays `iq` (looped by file_source, centre 100 MHz) through the Radio into the Capture sink until zse_stop. The Radio
// owner's telemetry is cleared first, so every readout is emitted afresh (Telemetry dedupes values equal to the last
// one, and earlier tests in the same process leave values behind). `tune` runs once the recording is open; by default
// the VFO offset is kCarrierOffset.
void startPlayback(const std::string& tag, const std::vector<std::complex<float>>& iq, uint32_t rate = kIqRate,
                   const std::function<void()>& tune = {}) {
    const fs::path wav = moduletest::root() / (tag + "_100000000Hz.wav");
    zeesdr::test::writeIqWav(wav, iq, rate, true);
    EXPECT_EQ(setCore(kSinkKey, js(zeesdr::test::kCaptureProvider)), ZSE_OK) << zse_last_error();
    if (!tune) EXPECT_EQ(zse_vfo_set_offset(kRadio, kCarrierOffset), ZSE_OK) << zse_last_error();
    EXPECT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(zse_set_value("source.File", "float32", "true"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(zse_set_value("source.File", "path", js(u8(wav)).c_str()), ZSE_OK) << zse_last_error();
    if (tune) tune();
    zeesdr::telemetry().clearOwner(kRadio);
    zeesdr::test::takeCapturedAudio(kRadio);
    EXPECT_EQ(zse_start(), ZSE_OK) << zse_last_error();
}

// The value of the first TELEMETRY event for Radio `key` matching pred, among the events recorded from index `from` on
// (nullopt after the deadline).
std::optional<nlohmann::json> waitTelemetry(Recorder& rec, const std::string& key,
                                            const std::function<bool(const nlohmann::json&)>& pred, size_t from = 0) {
    const auto deadline = std::chrono::steady_clock::now() + kTelemetryWait;
    do {
        auto evs = rec.snapshot();
        for (size_t i = from; i < evs.size(); i++) {
            const auto& e = evs[i];
            if (e.type != ZSE_EVT_TELEMETRY || e.owner != kRadio || e.payload.value("key", std::string()) != key) continue;
            if (pred(e.payload["value"])) return e.payload["value"];
        }
        std::this_thread::sleep_for(20ms);
    } while (std::chrono::steady_clock::now() < deadline);
    return std::nullopt;
}

nlohmann::json radioTelemetrySnapshot() {
    return fetchJson([](char* b, size_t c, size_t* n) { return zse_get_telemetry(kRadio, b, c, n); });
}

// Stops playback and puts the NFM squelch settings back (power squelch at -100 dB, 67 Hz tone, off), also when an
// assertion ends the test early. Declare it after setting the mode to NFM.
struct RestoreNfmSquelch {
    ~RestoreNfmSquelch() {
        zse_stop();
        EXPECT_EQ(setRadio("squelchMode", js("power")), ZSE_OK) << zse_last_error();
        EXPECT_EQ(setRadio("squelchLevel", "-100.0"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(setRadio("ctcssTone", js("67.0")), ZSE_OK) << zse_last_error();
        EXPECT_EQ(setRadio("squelchEnabled", "false"), ZSE_OK) << zse_last_error();
    }
};

// NFM carrier at kCarrierOffset with a 1 kHz tone and a 100 Hz CTCSS tone.
std::vector<std::complex<float>> nfmWithCtcss100() {
    return zeesdr::test::makeFmMultiTone(kIqRate, {{1000.0, 0.85}, {100.0, 0.15}}, 5000, 1.0, kCarrierOffset);
}

}  // namespace

TEST(Radio, TelemetrySignalAndSnr) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    commonRadioSetup("WFM");
    ASSERT_EQ(setRadio("bandwidth", "150000"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("stereo", "false"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_vfo_set_offset(kRadio, 0), ZSE_OK) << zse_last_error();
    // As WfmOffCarrierViaTuneVfo: carrier 200 kHz above the centre of a 1.024 MS/s file, so the spectrum around the
    // VFO is empty and the meter's noise floor is the recording's
    constexpr uint32_t rate = 1024000;
    constexpr double carrier = 200e3;
    Recorder rec;
    startPlayback("tm_wfm", zeesdr::test::makeFmTone(rate, 1000, 75000, 1.0, carrier), rate,
                  [&] { EXPECT_EQ(zse_tune_vfo(kRadio, 100e6 + carrier), ZSE_OK) << zse_last_error(); });
    auto sig = waitTelemetry(rec, "signalDbfs", [](const nlohmann::json& v) { return v.is_number(); });
    ASSERT_TRUE(sig.has_value()) << "no signalDbfs telemetry for Radio";
    auto snr = waitTelemetry(rec, "snrDb", [](const nlohmann::json& v) { return v.is_number() && v.get<double>() > 20; });
    EXPECT_TRUE(snr.has_value()) << "no snrDb > 20 dB; snapshot " << radioTelemetrySnapshot().dump();
}

TEST(Radio, SquelchOpenTracksLevel) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    commonRadioSetup("NFM");
    RestoreNfmSquelch restore;
    ASSERT_EQ(setRadio("bandwidth", "12500"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("squelchEnabled", "true"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("squelchMode", js("power")), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("squelchLevel", "-100.0"), ZSE_OK) << zse_last_error();
    Recorder rec;
    startPlayback("tm_sq", zeesdr::test::makeFmTone(kIqRate, 1000, 5000, 1.0, kCarrierOffset));
    auto open = waitTelemetry(rec, "squelchOpen", [](const nlohmann::json& v) { return v == true; });
    ASSERT_TRUE(open.has_value()) << "squelch did not open at -100 dB; snapshot " << radioTelemetrySnapshot().dump();

    // The carrier is about -3 dB: a 0 dB level shuts the squelch
    const size_t from = rec.snapshot().size();
    ASSERT_EQ(setRadio("squelchLevel", "0.0"), ZSE_OK) << zse_last_error();
    auto closed = waitTelemetry(rec, "squelchOpen", [](const nlohmann::json& v) { return v == false; }, from);
    EXPECT_TRUE(closed.has_value()) << "squelch did not close at 0 dB; snapshot " << radioTelemetrySnapshot().dump();
}

// The readout is named ctcssDetected: "ctcssTone" is already the (required tone) setting of the same owner.
TEST(Radio, CtcssToneDetected) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    commonRadioSetup("NFM");
    RestoreNfmSquelch restore;
    ASSERT_EQ(setRadio("bandwidth", "12500"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("squelchEnabled", "true"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("squelchMode", js("ctcss_decode")), ZSE_OK) << zse_last_error();
    Recorder rec;
    startPlayback("tm_ctcss", nfmWithCtcss100());
    auto tone = waitTelemetry(rec, "ctcssDetected", [](const nlohmann::json& v) { return v == "100.0"; });
    EXPECT_TRUE(tone.has_value()) << "no 100.0 Hz CTCSS tone detected; snapshot " << radioTelemetrySnapshot().dump();
}

// CTCSS mute: the squelch lamp follows what the CTCSS squelch does to the audio (open only with the required tone).
TEST(Radio, CtcssMuteSquelchFollowsRequiredTone) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    commonRadioSetup("NFM");
    RestoreNfmSquelch restore;
    ASSERT_EQ(setRadio("bandwidth", "12500"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("squelchEnabled", "true"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("squelchMode", js("ctcss_mute")), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("ctcssTone", js("100.0")), ZSE_OK) << zse_last_error();
    Recorder rec;
    startPlayback("tm_ctcss_mute", nfmWithCtcss100());
    auto open = waitTelemetry(rec, "squelchOpen", [](const nlohmann::json& v) { return v == true; });
    ASSERT_TRUE(open.has_value()) << "required 100.0 Hz: squelch did not open; snapshot "
                                  << radioTelemetrySnapshot().dump();

    const size_t from = rec.snapshot().size();
    ASSERT_EQ(setRadio("ctcssTone", js("88.5")), ZSE_OK) << zse_last_error();
    auto closed = waitTelemetry(rec, "squelchOpen", [](const nlohmann::json& v) { return v == false; }, from);
    ASSERT_TRUE(closed.has_value()) << "required 88.5 Hz: squelch did not close; snapshot "
                                    << radioTelemetrySnapshot().dump();
    std::this_thread::sleep_for(500ms);  // and it stays closed while the 100 Hz tone keeps coming
    EXPECT_EQ(radioTelemetrySnapshot().value("squelchOpen", nlohmann::json()), false) << radioTelemetrySnapshot().dump();
}

// Review focus 5 for the radio's readouts: after Stop nothing stays on screen (the engine clears the VFO owner before
// SOURCE_STOPPED, and the radio's DSP thread cannot republish afterwards).
TEST(Radio, StopClearsRadioTelemetry) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    commonRadioSetup("NFM");
    ASSERT_EQ(setRadio("bandwidth", "12500"), ZSE_OK) << zse_last_error();
    Recorder rec;
    startPlayback("tm_stop", zeesdr::test::makeFmTone(kIqRate, 1000, 5000, 1.0, kCarrierOffset));
    auto open = waitTelemetry(rec, "squelchOpen", [](const nlohmann::json& v) { return v == true; });
    ASSERT_TRUE(open.has_value()) << "no squelchOpen telemetry; snapshot " << radioTelemetrySnapshot().dump();
    ASSERT_EQ(zse_stop(), ZSE_OK) << zse_last_error();
    EXPECT_EQ(radioTelemetrySnapshot(), nlohmann::json::object());
    std::this_thread::sleep_for(300ms);
    EXPECT_EQ(radioTelemetrySnapshot(), nlohmann::json::object()) << "a readout was republished after the stop";
}

TEST(Radio, RdsKeysAbsentWithoutRds) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    commonRadioSetup("WFM");
    ASSERT_EQ(setRadio("bandwidth", "150000"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("rds", "false"), ZSE_OK) << zse_last_error();
    Recorder rec;
    startPlayback("tm_nords", zeesdr::test::makeFmTone(kIqRate, 1000, 75000, 1.0, kCarrierOffset));
    // The radio's telemetry tick is running (squelch off: always open) ...
    auto open = waitTelemetry(rec, "squelchOpen", [](const nlohmann::json& v) { return v == true; });
    ASSERT_TRUE(open.has_value()) << "no squelchOpen telemetry; snapshot " << radioTelemetrySnapshot().dump();
    std::this_thread::sleep_for(500ms);  // ... for several ticks
    nlohmann::json snap = radioTelemetrySnapshot();
    EXPECT_EQ(snap.value("squelchOpen", nlohmann::json()), true) << snap.dump();
    for (const char* key : {"rdsPI", "rdsPS", "rdsRT", "rdsProgramType", "rdsCoverage", "rdsCallsign", "ctcssDetected"})
        EXPECT_FALSE(snap.contains(key)) << snap.dump();
}

// Review I1: a retune clears the station name, also the first retune of a freshly created radio whose VFO has not
// changed before (the tick's offset is seeded at creation), through the tick -> RetuneWatch -> onRetune wiring. The
// name is injected with the Debug-build hook (there is no RDS recording); a Release build skips.
TEST(Radio, RetuneClearsRdsName) {
    REQUIRE_ENGINE();
    constexpr const char* kProbe = "RdsProbe";
    StopOnExit stop;
    struct DeleteProbe {
        ~DeleteProbe() { zse_delete_instance("RdsProbe"); }
    } del;
    ASSERT_EQ(zse_create_instance("radio", kProbe), ZSE_OK) << zse_last_error();
    ASSERT_EQ(moduletest::value(kProbe, "mode"), "\"WFM\"") << "a new radio starts in WFM (no VFO change before the retune)";
    ASSERT_EQ(zse_set_value(kProbe, "rds", "true"), ZSE_OK) << zse_last_error();
    startPlayback("tm_rds", zeesdr::test::makeFmTone(kIqRate, 1000, 75000, 1.0, kCarrierOffset));
    char out[64];
    size_t n = 0;
    const zse_status hs = zse_call(kProbe, "_test", R"({"rdsInject":{"pi":49665,"ps":"TESTNAME"}})", out, sizeof out, &n);
    if (hs == ZSE_ERR_NOT_FOUND) GTEST_SKIP() << "no radio test hook in this build";
    ASSERT_EQ(hs, ZSE_OK) << zse_last_error();
    auto probeTel = [&] { return fetchJson([&](char* b, size_t c, size_t* nn) { return zse_get_telemetry(kProbe, b, c, nn); }); };
    auto ps = [&] {
        auto t = probeTel();
        return t.contains("rdsPS") && t["rdsPS"].is_string() ? t["rdsPS"].get<std::string>() : std::string();
    };
    auto waitFor = [&](const std::function<bool()>& pred, std::chrono::milliseconds timeout) {
        const auto end = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < end) {
            if (pred()) return true;
            std::this_thread::sleep_for(20ms);
        }
        return pred();
    };
    ASSERT_TRUE(waitFor([&] { return ps() == "TESTNAME"; }, 3s)) << "telemetry " << probeTel().dump();
    std::this_thread::sleep_for(400ms);
    ASSERT_EQ(ps(), "TESTNAME") << "the name was cleared without a retune";
    const auto t0 = std::chrono::steady_clock::now();
    ASSERT_EQ(zse_tune_vfo(kProbe, 100e6 + 60000), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(waitFor([&] { return !probeTel().contains("rdsPS") || probeTel()["rdsPS"].is_null(); }, 2s))
        << "the old station name outlived the retune: " << probeTel().dump();
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 1s) << "two telemetry ticks (about 200 ms) should be enough";
    EXPECT_FALSE(probeTel().contains("rdsPI")) << probeTel().dump();
}

TEST(Radio, TelemetryDescriptorsLintClean) {
    REQUIRE_ENGINE();
    auto descs = zeesdr::settings().descriptors(kRadio);
    for (const auto& e : zeesdr::lintOwner(kRadio, descs)) ADD_FAILURE() << e.key << ": " << e.message;
    nlohmann::json schema = fetchJson([](char* b, size_t c, size_t* n) { return zse_get_schema(kRadio, b, c, n); });
    std::set<std::string> readOnly;
    for (const auto& s : schema["settings"]) {
        if (s.value("readOnly", false)) {
            readOnly.insert(s.value("key", std::string()));
            const std::string g = s.value("group", std::string());
            EXPECT_TRUE(g == "Signal" || g == "Reduce hiss & static") << s.dump();
            EXPECT_TRUE(s["value"].is_null()) << "a readout's value travels as telemetry: " << s.dump();
        }
    }
    EXPECT_EQ(readOnly, (std::set<std::string>{"signalDbfs", "snrDb", "squelchOpen", "ctcssDetected", "rdsPI", "rdsPS",
                                                "rdsRT", "rdsProgramType", "rdsCoverage", "rdsCallsign", "hissCutDb", "clicksPerSec", "notchedHz"}))
        << schema.dump();
    const zeesdr::SettingDescriptor* sig = findDesc(descs, "signalDbfs");
    ASSERT_NE(sig, nullptr);
    EXPECT_TRUE(sig->readOnly);
    EXPECT_EQ(sig->unit, "dBFS");
    const zeesdr::SettingDescriptor* ctcss = findDesc(descs, "ctcssDetected");
    ASSERT_NE(ctcss, nullptr);
    EXPECT_NE(ctcss->visibleWhen.find("squelchMode=='ctcss_decode'"), std::string::npos) << ctcss->visibleWhen;
    // Rejected as a setting: the engine owns signalDbfs, the radio its other readouts
    EXPECT_EQ(setRadio("squelchOpen", "true"), ZSE_ERR_REJECTED);
}

// The merged agcAttack/agcDecay descriptor carries one default; the help names each mode's own.
TEST(Radio, AgcHelpNamesCwDefault) {
    REQUIRE_ENGINE();
    auto descs = zeesdr::settings().descriptors(kRadio);
    for (const char* key : {"agcAttack", "agcDecay"}) {
        const zeesdr::SettingDescriptor* d = findDesc(descs, key);
        ASSERT_NE(d, nullptr) << key;
        EXPECT_NE(d->help.detail.find("CW"), std::string::npos) << key << ": " << d->help.detail;
        EXPECT_NE(d->help.detail.find("100"), std::string::npos) << key << ": " << d->help.detail;
    }
    const zeesdr::SettingDescriptor* adv = findDesc(descs, "rdsAdvanced");
    ASSERT_NE(adv, nullptr);
    EXPECT_NE(adv->help.detail.find("strong"), std::string::npos) << adv->help.detail;
}

// Crash fix (Release self-test): RDS turned on right after the WFM demodulator was rebuilt (a preset) crashed in the
// RDS clock recovery. Rebuild WFM and toggle RDS many times while a recording plays; the radio keeps playing.
TEST(Radio, RdsToggledRepeatedlyOnAFreshWfmNoCrash) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    const fs::path wav = moduletest::root() / "rds_toggle_100000000Hz.wav";
    zeesdr::test::writeIqWav(wav, zeesdr::test::makeFmTone(kIqRate, 1000, 75000, 2.0, kCarrierOffset), kIqRate, true);
    ASSERT_EQ(setCore(kSinkKey, js(zeesdr::test::kCaptureProvider)), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_vfo_set_offset(kRadio, kCarrierOffset), ZSE_OK);
    ASSERT_EQ(zse_select_source("File"), ZSE_OK);
    ASSERT_EQ(zse_set_value("source.File", "float32", "true"), ZSE_OK);
    ASSERT_EQ(zse_set_value("source.File", "path", js(u8(wav)).c_str()), ZSE_OK);
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    for (int round = 0; round < 15; round++) {
        ASSERT_EQ(setRadio("mode", js("NFM")), ZSE_OK) << zse_last_error();
        ASSERT_EQ(setRadio("mode", js("WFM")), ZSE_OK) << zse_last_error();  // a freshly built WFM demodulator
        for (int t = 0; t < 4; t++) {
            ASSERT_EQ(setRadio("rds", t % 2 == 0 ? "true" : "false"), ZSE_OK) << zse_last_error();
            std::this_thread::sleep_for(std::chrono::milliseconds(20 + 10 * t));
        }
    }
    ASSERT_EQ(setRadio("rds", "false"), ZSE_OK);
    zeesdr::test::takeCapturedAudio(kRadio);
    std::this_thread::sleep_for(300ms);
    EXPECT_FALSE(zeesdr::test::takeCapturedAudio(kRadio).empty()) << "the radio still plays";
}

// ---- Reduce hiss & static (docs/superpowers/noise-reduction.md) -----------------------------------------------------------

namespace {
nlohmann::json radioValue(const char* key) { return nlohmann::json::parse(moduletest::value(kRadio, key)); }
}  // namespace

TEST(Radio, NoiseReductionCustomPickedDirectlyStartsFromRealValues) {
    REQUIRE_ENGINE();
    for (const char* mode : { "NFM", "WFM", "AM", "USB" }) {
        ASSERT_EQ(setRadio("mode", js(mode)), ZSE_OK) << zse_last_error();
        ASSERT_EQ(setRadio("noiseReduction", js("off")), ZSE_OK) << zse_last_error();
        // The all-zero state a fresh install is in (edits while Off never change the level)
        ASSERT_EQ(setRadio("hissReduction", "0"), ZSE_OK);
        ASSERT_EQ(setRadio("staticBlanker", "0"), ZSE_OK);
        ASSERT_EQ(setRadio("trebleCutEnabled", "false"), ZSE_OK);
        ASSERT_EQ(setRadio("noiseReduction", js("custom")), ZSE_OK) << zse_last_error();
        EXPECT_EQ(radioValue("noiseReduction"), "custom") << mode;
        // Custom with no slider touched must already do something (it starts from the Medium settings)
        EXPECT_GT(radioValue("hissReduction").get<double>(), 0) << mode;
        EXPECT_GT(radioValue("staticBlanker").get<double>(), 0) << mode;
        EXPECT_TRUE(visible("hissReduction")) << mode << ": the controls show at once";
        // Custom reached from a named level keeps that level's values
        ASSERT_EQ(setRadio("noiseReduction", js("strong")), ZSE_OK);
        const auto strongHiss = radioValue("hissReduction");
        ASSERT_EQ(setRadio("noiseReduction", js("custom")), ZSE_OK);
        EXPECT_EQ(radioValue("hissReduction"), strongHiss) << mode;
        ASSERT_EQ(setRadio("noiseReduction", js("off")), ZSE_OK);
    }
}

TEST(Radio, NoiseReductionLevelsApplyPersistAndFollowTheMode) {
    REQUIRE_ENGINE();
    ASSERT_EQ(setRadio("mode", js("NFM")), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("noiseReduction", js("off")), ZSE_OK) << zse_last_error();
    EXPECT_FALSE(visible("hissReduction")) << "the advanced controls wait until a level is chosen";
    EXPECT_TRUE(visible("noiseReduction"));
    EXPECT_EQ(setRadio("hissReduction", "40"), ZSE_OK) << "kept for Custom, with no effect while Off";
    EXPECT_EQ(radioValue("noiseReduction"), "off");

    // A level writes its values for the mode into the advanced controls
    ASSERT_EQ(setRadio("noiseReduction", js("medium")), ZSE_OK) << zse_last_error();
    EXPECT_EQ(radioValue("hissReduction"), 50);
    EXPECT_EQ(radioValue("staticBlanker"), 40);
    EXPECT_EQ(radioValue("trebleCutEnabled"), true);
    EXPECT_EQ(radioValue("trebleCutHz"), 4500);
    EXPECT_EQ(radioValue("autoNotch"), false);
    EXPECT_TRUE(visible("hissReduction"));
    EXPECT_TRUE(visible("trebleCutHz"));
    EXPECT_FALSE(visible("autoNotch")) << "whistle removal is for AM and voice modes";
    EXPECT_EQ(setRadio("autoNotch", "true"), ZSE_ERR_REJECTED);

    // Editing an advanced control makes the level Custom, so the label never says Medium for something else
    ASSERT_EQ(setRadio("hissReduction", "10"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(radioValue("noiseReduction"), "custom");
    EXPECT_EQ(radioValue("hissReduction"), 10);
    ASSERT_EQ(setRadio("trebleCutEnabled", "false"), ZSE_OK) << zse_last_error();
    EXPECT_FALSE(visible("trebleCutHz"));

    // Each mode has its own: AM starts Off, and Strong there includes the whistle remover
    ASSERT_EQ(setRadio("mode", js("AM")), ZSE_OK) << zse_last_error();
    EXPECT_EQ(radioValue("noiseReduction"), "off");
    ASSERT_EQ(setRadio("noiseReduction", js("strong")), ZSE_OK) << zse_last_error();
    EXPECT_EQ(radioValue("hissReduction"), 70);
    EXPECT_EQ(radioValue("autoNotch"), true);
    EXPECT_TRUE(visible("autoNotch"));
    ASSERT_EQ(setRadio("mode", js("NFM")), ZSE_OK) << zse_last_error();
    EXPECT_EQ(radioValue("noiseReduction"), "custom");
    EXPECT_EQ(radioValue("hissReduction"), 10) << "the mode remembers its own custom values";

    // Not in CW or RAW: a steady tone is what you want there
    ASSERT_EQ(setRadio("mode", js("CW")), ZSE_OK) << zse_last_error();
    EXPECT_FALSE(visible("noiseReduction"));
    EXPECT_EQ(setRadio("noiseReduction", js("light")), ZSE_ERR_REJECTED);
    ASSERT_EQ(setRadio("mode", js("RAW")), ZSE_OK) << zse_last_error();
    EXPECT_EQ(setRadio("noiseReduction", js("light")), ZSE_ERR_REJECTED);
    ASSERT_EQ(setRadio("mode", js("NFM")), ZSE_OK) << zse_last_error();
    EXPECT_EQ(setRadio("noiseReduction", js("loud")), ZSE_ERR_OUT_OF_RANGE) << "unknown level";

    // Persisted per mode (the module's config is autosaved about once a second)
    const fs::path cfg = moduletest::root() / "config" / "radio_config.json";
    nlohmann::json j;
    for (int i = 0; i < 60; i++) {
        j = readJsonFile(cfg);
        if (j.is_object() && j.contains("Radio") && j["Radio"].contains("AM") && j["Radio"]["AM"].value("noiseReduction", "") == "strong" &&
            j["Radio"].contains("FM") && j["Radio"]["FM"].value("noiseReduction", "") == "custom") break;
        std::this_thread::sleep_for(100ms);
    }
    EXPECT_EQ(j["Radio"]["AM"].value("noiseReduction", ""), "strong") << j.dump();
    EXPECT_EQ(j["Radio"]["AM"].value("hissReduction", -1), 70) << j.dump();
    EXPECT_EQ(j["Radio"]["FM"].value("noiseReduction", ""), "custom") << j.dump();
    EXPECT_EQ(j["Radio"]["FM"].value("hissReduction", -1), 10) << j.dump();

    // Leave the radio as the other tests expect it
    ASSERT_EQ(setRadio("mode", js("AM")), ZSE_OK);
    ASSERT_EQ(setRadio("noiseReduction", js("off")), ZSE_OK);
    ASSERT_EQ(setRadio("mode", js("NFM")), ZSE_OK);
    ASSERT_EQ(setRadio("noiseReduction", js("off")), ZSE_OK);
}

namespace {
// Bursts of a 1 kHz tone (0.2 s on, 0.15 s off) as narrow FM, over a weak-signal noise floor.
std::vector<std::complex<float>> noisyBurstFm(double seconds, double noiseSigma) {
    const size_t n = static_cast<size_t>(seconds * kIqRate);
    std::vector<std::complex<float>> iq(n);
    std::mt19937 gen(5);
    std::normal_distribution<float> g(0.0f, static_cast<float>(noiseSigma));
    double phase = 0.0;
    for (size_t i = 0; i < n; i++) {
        const double t = static_cast<double>(i) / kIqRate;
        const bool on = std::fmod(t, 0.35) < 0.2;
        const double audio = on ? std::sin(2 * std::numbers::pi * 1000.0 * t) : 0.0;
        phase += 2 * std::numbers::pi * (kCarrierOffset + 3000.0 * audio) / kIqRate;
        iq[i] = std::complex<float>(0.5f * static_cast<float>(std::cos(phase)) + g(gen), 0.5f * static_cast<float>(std::sin(phase)) + g(gen));
    }
    return iq;
}

std::vector<float> captureMono(const std::string& tag, const std::vector<std::complex<float>>& iq, double seconds) {
    const fs::path wav = moduletest::root() / (tag + "_100000000Hz.wav");
    zeesdr::test::writeIqWav(wav, iq, kIqRate, true);
    EXPECT_EQ(setCore(kSinkKey, js(zeesdr::test::kCaptureProvider)), ZSE_OK) << zse_last_error();
    EXPECT_EQ(setRadio("volume", "1.0"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(setCore("stream.Radio.muted", "false"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(zse_vfo_set_offset(kRadio, kCarrierOffset), ZSE_OK) << zse_last_error();
    EXPECT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(zse_set_value("source.File", "float32", "true"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(zse_set_value("source.File", "path", js(u8(wav)).c_str()), ZSE_OK) << zse_last_error();
    zeesdr::test::takeCapturedAudio(kRadio);
    EXPECT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    std::vector<float> audio;
    const size_t wanted = static_cast<size_t>(seconds * zeesdr::test::kCaptureSampleRate) * 2;
    const auto deadline = std::chrono::steady_clock::now() + 30s;
    while (audio.size() < wanted && std::chrono::steady_clock::now() < deadline) {
        std::vector<float> chunk = zeesdr::test::takeCapturedAudio(kRadio);
        audio.insert(audio.end(), chunk.begin(), chunk.end());
        std::this_thread::sleep_for(10ms);
    }
    EXPECT_EQ(zse_stop(), ZSE_OK) << zse_last_error();
    std::vector<float> mono(audio.size() / 2);
    for (size_t i = 0; i < mono.size(); i++) mono[i] = 0.5f * (audio[2 * i] + audio[2 * i + 1]);
    return mono;
}

// Power of the hiss band (3 to 10 kHz, where the burst tone has nothing) in dB, summed over a comb of frequencies.
double hissBandDb(const std::vector<float>& mono) {
    double p = 0;
    for (double f = 3000; f <= 10000; f += 250) p += std::pow(10.0, zeesdr::test::tonePowerDb(mono, zeesdr::test::kCaptureSampleRate, f) / 10.0);
    return 10.0 * std::log10(p);
}
}  // namespace

TEST(Radio, NoiseReductionQuietsTheHissAndKeepsTheVoice) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    commonRadioSetup("NFM");
    ASSERT_EQ(setRadio("bandwidth", "12500"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("noiseReduction", js("off")), ZSE_OK) << zse_last_error();
    const std::vector<std::complex<float>> iq = noisyBurstFm(5.0, 0.12);
    const size_t skip = static_cast<size_t>(1.5 * zeesdr::test::kCaptureSampleRate), len = static_cast<size_t>(2.8 * zeesdr::test::kCaptureSampleRate);
    auto window = [&](const std::vector<float>& m) { return std::vector<float>(m.begin() + static_cast<std::ptrdiff_t>(skip), m.begin() + static_cast<std::ptrdiff_t>(skip + len)); };

    const std::vector<float> off = captureMono("nr_off", iq, 4.6);
    ASSERT_GE(off.size(), skip + len);
    ASSERT_EQ(setRadio("noiseReduction", js("light")), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("hissReduction", "60"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("staticBlanker", "50"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("trebleCutEnabled", "false"), ZSE_OK) << zse_last_error();
    const std::vector<float> on = captureMono("nr_on", iq, 4.6);
    ASSERT_GE(on.size(), skip + len);
    ASSERT_EQ(setRadio("noiseReduction", js("off")), ZSE_OK) << zse_last_error();

    const double hissOff = hissBandDb(window(off)), hissOn = hissBandDb(window(on));
    const double toneOff = zeesdr::test::tonePowerDb(window(off), zeesdr::test::kCaptureSampleRate, 1000);
    const double toneOn = zeesdr::test::tonePowerDb(window(on), zeesdr::test::kCaptureSampleRate, 1000);
    std::printf("[ measure  ] hiss band %.1f -> %.1f dB (%.1f dB quieter), 1 kHz tone %.1f -> %.1f dB\n", hissOff, hissOn, hissOff - hissOn, toneOff, toneOn);
    EXPECT_GT(hissOff - hissOn, 5.0) << "the hiss is turned down";
    EXPECT_GT(toneOn - toneOff, -3.0) << "the voice band is kept";
}

// Owner bug (beta.10): after picking FM broadcast from another preset no station was heard. Replays the settings the
// shell's PresetApplier sends (leftover reset, mode, bandwidth, step, de-emphasis, RDS, final reset) from every other
// mode with the leftovers a previous preset can leave (squelch, noise reduction, high-pass, blanker), then plays a WFM
// recording and expects the 1 kHz tone.
TEST(Radio, SwitchingToFmBroadcastFromAnyModeStillPlays) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    for (const char* from : {"AM", "NFM", "USB", "LSB", "DSB", "CW", "RAW", "WFM"}) {
        SCOPED_TRACE(from);
        ASSERT_EQ(setRadio("mode", js(from)), ZSE_OK) << zse_last_error();
        const std::string f = from;
        if (f != "CW" && f != "RAW") {
            setRadio("noiseReduction", js("strong"));
            setRadio("squelchEnabled", "true");
            setRadio("highPass", "true");
            setRadio("noiseBlankerEnabled", "true");
        }
        // the applier, in its order
        setRadio("squelchEnabled", "false");
        setRadio("noiseBlankerEnabled", "false");
        setRadio("highPass", "false");
        setRadio("noiseReduction", js("off"));
        ASSERT_EQ(setRadio("mode", js("WFM")), ZSE_OK) << zse_last_error();
        ASSERT_EQ(setRadio("bandwidth", "200000"), ZSE_OK) << zse_last_error();
        ASSERT_EQ(setRadio("snapInterval", "100000"), ZSE_OK) << zse_last_error();
        ASSERT_EQ(setRadio("deemphasis", js("50us")), ZSE_OK) << zse_last_error();
        ASSERT_EQ(setRadio("rds", "true"), ZSE_OK) << zse_last_error();
        setRadio("squelchEnabled", "false");
        setRadio("noiseBlankerEnabled", "false");
        setRadio("highPass", "false");
        setRadio("noiseReduction", js("off"));
        ASSERT_EQ(setRadio("stereo", "false"), ZSE_OK) << zse_last_error();
        constexpr uint32_t rate = 2400000;
        constexpr double carrier = 200e3;
        auto r = playAndMeasure("fm_switch_" + f, zeesdr::test::makeFmTone(rate, 1000, 75000, 1.0, carrier), rate, [&] {
            EXPECT_EQ(zse_tune_vfo(kRadio, 100e6 + carrier), ZSE_OK) << zse_last_error();
        });
        expectTone1k(r);
    }
}

// The same switch WHILE THE RADIO IS RUNNING (the owner's case: the waterfall went flat and nothing played until the
// app was restarted). Audio must keep flowing, and carry the tone, after every switch.
TEST(Radio, SwitchingToFmBroadcastWhileRunningKeepsPlaying) {
    REQUIRE_ENGINE();
    StopOnExit stop;
    constexpr uint32_t rate = 2400000;
    constexpr double carrier = 200e3;
    ASSERT_EQ(setRadio("mode", js("WFM")), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("bandwidth", "200000"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("stereo", "false"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("squelchEnabled", "false"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setCore("stream.Radio.muted", "false"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setRadio("volume", "1.0"), ZSE_OK) << zse_last_error();
    startPlayback("fm_running", zeesdr::test::makeFmTone(rate, 1000, 75000, 4.0, carrier), rate, [&] {
        EXPECT_EQ(zse_tune_vfo(kRadio, 100e6 + carrier), ZSE_OK) << zse_last_error();
    });
    auto framesIn = [&](std::chrono::milliseconds ms) {
        zeesdr::test::takeCapturedAudio(kRadio);
        std::this_thread::sleep_for(ms);
        return zeesdr::test::takeCapturedAudio(kRadio).size() / 2;
    };
    ASSERT_GT(framesIn(1000ms), 20000u) << "baseline audio";
    for (const char* from : {"AM", "NFM", "USB", "LSB", "DSB", "CW", "RAW", "WFM"}) {
        SCOPED_TRACE(from);
        const std::string f = from;
        ASSERT_EQ(setRadio("mode", js(from)), ZSE_OK) << zse_last_error();
        if (f != "CW" && f != "RAW") {
            setRadio("noiseReduction", js("strong"));
            setRadio("squelchEnabled", "true");
            setRadio("highPass", "true");
            setRadio("noiseBlankerEnabled", "true");
        }
        std::this_thread::sleep_for(300ms);
        setRadio("squelchEnabled", "false");
        setRadio("noiseBlankerEnabled", "false");
        setRadio("highPass", "false");
        setRadio("noiseReduction", js("off"));
        ASSERT_EQ(setRadio("mode", js("WFM")), ZSE_OK) << zse_last_error();
        ASSERT_EQ(setRadio("bandwidth", "200000"), ZSE_OK) << zse_last_error();
        ASSERT_EQ(setRadio("snapInterval", "100000"), ZSE_OK) << zse_last_error();
        ASSERT_EQ(setRadio("deemphasis", js("50us")), ZSE_OK) << zse_last_error();
        ASSERT_EQ(setRadio("rds", "true"), ZSE_OK) << zse_last_error();
        setRadio("noiseReduction", js("off"));
        EXPECT_GT(framesIn(1000ms), 20000u) << "audio stalled after switching from " << f;
    }
}
