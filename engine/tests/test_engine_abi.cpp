// SPDX-License-Identifier: GPL-3.0-or-later
// C ABI against a live engine. The engine is one-shot per process, so a global environment initialises it once
// (config directory with non-ASCII characters, empty modules directory) and shuts it down after the last test.
// Lifecycle checks (before init, init twice, unicode path after shutdown) live in test_engine_abi_lifecycle.cpp.
#include "abi_test_util.h"
#include <core.h>
#include <signal_path/signal_path.h>
#include <zeesdr/engine.h>
#include <zeesdr/fft/fft_ring.h>
#include <zeesdr/settings/lint.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/view/vfo_registry.h>
#include <atomic>
#include <cmath>
#include <cstring>
#include <thread>

using namespace abitest;
using namespace std::chrono_literals;
using Ev = Recorder::Event;

namespace {

class AbiEnv : public ::testing::Environment {
public:
    static inline fs::path root;
    static inline zse_status initResult = ZSE_ERR_INTERNAL;

    void SetUp() override {
        root = unicodeTempDir("abi");
        fs::create_directories(root / "modules");
        initResult = zse_init(u8(root / "config").c_str(), u8(root / "modules").c_str());
        if (initResult != ZSE_OK) ADD_FAILURE() << "zse_init: " << zse_last_error();
    }
    void TearDown() override {
        zse_set_event_callback(nullptr, nullptr);
        EXPECT_EQ(zse_shutdown(), ZSE_OK);
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};
::testing::Environment* const g_env = ::testing::AddGlobalTestEnvironment(new AbiEnv);

#define REQUIRE_ENGINE() ASSERT_EQ(AbiEnv::initResult, ZSE_OK) << "engine failed to initialise"

zeesdr::SettingDescriptor floatSetting(const std::string& key, double min, double max) {
    zeesdr::SettingDescriptor d;
    d.key = key;
    d.label = key;
    d.type = zeesdr::SettingType::Float;
    d.min = min;
    d.max = max;
    d.defaultValue = min;
    d.help.shortText = "Test setting " + key;
    return d;
}

// Registers a settings owner for the duration of a test.
struct TestOwner {
    std::string name;
    std::vector<std::pair<std::string, nlohmann::json>> applied;  // handler calls
    std::mutex m;
    bool reject = false;

    explicit TestOwner(std::string n) : name(std::move(n)) {
        zeesdr::SettingDescriptor reset;
        reset.key = "reset";
        reset.label = "Reset";
        reset.type = zeesdr::SettingType::Action;
        reset.help.shortText = "Test action";
        zeesdr::settings().registerOwner(name, {floatSetting("gain", 0, 50), floatSetting("other", 0, 10), reset},
                                         [this](const std::string& key, const nlohmann::json& v) {
                                             std::lock_guard<std::mutex> lk(m);
                                             applied.emplace_back(key, v);
                                             return !reject;
                                         });
    }
    ~TestOwner() { zeesdr::settings().unregisterOwner(name); }
};

bool isSetting(const Ev& e, const std::string& owner, const std::string& key) {
    return e.type == ZSE_EVT_SETTING_CHANGED && e.owner == owner && e.payload.is_object() && e.payload.value("key", "") == key;
}

std::string getValue(const char* owner, const char* key) {
    char buf[256];
    size_t needed = 0;
    zse_status s = zse_get_value(owner, key, buf, sizeof buf, &needed);
    return s == ZSE_OK ? std::string(buf) : "<status " + std::to_string(s) + ">";
}

// A source registered with SDR++'s SourceManager for the duration of a test.
struct FakeSource {
    std::string name;
    dsp::stream<dsp::complex_t> stream;
    SourceManager::SourceHandler handler{};
    std::atomic<int> starts{0}, stops{0};
    std::atomic<double> tuned{0};
    bool failStart = false;

