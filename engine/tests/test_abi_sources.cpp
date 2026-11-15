// SPDX-License-Identifier: GPL-3.0-or-later
// Source lifecycle through the C ABI: device lost (zeesdr::reportSourceLost), running state, selected source.
// Uses the engine of zeesdr_abi_tests (global AbiEnv in test_engine_abi.cpp; no modules loaded).
#include "abi_test_util.h"

using namespace abitest;
using zeesdr::Engine;

namespace {

bool isLostStop(const Recorder::Event& e, const std::string& owner) {
    return e.type == ZSE_EVT_SOURCE_STOPPED && e.owner == owner && e.payload.is_object() && e.payload.value("reason", std::string()) == "lost";
}

int countLostStops(Recorder& rec, const std::string& owner) {
    int n = 0;
    for (const auto& e : rec.snapshot())
        if (isLostStop(e, owner)) n++;
    return n;
}

int countOf(Recorder& rec, zse_event_type type, const std::string& owner) {
    int n = 0;
    for (const auto& e : rec.snapshot())
        if (e.type == type && e.owner == owner) n++;
    return n;
}

int running() {
    int r = -1;
    EXPECT_EQ(zse_is_running(&r), ZSE_OK) << zse_last_error();
    return r;
}

nlohmann::json selected() {
    return fetchJson([](char* b, size_t c, size_t* n) { return zse_get_selected_source(b, c, n); });
}

// Time for an (incorrectly) posted engine task to run: the task thread polls the API mutex every 10 ms.
void letEngineTasksRun() { std::this_thread::sleep_for(std::chrono::milliseconds(500)); }

}  // namespace

// The worker reports the loss and returns; the engine stops the source on its own thread (the stop handler joins the
// worker), then emits DEVICE_LOST before SOURCE_STOPPED {"reason":"lost"}. The source can be started again.
TEST(SourceLost, StopsOffWorkerAndEmitsInOrder) {
    REQUIRE_ABI_ENGINE();
    Recorder rec;
    FakeLost src("FakeLost");
    ASSERT_EQ(zse_select_source("FakeLost"), ZSE_OK) << zse_last_error();
    src.loseNextRun = true;  // the first worker reports the loss right away (possibly before zse_start returns)
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();

    auto stopped = rec.waitFor([](const Recorder::Event& e) { return isLostStop(e, "FakeLost"); });
    ASSERT_EQ(stopped.type, ZSE_EVT_SOURCE_STOPPED) << "no SOURCE_STOPPED {\"reason\":\"lost\"}";
    EXPECT_EQ(stopped.payload, (nlohmann::json{{"reason", "lost"}}));

    auto events = rec.snapshot();
    int lostAt = -1, stopAt = -1;
    for (int i = 0; i < (int)events.size(); i++) {
        if (events[i].owner != "FakeLost") continue;
        if (events[i].type == ZSE_EVT_DEVICE_LOST && lostAt < 0) lostAt = i;
        if (isLostStop(events[i], "FakeLost") && stopAt < 0) stopAt = i;
    }
    ASSERT_GE(lostAt, 0) << "no DEVICE_LOST";
    EXPECT_LT(lostAt, stopAt);
    EXPECT_EQ(events[lostAt].payload, (nlohmann::json{{"message", "unplugged"}}));
    EXPECT_EQ(countOf(rec, ZSE_EVT_DEVICE_LOST, "FakeLost"), 1);

    EXPECT_FALSE(src.stoppedOnWorker) << "the stop handler ran on the source's worker thread";
    EXPECT_EQ(src.stops.load(), 1);
    EXPECT_EQ(running(), 0);
    EXPECT_FALSE(Engine::isSourceRunning());

    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    EXPECT_EQ(src.starts.load(), 2);
    EXPECT_EQ(running(), 1);
    EXPECT_EQ(zse_stop(), ZSE_OK);
    EXPECT_EQ(running(), 0);
}

