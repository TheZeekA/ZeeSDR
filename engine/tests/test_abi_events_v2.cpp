// SPDX-License-Identifier: GPL-3.0-or-later
// ABI v2 groundwork: version query and pinned event numbers. The engine Environment lives in test_engine_abi.cpp.
#include "abi_test_util.h"
#include <thread>
#include <utils/flog.h>
#include <zeesdr/events/event_bus.h>

using namespace abitest;

static_assert(ZSE_EVT_SETTING_CHANGED == 1 && ZSE_EVT_SCHEMA_CHANGED == 2 && ZSE_EVT_SOURCE_STARTED == 3 &&
              ZSE_EVT_SOURCE_STOPPED == 4 && ZSE_EVT_DEVICE_LOST == 5 && ZSE_EVT_OVERLOAD == 6 &&
              ZSE_EVT_SAMPLE_RATE_CHANGED == 7 && ZSE_EVT_VFO_CHANGED == 8 && ZSE_EVT_FFT_RING_CHANGED == 9 &&
              ZSE_EVT_LOG == 10 && ZSE_EVT_EVENTS_DROPPED == 11);
static_assert(ZSE_EVT_TELEMETRY == 12 && ZSE_EVT_VISIBILITY_CHANGED == 13 && ZSE_EVT_FREQUENCY_CHANGED == 14 &&
              ZSE_EVT_VIEW_CHANGED == 15 && ZSE_EVT_MODULES_CHANGED == 16);

TEST(AbiV2, VersionIs2) {
    REQUIRE_ABI_ENGINE();
    // A failing call leaves a last error; zse_abi_version must not touch it.
    EXPECT_EQ(zse_select_source("no such source"), ZSE_ERR_NOT_FOUND);
    const std::string before = zse_last_error();
    ASSERT_FALSE(before.empty());
    EXPECT_EQ(zse_abi_version(), 2u);
    EXPECT_EQ(ZSE_ABI_VERSION, 2u);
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