    explicit FakeSource(std::string n, bool fail = false) : name(std::move(n)), failStart(fail) {
        handler.stream = &stream;
        handler.ctx = this;
        handler.menuHandler = handler.selectHandler = handler.deselectHandler = [](void*) {};
        handler.startHandler = [](void* ctx) {
            auto* self = static_cast<FakeSource*>(ctx);
            if (self->failStart) {
                zeesdr::reportSourceStartFailed(self->name, "no device plugged in");
                return;
            }
            self->starts++;
        };
        handler.stopHandler = [](void* ctx) { static_cast<FakeSource*>(ctx)->stops++; };
        handler.tuneHandler = [](double f, void* ctx) { static_cast<FakeSource*>(ctx)->tuned = f; };
        sigpath::sourceManager.registerSource(name, &handler);
    }
    ~FakeSource() {
        zse_stop();
        sigpath::sourceManager.unregisterSource(name);
    }
};

}  // namespace

TEST(EngineAbi, BufferTooSmallReportsNeeded) {
    REQUIRE_ENGINE();
    size_t needed = 0;
    ASSERT_EQ(zse_list_owners(nullptr, 0, &needed), ZSE_ERR_BUFFER_TOO_SMALL);
    std::string expected = nlohmann::json(zeesdr::settings().owners()).dump();
    EXPECT_EQ(needed, expected.size() + 1);  // includes the NUL

    // One byte short: nothing written
    std::vector<char> buf(needed - 1, 'x');
    size_t needed2 = 0;
    EXPECT_EQ(zse_list_owners(buf.data(), buf.size(), &needed2), ZSE_ERR_BUFFER_TOO_SMALL);
    EXPECT_EQ(needed2, needed);
    EXPECT_TRUE(std::all_of(buf.begin(), buf.end(), [](char c) { return c == 'x'; }));
    EXPECT_NE(std::string(zse_last_error()), "");

    // Exact size and larger: NUL-terminated, *needed set
    buf.assign(needed, 'x');
    EXPECT_EQ(zse_list_owners(buf.data(), buf.size(), &needed2), ZSE_OK);
    EXPECT_EQ(buf.back(), '\0');
    EXPECT_EQ(std::string(buf.data()), expected);
    buf.assign(needed + 100, 'x');
    needed2 = 0;
    EXPECT_EQ(zse_list_owners(buf.data(), buf.size(), &needed2), ZSE_OK);
    EXPECT_EQ(needed2, needed);
    EXPECT_EQ(std::strlen(buf.data()), needed - 1);

    // needed is mandatory; buf may be NULL only to query the size
    EXPECT_EQ(zse_list_owners(buf.data(), buf.size(), nullptr), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_list_owners(nullptr, 100, &needed2), ZSE_ERR_BUFFER_TOO_SMALL);
}

TEST(EngineAbi, SetValueRoundTripAndEvent) {
    REQUIRE_ENGINE();
    TestOwner owner("abi.roundtrip");
    Recorder rec;

    ASSERT_EQ(zse_set_value("abi.roundtrip", "gain", "12.5"), ZSE_OK) << zse_last_error();
    EXPECT_STREQ(zse_last_error(), "");
    {
        std::lock_guard<std::mutex> lk(owner.m);
        ASSERT_EQ(owner.applied.size(), 1u);
        EXPECT_EQ(owner.applied[0].first, "gain");
        EXPECT_EQ(owner.applied[0].second, 12.5);
    }
    EXPECT_EQ(getValue("abi.roundtrip", "gain"), "12.5");

    Ev e = rec.waitFor([](const Ev& e) { return isSetting(e, "abi.roundtrip", "gain"); });
    ASSERT_EQ(e.type, ZSE_EVT_SETTING_CHANGED);
    EXPECT_EQ(e.owner, "abi.roundtrip");
    EXPECT_EQ(e.payload.dump(), R"({"key":"gain","value":12.5})");

    // SetResult maps to zse_status
    EXPECT_EQ(zse_set_value("abi.roundtrip", "gain", "{not json"), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_set_value("abi.roundtrip", "gain", "\"loud\""), ZSE_ERR_TYPE_MISMATCH);
    EXPECT_EQ(zse_set_value("abi.roundtrip", "gain", "99"), ZSE_ERR_OUT_OF_RANGE);
    EXPECT_EQ(zse_set_value("abi.roundtrip", "nope", "1"), ZSE_ERR_NOT_FOUND);
    EXPECT_NE(std::string(zse_last_error()).find("nope"), std::string::npos);
    owner.reject = true;
    EXPECT_EQ(zse_set_value("abi.roundtrip", "gain", "3"), ZSE_ERR_REJECTED);
    EXPECT_EQ(getValue("abi.roundtrip", "gain"), "12.5");
    EXPECT_EQ(zse_set_value(nullptr, "gain", "3"), ZSE_ERR_INVALID_ARG);

    // Schema round trip
    nlohmann::json schema = fetchJson([](char* b, size_t c, size_t* n) { return zse_get_schema("abi.roundtrip", b, c, n); });
    EXPECT_EQ(schema["owner"], "abi.roundtrip");
    EXPECT_EQ(schema["settings"].size(), 3u);
    nlohmann::json owners = fetchJson(zse_list_owners);
    EXPECT_NE(std::find(owners.begin(), owners.end(), "abi.roundtrip"), owners.end());
}

TEST(EngineAbi, InvokeAction) {
    REQUIRE_ENGINE();
    TestOwner owner("abi.action");
    EXPECT_EQ(zse_invoke_action("abi.action", "reset"), ZSE_OK) << zse_last_error();
    {
        std::lock_guard<std::mutex> lk(owner.m);
        ASSERT_EQ(owner.applied.size(), 1u);
        EXPECT_EQ(owner.applied[0].first, "reset");
    }
    EXPECT_EQ(zse_invoke_action("abi.action", "gain"), ZSE_ERR_TYPE_MISMATCH);
    EXPECT_EQ(zse_invoke_action("abi.action", "nope"), ZSE_ERR_NOT_FOUND);
    EXPECT_EQ(zse_invoke_action("abi.none", "reset"), ZSE_ERR_NOT_FOUND);
}

TEST(EngineAbi, CallbackMayCallSetValue) {
    REQUIRE_ENGINE();
    TestOwner owner("abi.reentrant");
    std::atomic<int> nestedStatus{-1};
    Recorder rec([&](const Ev& e) {
        if (isSetting(e, "abi.reentrant", "gain")) nestedStatus = zse_set_value("abi.reentrant", "other", "3");
    });
    const auto t0 = std::chrono::steady_clock::now();
    ASSERT_EQ(zse_set_value("abi.reentrant", "gain", "1"), ZSE_OK);
    Ev e = rec.waitFor([](const Ev& e) { return isSetting(e, "abi.reentrant", "other"); }, 1s);
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 1s);
    EXPECT_EQ(e.type, ZSE_EVT_SETTING_CHANGED);
    EXPECT_EQ(nestedStatus.load(), ZSE_OK);
    EXPECT_EQ(getValue("abi.reentrant", "other"), "3");
}

