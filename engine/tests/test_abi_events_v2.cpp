// SPDX-License-Identifier: GPL-3.0-or-later
// ABI v2 groundwork: version query and pinned event numbers. The engine Environment lives in test_engine_abi.cpp.
#include "abi_test_util.h"
#include <thread>
#include <utils/flog.h>
#include <zeesdr/events/event_bus.h>
#include <zeesdr/telemetry/telemetry.h>
#include <zeesdr/view/vfo_registry.h>

using namespace abitest;

static_assert(ZSE_EVT_SETTING_CHANGED == 1 && ZSE_EVT_SCHEMA_CHANGED == 2 && ZSE_EVT_SOURCE_STARTED == 3 &&
              ZSE_EVT_SOURCE_STOPPED == 4 && ZSE_EVT_DEVICE_LOST == 5 && ZSE_EVT_OVERLOAD == 6 &&
              ZSE_EVT_SAMPLE_RATE_CHANGED == 7 && ZSE_EVT_VFO_CHANGED == 8 && ZSE_EVT_FFT_RING_CHANGED == 9 &&
              ZSE_EVT_LOG == 10 && ZSE_EVT_EVENTS_DROPPED == 11);
static_assert(ZSE_EVT_TELEMETRY == 12 && ZSE_EVT_VISIBILITY_CHANGED == 13 && ZSE_EVT_FREQUENCY_CHANGED == 14 &&
              ZSE_EVT_VIEW_CHANGED == 15 && ZSE_EVT_MODULES_CHANGED == 16);

TEST(AbiV2, VersionQueryKeepsLastError) {
    REQUIRE_ABI_ENGINE();
    // A failing call leaves a last error; zse_abi_version must not touch it.
    EXPECT_EQ(zse_select_source("no such source"), ZSE_ERR_NOT_FOUND);
    const std::string before = zse_last_error();
    ASSERT_FALSE(before.empty());
    EXPECT_EQ(zse_abi_version(), 3u);  // ABI v3 (Phase 3a)
    EXPECT_EQ(ZSE_ABI_VERSION, 3u);
    EXPECT_EQ(std::string(zse_last_error()), before);
}

TEST(AbiV2, EventNumbersArePinned) {
    const std::pair<int, int> pinned[] = {
        {ZSE_EVT_SETTING_CHANGED, 1}, {ZSE_EVT_SCHEMA_CHANGED, 2}, {ZSE_EVT_SOURCE_STARTED, 3},
        {ZSE_EVT_SOURCE_STOPPED, 4},  {ZSE_EVT_DEVICE_LOST, 5},    {ZSE_EVT_OVERLOAD, 6},
        {ZSE_EVT_SAMPLE_RATE_CHANGED, 7}, {ZSE_EVT_VFO_CHANGED, 8}, {ZSE_EVT_FFT_RING_CHANGED, 9},
        {ZSE_EVT_LOG, 10},            {ZSE_EVT_EVENTS_DROPPED, 11}, {ZSE_EVT_TELEMETRY, 12},
        {ZSE_EVT_VISIBILITY_CHANGED, 13}, {ZSE_EVT_FREQUENCY_CHANGED, 14}, {ZSE_EVT_VIEW_CHANGED, 15},
        {ZSE_EVT_MODULES_CHANGED, 16}};
    for (auto& [actual, expected] : pinned) EXPECT_EQ(actual, expected);
}

// ---- ZSE_EVT_LOG ----------------------------------------------------------------------------------------------

TEST(EngineAbiLog, WarningBecomesLogEvent) {
    REQUIRE_ABI_ENGINE();
    Recorder rec;
    // The forwarder is throttled process-wide; earlier tests may have used up the burst, so retry while it refills.
    Recorder::Event ev{};
    for (int attempt = 0; attempt < 20 && ev.type == 0; attempt++) {
        flog::warn("zeesdr-test {0}", 42);
        ev = rec.waitFor([](const Recorder::Event& e) {
            return e.type == ZSE_EVT_LOG && e.payload.value("message", std::string()).find("zeesdr-test 42") != std::string::npos;
        }, std::chrono::milliseconds(300));
    }
    ASSERT_EQ(ev.type, ZSE_EVT_LOG);
    EXPECT_EQ(ev.owner, "core");
    EXPECT_EQ(ev.payload["level"], "warning");
    EXPECT_TRUE(ev.payload["suppressed"].is_number_unsigned());
}