// A loss reported for a run that the user stopped and restarted before the engine's task ran must not stop the new run.
TEST(SourceLost, StaleReportIgnoredAfterRestart) {
    REQUIRE_ABI_ENGINE();
    Recorder rec;
    FakeLost src("FakeLost");
    ASSERT_EQ(zse_select_source("FakeLost"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    {
        std::lock_guard<std::recursive_mutex> lk(Engine::apiMutex());  // the engine task cannot run yet
        zeesdr::reportSourceLost("FakeLost", "unplugged");
        EXPECT_EQ(Engine::stopSource(), Engine::OK);
        std::string err;
        EXPECT_EQ(Engine::startSource(err), Engine::OK) << err;
    }
    letEngineTasksRun();
    EXPECT_EQ(countLostStops(rec, "FakeLost"), 0);
    EXPECT_EQ(running(), 1);
    EXPECT_TRUE(Engine::isSourceRunning());
    EXPECT_EQ(src.stops.load(), 1);  // only the explicit stop
    EXPECT_EQ(src.starts.load(), 2);
}

// Reports from a source that is not the selected, running one are ignored (no events, nothing stopped).
TEST(SourceLost, ReportFromNonSelectedSourceIgnored) {
    REQUIRE_ABI_ENGINE();
    Recorder rec;
    FakeLost lost("FakeLost");
    FakeSource other("Other");
    ASSERT_EQ(zse_select_source("Other"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    zeesdr::reportSourceLost("FakeLost", "unplugged");  // registered, not selected
    zeesdr::reportSourceLost("Nobody", "unplugged");    // not registered at all
    letEngineTasksRun();
    EXPECT_EQ(countOf(rec, ZSE_EVT_DEVICE_LOST, "FakeLost"), 0);
    EXPECT_EQ(countOf(rec, ZSE_EVT_DEVICE_LOST, "Nobody"), 0);
    EXPECT_EQ(countOf(rec, ZSE_EVT_SOURCE_STOPPED, "Other"), 0);
    EXPECT_EQ(running(), 1);
    EXPECT_EQ(other.stops.load(), 0);

    // Selected but not running: also ignored
    ASSERT_EQ(zse_stop(), ZSE_OK);
    zeesdr::reportSourceLost("Other", "unplugged");
    letEngineTasksRun();
    EXPECT_EQ(countOf(rec, ZSE_EVT_DEVICE_LOST, "Other"), 0);
    EXPECT_EQ(countLostStops(rec, "Other"), 0);
}

TEST(SourceState, GettersTrackSelectionAndRunning) {
    REQUIRE_ABI_ENGINE();
    EXPECT_TRUE(selected().is_null());  // no modules loaded: no source
    size_t needed = 0;
    EXPECT_EQ(zse_get_selected_source(nullptr, 0, nullptr), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_is_running(nullptr), ZSE_ERR_INVALID_ARG);
    EXPECT_NE(std::string(zse_last_error()), "");
    EXPECT_EQ(running(), 0);

    {
        FakeLost src("FakeLost");
        EXPECT_TRUE(selected().is_null());  // registering does not select
        ASSERT_EQ(zse_select_source("FakeLost"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(selected(), nlohmann::json("FakeLost"));
        EXPECT_EQ(zse_get_selected_source(nullptr, 0, &needed), ZSE_ERR_BUFFER_TOO_SMALL);
        EXPECT_EQ(needed, std::string("\"FakeLost\"").size() + 1);
        EXPECT_EQ(running(), 0);
        ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
        EXPECT_EQ(running(), 1);
        EXPECT_TRUE(Engine::isSourceRunning());
        ASSERT_EQ(zse_stop(), ZSE_OK);
        EXPECT_EQ(running(), 0);
        EXPECT_FALSE(Engine::isSourceRunning());
    }
    EXPECT_TRUE(selected().is_null());  // the selected source unregistered
}