TEST(EngineAbi, CallbackCannotShutdownOrInit) {
    REQUIRE_ENGINE();
    TestOwner owner("abi.shutdown");
    std::atomic<int> shutdownStatus{-1}, initStatus{-1};
    std::string message;
    Recorder rec([&](const Ev& e) {
        if (!isSetting(e, "abi.shutdown", "gain")) return;
        shutdownStatus = zse_shutdown();
        message = zse_last_error();
        initStatus = zse_init("x", "y");
    });
    ASSERT_EQ(zse_set_value("abi.shutdown", "gain", "1"), ZSE_OK);
    ASSERT_EQ(rec.waitFor([](const Ev& e) { return isSetting(e, "abi.shutdown", "gain"); }).type, ZSE_EVT_SETTING_CHANGED);
    EXPECT_EQ(shutdownStatus.load(), ZSE_ERR_INVALID_ARG);
    EXPECT_NE(message.find("callback"), std::string::npos) << message;
    EXPECT_EQ(initStatus.load(), ZSE_ERR_INVALID_ARG);
    // The engine is still running
    size_t needed = 0;
    EXPECT_EQ(zse_list_owners(nullptr, 0, &needed), ZSE_ERR_BUFFER_TOO_SMALL);
}

// Clearing the callback returns only after an in-flight invocation has finished (so `user` can be freed), even
// while that invocation is itself calling into the API.
TEST(EngineAbi, ClearingCallbackWaitsForInFlightCallback) {
    REQUIRE_ENGINE();
    TestOwner owner("abi.inflight");
    struct Ctx {
        std::atomic<bool> entered{false}, finished{false};
    } ctx;
    zse_event_cb cb = [](zse_event_type type, const char* o, const char*, void* user) {
        if (type != ZSE_EVT_SETTING_CHANGED || std::string(o) != "abi.inflight") return;
        auto* c = static_cast<Ctx*>(user);
        c->entered = true;
        std::this_thread::sleep_for(200ms);
        size_t n = 0;
        zse_list_owners(nullptr, 0, &n);  // takes the API mutex
        c->finished = true;
    };
    ASSERT_EQ(zse_set_event_callback(cb, &ctx), ZSE_OK);
    ASSERT_EQ(zse_set_value("abi.inflight", "gain", "2"), ZSE_OK);
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!ctx.entered && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
    ASSERT_TRUE(ctx.entered.load());
    EXPECT_EQ(zse_set_event_callback(nullptr, nullptr), ZSE_OK);
    EXPECT_TRUE(ctx.finished.load());
}