TEST(EngineAbiLog, LogFromInsideEmitPathDoesNotDeadlock) {
    REQUIRE_ABI_ENGINE();
    std::atomic<bool> slow{true};
    Recorder rec([&](const Recorder::Event&) {
        if (slow) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    });
    std::atomic<bool> done{false};
    std::thread t([&] {
        for (size_t i = 0; i < zeesdr::EventBus::kMaxQueued + 2000; i++) zeesdr::events().emit(ZSE_EVT_OVERLOAD, "log-test", "{}");
        slow = false;  // let the dispatcher drain so EVENTS_DROPPED is delivered
        done = true;
    });
    const auto start = std::chrono::steady_clock::now();
    while (!done && std::chrono::steady_clock::now() - start < std::chrono::seconds(10))
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    ASSERT_TRUE(done) << "emitter thread blocked (deadlock in the log path?)";
    t.join();
    auto dropped = rec.waitFor([](const Recorder::Event& e) { return e.type == ZSE_EVT_EVENTS_DROPPED; }, std::chrono::seconds(60));  // drains 65k queued events
    EXPECT_EQ(dropped.type, ZSE_EVT_EVENTS_DROPPED);
}

// ---- ZSE_EVT_TELEMETRY / zse_get_telemetry -------------------------------------------------------------------

namespace {

bool isTelemetry(const Recorder::Event& e, const std::string& owner, const std::string& key) {
    return e.type == ZSE_EVT_TELEMETRY && e.owner == owner && e.payload.value("key", std::string()) == key;
}
bool isNullTelemetry(const Recorder::Event& e, const std::string& owner, const std::string& key) {
    return isTelemetry(e, owner, key) && e.payload.contains("value") && e.payload["value"].is_null();
}

nlohmann::json getTelemetry(const char* owner) {
    return fetchJson([owner](char* b, size_t c, size_t* n) { return zse_get_telemetry(owner, b, c, n); });
}

// A VFO in the engine's registry for the duration of a test.
struct TestVfo {
    std::string name;
    explicit TestVfo(std::string n) : name(std::move(n)) {
        zeesdr::VfoState v;
        v.name = name;
        v.bandwidthHz = 10000;
        zeesdr::vfos().add(v);
    }
    ~TestVfo() { zeesdr::vfos().remove(name); }
};

}  // namespace

TEST(EngineAbiTelemetry, PublishBecomesEventAndSnapshot) {
    REQUIRE_ABI_ENGINE();
    Recorder rec;
    zeesdr::telemetry().publish("core", "x", 1.5);
    auto ev = rec.waitFor([](const Recorder::Event& e) { return isTelemetry(e, "core", "x"); });
    ASSERT_EQ(ev.type, ZSE_EVT_TELEMETRY);
    EXPECT_EQ(ev.payload, (nlohmann::json{{"owner", "core"}, {"key", "x"}, {"value", 1.5}}));
    EXPECT_EQ(getTelemetry("core")["x"], nlohmann::json(1.5));

    size_t needed = 0;
    EXPECT_EQ(zse_get_telemetry("no such owner", nullptr, 0, &needed), ZSE_ERR_NOT_FOUND);
    EXPECT_NE(std::string(zse_last_error()).find("no such owner"), std::string::npos) << zse_last_error();
    EXPECT_EQ(zse_get_telemetry(nullptr, nullptr, 0, &needed), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_get_telemetry("\xC0\x80", nullptr, 0, &needed), ZSE_ERR_INVALID_ARG);
    char buf[8];
    EXPECT_EQ(zse_get_telemetry("core", buf, sizeof buf, nullptr), ZSE_ERR_INVALID_ARG);

    zeesdr::telemetry().clearOwner("core");
    EXPECT_EQ(getTelemetry("core"), nlohmann::json::object());  // still a settings owner: {} not NOT_FOUND
}

TEST(EngineAbiTelemetry, OwnersWithoutTelemetryGiveEmptyObject) {
    REQUIRE_ABI_ENGINE();
    TestVfo vfo("TelemetryVfoOnly");
    EXPECT_EQ(getTelemetry("TelemetryVfoOnly"), nlohmann::json::object());  // a VFO, not a settings owner
    TestOwner owner("TelemetrySettingsOnly");
    EXPECT_EQ(getTelemetry("TelemetrySettingsOnly"), nlohmann::json::object());
    // A telemetry-only owner is found too
    zeesdr::telemetry().publish("TelemetryOnly", "k", 2);
    EXPECT_EQ(getTelemetry("TelemetryOnly"), (nlohmann::json{{"k", 2}}));
    zeesdr::telemetry().clearOwner("TelemetryOnly");
    size_t needed = 0;
    EXPECT_EQ(zse_get_telemetry("TelemetryOnly", nullptr, 0, &needed), ZSE_ERR_NOT_FOUND);
}