// A module may store strings that are not valid UTF-8 (e.g. a USB device name) with setFromModule. The emitting
// (module) thread must survive, the event arrives with U+FFFD in place of the bad bytes, and JSON getters still work.
TEST(EngineAbi, InvalidUtf8FromModuleIsReplaced) {
    REQUIRE_ENGINE();
    TestOwner owner("abi.utf8");
    Recorder rec;
    const std::string bad = "dev\xFF\xFE" "ice";
    std::thread([&] { zeesdr::settings().setFromModule("abi.utf8", "gain", bad); }).join();  // a "module thread"
    Ev e = rec.waitFor([](const Ev& e) { return isSetting(e, "abi.utf8", "gain"); });
    ASSERT_EQ(e.type, ZSE_EVT_SETTING_CHANGED);
    const std::string replaced = "dev\xEF\xBF\xBD\xEF\xBF\xBDice";  // U+FFFD per invalid byte
    EXPECT_EQ(e.payload["value"], replaced);

    nlohmann::json schema = fetchJson([](char* b, size_t c, size_t* n) { return zse_get_schema("abi.utf8", b, c, n); });
    EXPECT_EQ(schema["settings"][0]["value"], replaced);
    EXPECT_EQ(getValue("abi.utf8", "gain"), "\"" + replaced + "\"");
}

TEST(EngineAbi, SetValueRejectsDeepJson) {
    REQUIRE_ENGINE();
    TestOwner owner("abi.deep");
    const std::string hostile(100000, '[');
    EXPECT_EQ(zse_set_value("abi.deep", "gain", hostile.c_str()), ZSE_ERR_INVALID_ARG);
    EXPECT_LT(std::strlen(zse_last_error()), 300u);
    // 32 levels parse (then fail the type check); 33 are refused before parsing; brackets in strings don't count
    const std::string ok32 = std::string(32, '[') + std::string(32, ']');
    const std::string deep33 = std::string(33, '[') + std::string(33, ']');
    EXPECT_EQ(zse_set_value("abi.deep", "gain", ok32.c_str()), ZSE_ERR_TYPE_MISMATCH);
    EXPECT_EQ(zse_set_value("abi.deep", "gain", deep33.c_str()), ZSE_ERR_INVALID_ARG);
    const std::string inString = "\"" + std::string(100, '[') + "\\\"\"";
    EXPECT_EQ(zse_set_value("abi.deep", "gain", inString.c_str()), ZSE_ERR_TYPE_MISMATCH);
    // Long values are truncated in the message
    const std::string longStr = "\"" + std::string(5000, 'a') + "\"";
    EXPECT_EQ(zse_set_value("abi.deep", "gain", longStr.c_str()), ZSE_ERR_TYPE_MISMATCH);
    EXPECT_LT(std::strlen(zse_last_error()), 300u);
}

TEST(EngineAbi, ErrorsSetLastError) {
    REQUIRE_ENGINE();
    EXPECT_EQ(zse_set_value("no.such.owner", "gain", "1"), ZSE_ERR_NOT_FOUND);
    EXPECT_NE(std::string(zse_last_error()).find("no.such.owner"), std::string::npos) << zse_last_error();
    size_t needed = 0;
    EXPECT_EQ(zse_get_schema("other.missing", nullptr, 0, &needed), ZSE_ERR_NOT_FOUND);
    EXPECT_NE(std::string(zse_last_error()).find("other.missing"), std::string::npos);
    EXPECT_EQ(zse_get_value("other.missing", "k", nullptr, 0, &needed), ZSE_ERR_NOT_FOUND);

    // Thread-local: another thread has its own (empty) message
    std::string other = "unset";
    std::thread([&] { other = zse_last_error(); }).join();
    EXPECT_EQ(other, "");
    EXPECT_NE(std::string(zse_last_error()), "");

    // Success clears it
    EXPECT_EQ(zse_list_owners(nullptr, 0, &needed), ZSE_ERR_BUFFER_TOO_SMALL);
    std::string buf(needed, '\0');
    EXPECT_EQ(zse_list_owners(buf.data(), buf.size(), &needed), ZSE_OK);
    EXPECT_STREQ(zse_last_error(), "");
}

TEST(EngineAbi, FftSettingsAreCoreSettings) {
    REQUIRE_ENGINE();
    nlohmann::json schema = fetchJson([](char* b, size_t c, size_t* n) { return zse_get_schema("core", b, c, n); });
    std::map<std::string, nlohmann::json> byKey;
    for (auto& s : schema["settings"]) byKey[s["key"]] = s;
    ASSERT_TRUE(byKey.count("fft.size") && byKey.count("fft.rate") && byKey.count("fft.window"));
    EXPECT_EQ(byKey["fft.size"]["type"], "enum");
    EXPECT_EQ(byKey["fft.size"]["tier"], "advanced");
    EXPECT_EQ(byKey["fft.size"]["value"], "65536");  // config default
    EXPECT_EQ(byKey["fft.rate"]["value"], 20.0);
    EXPECT_EQ(byKey["fft.window"]["value"], "nuttall");

    Recorder rec;
    const uint32_t gen = zeesdr::fftRing().header()->generation;
    // Larger than the ring: reallocates and announces the new generation
    ASSERT_EQ(zse_set_value("core", "fft.size", "\"131072\""), ZSE_OK) << zse_last_error();
    Ev e = rec.waitFor([](const Ev& e) { return e.type == ZSE_EVT_FFT_RING_CHANGED; });
    ASSERT_EQ(e.type, ZSE_EVT_FFT_RING_CHANGED);
    EXPECT_EQ(e.owner, "core");
    EXPECT_EQ(e.payload["generation"], gen + 1);
    const zse_fft_ring* ring = nullptr;
    ASSERT_EQ(zse_fft_attach(&ring), ZSE_OK);
    EXPECT_EQ(ring, zeesdr::fftRing().header());
    EXPECT_EQ(ring->magic, ZSE_FFT_MAGIC);
    EXPECT_EQ(ring->max_bins, 131072u);
    EXPECT_EQ(ring->generation, gen + 1);
    EXPECT_EQ(zse_fft_attach(nullptr), ZSE_ERR_INVALID_ARG);

    EXPECT_EQ(zse_set_value("core", "fft.size", "\"1000\""), ZSE_ERR_OUT_OF_RANGE);
    EXPECT_EQ(zse_set_value("core", "fft.rate", "30"), ZSE_OK);
    EXPECT_EQ(zse_set_value("core", "fft.rate", "0"), ZSE_ERR_OUT_OF_RANGE);
    EXPECT_EQ(zse_set_value("core", "fft.window", "\"blackman\""), ZSE_OK);
    EXPECT_EQ(zse_set_value("core", "fft.size", "\"4096\""), ZSE_OK);

    // Persisted in the SDR++ config keys
    core::configManager.acquire();
    EXPECT_EQ(core::configManager.conf["fftSize"], 4096);
    EXPECT_EQ(core::configManager.conf["fftRate"], 30.0);
    EXPECT_EQ(core::configManager.conf["fftWindow"], 1);
    core::configManager.release();
}