// Review focus 5: a stopped source must not leave stale meters behind. Every SOURCE_STOPPED (user stop, device lost)
// clears every VFO owner (null for signalDbfs/snrDb and any module readout); the snapshot becomes {}.
TEST(EngineAbiTelemetry, SourceStopNullsVfoMeters) {
    REQUIRE_ABI_ENGINE();
    Recorder rec;
    TestVfo vfo("MeterVfo");
    FakeSource src("MeterFake");
    ASSERT_EQ(zse_select_source("MeterFake"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    zeesdr::telemetry().publish("MeterVfo", "signalDbfs", -42.0);
    zeesdr::telemetry().publish("MeterVfo", "snrDb", 30.0);
    zeesdr::telemetry().publish("MeterVfo", "other", 7);  // a module readout under the VFO owner: cleared too
    ASSERT_EQ(zse_stop(), ZSE_OK) << zse_last_error();

    for (const char* key : {"signalDbfs", "snrDb"}) {
        auto ev = rec.waitFor([&](const Recorder::Event& e) { return isNullTelemetry(e, "MeterVfo", key); });
        EXPECT_EQ(ev.type, ZSE_EVT_TELEMETRY) << "no null for " << key;
    }
    auto other = rec.waitFor([](const Recorder::Event& e) { return isNullTelemetry(e, "MeterVfo", "other"); });
    EXPECT_EQ(other.type, ZSE_EVT_TELEMETRY) << "no null for other";
    EXPECT_EQ(getTelemetry("MeterVfo"), nlohmann::json::object());
    // The nulls are queued before SOURCE_STOPPED
    auto stopped = rec.waitFor([](const Recorder::Event& e) { return e.type == ZSE_EVT_SOURCE_STOPPED && e.owner == "MeterFake"; });
    ASSERT_EQ(stopped.type, ZSE_EVT_SOURCE_STOPPED);
    auto events = rec.snapshot();
    int nullAt = -1, stopAt = -1;
    for (int i = 0; i < (int)events.size(); i++) {
        if (nullAt < 0 && isNullTelemetry(events[i], "MeterVfo", "signalDbfs")) nullAt = i;
        if (stopAt < 0 && events[i].type == ZSE_EVT_SOURCE_STOPPED && events[i].owner == "MeterFake") stopAt = i;
    }
    EXPECT_LT(nullAt, stopAt);
    zeesdr::telemetry().clearOwner("MeterVfo");
}

// Module DSP threads publish readouts only while a source streams (publishIfStreaming), so nothing reappears after
// the clear that a stop performs.
TEST(EngineAbiTelemetry, PublishIfStreamingGate) {
    REQUIRE_ABI_ENGINE();
    FakeSource src("GateFake");
    int runs = 0;
    auto fn = [&] { runs++; };
    EXPECT_FALSE(zeesdr::publishIfStreaming(fn)) << "no source running";
    ASSERT_EQ(zse_select_source("GateFake"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    bool ran = false;
    for (int i = 0; i < 100 && !ran; i++) {  // try-locked: the FFT thread may hold the meter lock for a moment
        ran = zeesdr::publishIfStreaming(fn);
        if (!ran) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_TRUE(ran);
    ASSERT_EQ(zse_stop(), ZSE_OK) << zse_last_error();
    const int before = runs;
    EXPECT_FALSE(zeesdr::publishIfStreaming(fn)) << "source stopped";
    EXPECT_EQ(runs, before);
    EXPECT_EQ(runs, 1);
}

TEST(EngineAbiTelemetry, DeviceLostNullsVfoMeters) {
    REQUIRE_ABI_ENGINE();
    Recorder rec;
    TestVfo vfo("LostMeterVfo");
    FakeLost src("LostMeterFake");
    ASSERT_EQ(zse_select_source("LostMeterFake"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    zeesdr::telemetry().publish("LostMeterVfo", "signalDbfs", -42.0);
    zeesdr::telemetry().publish("LostMeterVfo", "snrDb", 30.0);
    src.loseNextRun = true;
    auto ev = rec.waitFor([](const Recorder::Event& e) { return isNullTelemetry(e, "LostMeterVfo", "snrDb"); });
    EXPECT_EQ(ev.type, ZSE_EVT_TELEMETRY);
    ev = rec.waitFor([](const Recorder::Event& e) { return isNullTelemetry(e, "LostMeterVfo", "signalDbfs"); });
    EXPECT_EQ(ev.type, ZSE_EVT_TELEMETRY);
    EXPECT_EQ(getTelemetry("LostMeterVfo"), nlohmann::json::object());
}

TEST(EngineAbiTelemetry, VfoRemovalClearsOwner) {
    REQUIRE_ABI_ENGINE();
    Recorder rec;
    {
        TestVfo vfo("RemovedMeterVfo");
        zeesdr::telemetry().publish("RemovedMeterVfo", "signalDbfs", -42.0);
    }
    auto ev = rec.waitFor([](const Recorder::Event& e) { return isNullTelemetry(e, "RemovedMeterVfo", "signalDbfs"); });
    EXPECT_EQ(ev.type, ZSE_EVT_TELEMETRY);
    EXPECT_FALSE(zeesdr::telemetry().hasOwner("RemovedMeterVfo"));
    size_t needed = 0;
    EXPECT_EQ(zse_get_telemetry("RemovedMeterVfo", nullptr, 0, &needed), ZSE_ERR_NOT_FOUND);
}