TEST(EngineAbi, SourceSelectStartStopAndEvents) {
    REQUIRE_ENGINE();
    // No modules are loaded, so no source is selected yet
    EXPECT_EQ(zse_start(), ZSE_ERR_DEVICE);
    EXPECT_NE(std::string(zse_last_error()).find("source"), std::string::npos);

    Recorder rec;
    {
        FakeSource good("Fake Good");
        FakeSource bad("Fake Bad", true);
        nlohmann::json names = fetchJson(zse_list_sources);
        EXPECT_NE(std::find(names.begin(), names.end(), "Fake Good"), names.end());
        EXPECT_NE(std::find(names.begin(), names.end(), "Fake Bad"), names.end());

        EXPECT_EQ(zse_select_source("No Such Source"), ZSE_ERR_NOT_FOUND);
        EXPECT_NE(std::string(zse_last_error()).find("No Such Source"), std::string::npos);

        // Start failure reported by the source module -> DEVICE, no SOURCE_STARTED
        ASSERT_EQ(zse_select_source("Fake Bad"), ZSE_OK);
        EXPECT_EQ(zse_start(), ZSE_ERR_DEVICE);
        EXPECT_NE(std::string(zse_last_error()).find("no device plugged in"), std::string::npos) << zse_last_error();

        ASSERT_EQ(zse_select_source("Fake Good"), ZSE_OK);
        ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
        EXPECT_EQ(good.starts.load(), 1);
        EXPECT_EQ(rec.waitFor([](const Ev& e) { return e.type == ZSE_EVT_SOURCE_STARTED; }).owner, "Fake Good");
        EXPECT_EQ(zse_select_source("Fake Bad"), ZSE_ERR_REJECTED);  // not while running (as SDR++'s source menu)

        EXPECT_EQ(zse_tune(145.5e6), ZSE_OK);
        EXPECT_DOUBLE_EQ(good.tuned.load(), 145.5e6);
        EXPECT_DOUBLE_EQ(zeesdr::vfos().viewCenterHz.load(), 145.5e6);
        EXPECT_EQ(zse_tune(std::nan("")), ZSE_ERR_INVALID_ARG);
        EXPECT_EQ(zse_tune(-1), ZSE_ERR_INVALID_ARG);

        ASSERT_EQ(zse_stop(), ZSE_OK);
        EXPECT_EQ(good.stops.load(), 1);
        EXPECT_EQ(rec.waitFor([](const Ev& e) { return e.type == ZSE_EVT_SOURCE_STOPPED; }).owner, "Fake Good");
        EXPECT_EQ(zse_stop(), ZSE_OK);  // not running: no-op
        EXPECT_EQ(good.stops.load(), 1);

        core::configManager.acquire();
        EXPECT_EQ(core::configManager.conf["source"], "Fake Good");
        EXPECT_EQ(core::configManager.conf["frequency"], 145.5e6);
        core::configManager.release();
    }
    // The selected source was unregistered
    EXPECT_EQ(zse_start(), ZSE_ERR_DEVICE);
    auto evs = rec.snapshot();
    EXPECT_EQ(std::count_if(evs.begin(), evs.end(), [](const Ev& e) { return e.type == ZSE_EVT_SOURCE_STARTED; }), 1);
}

TEST(EngineAbi, SampleRateChangedEvent) {
    REQUIRE_ENGINE();
    Recorder rec;
    core::setInputSampleRate(250000);  // what a source module calls
    Ev e = rec.waitFor([](const Ev& e) { return e.type == ZSE_EVT_SAMPLE_RATE_CHANGED; });
    ASSERT_EQ(e.type, ZSE_EVT_SAMPLE_RATE_CHANGED);
    EXPECT_EQ(e.owner, "core");
    EXPECT_EQ(e.payload["sampleRate"], 250000.0);
    EXPECT_EQ(e.payload["effectiveSampleRate"], 250000.0);
    core::setInputSampleRate(8000000);
}

TEST(EngineAbi, VfoListControlAndEvents) {
    REQUIRE_ENGINE();
    Recorder rec;
    constexpr int REF_CENTER = 1;
    VFOManager::VFO* vfo = sigpath::vfoManager.createVFO("Abi VFO", REF_CENTER, 1000, 12500, 48000, 1000, 20000, false);
    ASSERT_NE(vfo, nullptr);
    Ev e = rec.waitFor([](const Ev& e) { return e.type == ZSE_EVT_VFO_CHANGED && e.owner == "Abi VFO"; });
    ASSERT_EQ(e.type, ZSE_EVT_VFO_CHANGED);
    EXPECT_EQ(e.payload["name"], "Abi VFO");
    EXPECT_EQ(e.payload["bandwidthHz"], 12500.0);

    nlohmann::json list = fetchJson(zse_list_vfos);
    auto it = std::find_if(list.begin(), list.end(), [](const nlohmann::json& v) { return v["name"] == "Abi VFO"; });
    ASSERT_NE(it, list.end());
    EXPECT_EQ((*it)["offsetHz"], 1000.0);
    EXPECT_EQ((*it)["reference"], REF_CENTER);
    EXPECT_TRUE((*it).contains("selected"));

    EXPECT_EQ(zse_vfo_set_offset("Abi VFO", 2000), ZSE_OK);
    EXPECT_EQ(vfo->getOffset(), 2000);
    EXPECT_EQ(zse_vfo_set_bandwidth("Abi VFO", 15000), ZSE_OK);
    EXPECT_EQ(vfo->getBandwidth(), 15000);
    EXPECT_EQ(zse_vfo_set_offset("No VFO", 1), ZSE_ERR_NOT_FOUND);
    EXPECT_NE(std::string(zse_last_error()).find("No VFO"), std::string::npos);
    EXPECT_EQ(zse_vfo_set_bandwidth("Abi VFO", std::nan("")), ZSE_ERR_INVALID_ARG);

    sigpath::vfoManager.deleteVFO(vfo);
    e = rec.waitFor([](const Ev& e) { return e.type == ZSE_EVT_VFO_CHANGED && e.owner == "Abi VFO" && e.payload.value("removed", false); });
    EXPECT_EQ(e.type, ZSE_EVT_VFO_CHANGED);
}

TEST(EngineAbi, ModulesAndInstances) {
    REQUIRE_ENGINE();
    // The modules directory is empty: the configured modules are listed as not loaded
    nlohmann::json mods = fetchJson(zse_list_modules);
    ASSERT_TRUE(mods.is_array());
    auto radio = std::find_if(mods.begin(), mods.end(), [](const nlohmann::json& m) { return m["name"] == "radio"; });
    ASSERT_NE(radio, mods.end());
    EXPECT_EQ((*radio)["loaded"], false);
    EXPECT_EQ((*radio)["instances"], nlohmann::json::array());

    EXPECT_EQ(zse_create_instance("radio", "Radio 2"), ZSE_ERR_NOT_FOUND);
    EXPECT_NE(std::string(zse_last_error()).find("radio"), std::string::npos);
    EXPECT_EQ(zse_delete_instance("Radio 2"), ZSE_ERR_NOT_FOUND);
    EXPECT_EQ(zse_create_instance(nullptr, "x"), ZSE_ERR_INVALID_ARG);
}

// Formerly a Task 5 placeholder in zeesdr_tests: every owner of the live engine lints clean.
TEST(ModuleSchemas, AllLoadedModulesLintClean) {
    REQUIRE_ENGINE();
    // One instance of every loaded module (none are built yet, so this only covers owner "core" for now)
    for (auto& [name, mod] : core::moduleManager.modules) {
        if (core::moduleManager.countModuleInstances(name) == 0)
            EXPECT_EQ(zse_create_instance(name.c_str(), (name + " lint").c_str()), ZSE_OK) << zse_last_error();
    }
    auto owners = zeesdr::settings().owners();
    EXPECT_NE(std::find(owners.begin(), owners.end(), "core"), owners.end());
    for (const auto& owner : owners) {
        for (const auto& err : zeesdr::lintOwner(owner, zeesdr::settings().descriptors(owner)))
            ADD_FAILURE() << err.owner << "/" << err.key << ": " << err.message;
    }
}
