// SPDX-License-Identifier: GPL-3.0-or-later
// Source lifecycle through the C ABI: device lost (zeesdr::reportSourceLost), running state, selected source; tuning
// (zse_tune_vfo, centre frequency and FREQUENCY_CHANGED, the view window).
// Uses the engine of zeesdr_abi_tests (global AbiEnv in test_engine_abi.cpp; no modules loaded).
#include "abi_test_util.h"
#include <zeesdr/core_settings.h>
#include <zeesdr/view/vfo_registry.h>
#include <cmath>
#include <fstream>
#include <iterator>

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

// A loss reported by the start handler itself (inside the engine's start window) is held back until the start has
// succeeded: SOURCE_STARTED, then DEVICE_LOST (with the source's extra keys), then SOURCE_STOPPED {"reason":"lost"}.
TEST(SourceLost, ReportDuringStartBufferedUntilStarted) {
    REQUIRE_ABI_ENGINE();
    Recorder rec;
    FakeLost src("FakeLost");
    ASSERT_EQ(zse_select_source("FakeLost"), ZSE_OK) << zse_last_error();
    src.loseInStart = true;
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    src.loseInStart = false;

    auto stopped = rec.waitFor([](const Recorder::Event& e) { return isLostStop(e, "FakeLost"); });
    ASSERT_EQ(stopped.type, ZSE_EVT_SOURCE_STOPPED) << "no SOURCE_STOPPED {\"reason\":\"lost\"}";

    auto events = rec.snapshot();
    int startedAt = -1, lostAt = -1, stopAt = -1;
    for (int i = 0; i < (int)events.size(); i++) {
        if (events[i].owner != "FakeLost") continue;
        if (events[i].type == ZSE_EVT_SOURCE_STARTED && startedAt < 0) startedAt = i;
        if (events[i].type == ZSE_EVT_DEVICE_LOST && lostAt < 0) lostAt = i;
        if (isLostStop(events[i], "FakeLost") && stopAt < 0) stopAt = i;
    }
    ASSERT_GE(startedAt, 0) << "no SOURCE_STARTED";
    ASSERT_GE(lostAt, 0) << "no DEVICE_LOST";
    EXPECT_LT(startedAt, lostAt) << "DEVICE_LOST was emitted before SOURCE_STARTED";
    EXPECT_LT(lostAt, stopAt);
    EXPECT_EQ(events[lostAt].payload, (nlohmann::json{{"message", "lost during start"}, {"code", -4}}));
    EXPECT_EQ(countOf(rec, ZSE_EVT_DEVICE_LOST, "FakeLost"), 1);
    EXPECT_EQ(countLostStops(rec, "FakeLost"), 1);
    EXPECT_EQ(src.stops.load(), 1);
    EXPECT_EQ(running(), 0);

    // The next run is not affected
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    letEngineTasksRun();
    EXPECT_EQ(running(), 1);
    EXPECT_EQ(countOf(rec, ZSE_EVT_DEVICE_LOST, "FakeLost"), 1);
    EXPECT_EQ(zse_stop(), ZSE_OK);
}

// A loss reported inside a start that then fails is dropped: no DEVICE_LOST, no SOURCE_STARTED, nothing stopped.
TEST(SourceLost, ReportDuringFailedStartDropped) {
    REQUIRE_ABI_ENGINE();
    Recorder rec;
    FakeLost src("FakeLost");
    ASSERT_EQ(zse_select_source("FakeLost"), ZSE_OK) << zse_last_error();
    src.loseInStart = true;
    src.failStart = true;
    EXPECT_EQ(zse_start(), ZSE_ERR_DEVICE);
    src.loseInStart = false;
    src.failStart = false;
    letEngineTasksRun();
    EXPECT_EQ(countOf(rec, ZSE_EVT_DEVICE_LOST, "FakeLost"), 0);
    EXPECT_EQ(countOf(rec, ZSE_EVT_SOURCE_STARTED, "FakeLost"), 0);
    EXPECT_EQ(countOf(rec, ZSE_EVT_SOURCE_STOPPED, "FakeLost"), 0);
    EXPECT_EQ(src.stops.load(), 0);
    EXPECT_EQ(running(), 0);

    // A later successful start runs normally, and its own loss is still reported
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    EXPECT_EQ(running(), 1);
    src.loseNextRun = true;
    auto stopped = rec.waitFor([](const Recorder::Event& e) { return isLostStop(e, "FakeLost"); });
    EXPECT_EQ(stopped.type, ZSE_EVT_SOURCE_STOPPED) << "a later run's loss was not reported";
    EXPECT_EQ(countOf(rec, ZSE_EVT_DEVICE_LOST, "FakeLost"), 1);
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

// ---- Tuning (zse_tune_vfo), centre frequency, view window ----
namespace {

constexpr const char* kTuneVfo = "TuneTest";

// A band of `hz` (core::setInputSampleRate, as a source does on select); the engine's 8 MHz default is restored after
// (which also clamps the remaining VFOs into it and resets the view to the full band).
struct Band {
    explicit Band(double hz) { core::setInputSampleRate(hz); }
    ~Band() { core::setInputSampleRate(8e6); }
};

// Puts core tuning.mode back to "normal" (the default) at scope end, also when an assertion fails.
struct NormalTuningMode {
    ~NormalTuningMode() { EXPECT_EQ(zse_set_value("core", "tuning.mode", "\"normal\""), ZSE_OK) << zse_last_error(); }
};

// Puts the view back to the full band at scope end (declare after the Band guard).
struct FullView {
    ~FullView() { zse_set_view(0, 1e12); }
};

// Removes the named conf["vfoOffsets"] keys on entry and at scope end (declare before the VFOs and the Band guard), so
// an offset saved by one test is not restored into the next test's VFO of the same name.
struct VfoOffsetKeys {
    std::vector<std::string> names;
    explicit VfoOffsetKeys(std::vector<std::string> n) : names(std::move(n)) { erase(); }
    ~VfoOffsetKeys() { erase(); }
    void erase() {
        core::configManager.acquire();
        nlohmann::json& all = core::configManager.conf["vfoOffsets"];
        if (all.is_object())
            for (const auto& n : names) all.erase(n);
        core::configManager.release(true);
    }
};

// A VFO created the way modules create theirs; deleted at the end of the test. Its saved offset is removed before
// and after, so the engine's restore never carries a previous test's tuning into this one.
struct TestVfo {
    VfoOffsetKeys keys{std::vector<std::string>{kTuneVfo}};  // constructed before (destroyed after) the VFO
    VFOManager::VFO* vfo = nullptr;
    explicit TestVfo(int reference = 1 /* REF_CENTER */, double offset = 0, double bw = 200e3) {
        vfo = sigpath::vfoManager.createVFO(kTuneVfo, reference, offset, bw, bw, bw, bw, false);
    }
    ~TestVfo() {
        if (vfo) sigpath::vfoManager.deleteVFO(vfo);
    }
};

// A FakeSource with a fixed centre frequency, like the file source: it locks the centre on select, unlocks on deselect.
void makeLocked(FakeSource& src) {
    src.handler.selectHandler = [](void*) { zeesdr::vfos().setCenterLocked(true); };
    src.handler.deselectHandler = [](void*) { zeesdr::vfos().setCenterLocked(false); };
}

double vfoOffset() {
    auto st = zeesdr::vfos().get(kTuneVfo);
    return st ? st->offsetHz : NAN;
}

double centre(int* locked = nullptr) {
    double hz = NAN;
    EXPECT_EQ(zse_get_center_frequency(&hz, locked), ZSE_OK) << zse_last_error();
    return hz;
}

std::pair<double, double> view() {
    double off = NAN, span = NAN;
    EXPECT_EQ(zse_get_view(&off, &span), ZSE_OK) << zse_last_error();
    return {off, span};
}

bool isFrequency(const Recorder::Event& e, double hz, bool locked) {
    return e.type == ZSE_EVT_FREQUENCY_CHANGED && e.owner == "core" && e.payload.is_object() && e.payload.contains("hz") &&
           e.payload["hz"].is_number() && e.payload["hz"].get<double>() == hz && e.payload.value("locked", !locked) == locked;
}

}  // namespace

// tuning.mode normal (default): the target is above the band, so the centre moves up (upstream tuner arithmetic:
// centre = target + 860 kHz) and the VFO lands near the bottom of the new band.
TEST(TuneVfo, NormalModeRetunesSourceAndEmitsFrequencyChanged) {
    REQUIRE_ABI_ENGINE();
    FakeSource src("TuneFake");
    ASSERT_EQ(zse_select_source("TuneFake"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_tune(100e6), ZSE_OK) << zse_last_error();
    Band band(2.4e6);
    TestVfo vfo;
    ASSERT_NE(vfo.vfo, nullptr);
    Recorder rec;

    ASSERT_EQ(zse_tune_vfo(kTuneVfo, 101.5e6), ZSE_OK) << zse_last_error();
    EXPECT_EQ(src.tuned.load(), 102.36e6);
    EXPECT_EQ(vfoOffset(), -860e3);
    auto ev = rec.waitFor([](const Recorder::Event& e) { return isFrequency(e, 102.36e6, false); });
    EXPECT_EQ(ev.type, ZSE_EVT_FREQUENCY_CHANGED) << "no FREQUENCY_CHANGED {\"hz\":102.36e6,\"locked\":false}";
    int locked = -1;
    EXPECT_EQ(centre(&locked), 102.36e6);
    EXPECT_EQ(locked, 0);
    EXPECT_EQ(centre(nullptr), 102.36e6);  // locked may be NULL
    EXPECT_EQ(Engine::centerFrequency(), 102.36e6);

    // In the band: only the VFO moves (no retune)
    const int tunes = src.tunes.load();
    ASSERT_EQ(zse_tune_vfo(kTuneVfo, 102.5e6), ZSE_OK) << zse_last_error();
    EXPECT_EQ(src.tunes.load(), tunes);
    EXPECT_EQ(vfoOffset(), 140e3);

    // Snapped to the VFO's snap interval (5 kHz, VFOManager's default): 102.3612 MHz -> 102.360 MHz = the centre
    ASSERT_EQ(zse_tune_vfo(kTuneVfo, 102.3612e6), ZSE_OK) << zse_last_error();
    EXPECT_EQ(vfoOffset(), 0);
    EXPECT_EQ(src.tunes.load(), tunes);

    // NULL / "" retunes the centre
    ASSERT_EQ(zse_tune_vfo(nullptr, 100e6), ZSE_OK) << zse_last_error();
    EXPECT_EQ(src.tuned.load(), 100e6);
    ASSERT_EQ(zse_tune_vfo("", 99e6), ZSE_OK) << zse_last_error();
    EXPECT_EQ(centre(), 99e6);
}

TEST(TuneVfo, CenterModeViaCoreSetting) {
    REQUIRE_ABI_ENGINE();
    FakeSource src("TuneFake");
    ASSERT_EQ(zse_select_source("TuneFake"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_tune(100e6), ZSE_OK) << zse_last_error();
    Band band(2.4e6);
    NormalTuningMode normalMode;
    TestVfo vfo(1, 300e3);
    ASSERT_NE(vfo.vfo, nullptr);

    EXPECT_EQ(getValue("core", "tuning.mode"), "\"normal\"");
    ASSERT_EQ(zse_set_value("core", "tuning.mode", "\"center\""), ZSE_OK) << zse_last_error();
    EXPECT_EQ(zeesdr::core_settings::tuningMode(), zeesdr::core_settings::TuningMode::Center);
    EXPECT_TRUE(waitForConfig([](const nlohmann::json& j) { return j.value("centerTuning", false) == true; }))
        << "config.json centerTuning not true";

    ASSERT_EQ(zse_tune_vfo(kTuneVfo, 100.7e6), ZSE_OK) << zse_last_error();
    EXPECT_EQ(src.tuned.load(), 100.7e6);
    EXPECT_EQ(centre(), 100.7e6);
    EXPECT_EQ(vfoOffset(), 0);
    // Even a target in the band recentres
    ASSERT_EQ(zse_tune_vfo(kTuneVfo, 100.8e6), ZSE_OK) << zse_last_error();
    EXPECT_EQ(src.tuned.load(), 100.8e6);
    EXPECT_EQ(vfoOffset(), 0);

    ASSERT_EQ(zse_set_value("core", "tuning.mode", "\"normal\""), ZSE_OK) << zse_last_error();
    EXPECT_EQ(zeesdr::core_settings::tuningMode(), zeesdr::core_settings::TuningMode::Normal);
    EXPECT_TRUE(waitForConfig([](const nlohmann::json& j) { return j.value("centerTuning", true) == false; }));
    EXPECT_EQ(zse_set_value("core", "tuning.mode", "\"iq\""), ZSE_ERR_OUT_OF_RANGE);
}

// Fixed-centre source (Review Focus 2): a target inside the recording just moves the VFO.
TEST(TuneVfo, LockedCenterInSpanMovesVfo) {
    REQUIRE_ABI_ENGINE();
    ASSERT_EQ(zse_tune(100e6), ZSE_OK) << zse_last_error();  // nothing selected: the view centre only
    Band band(2.4e6);
    NormalTuningMode normalMode;
    TestVfo vfo;
    ASSERT_NE(vfo.vfo, nullptr);
    Recorder rec;
    FakeSource src("LockedFake");
    makeLocked(src);
    ASSERT_EQ(zse_select_source("LockedFake"), ZSE_OK) << zse_last_error();
    auto ev = rec.waitFor([](const Recorder::Event& e) { return isFrequency(e, 100e6, true); });
    EXPECT_EQ(ev.type, ZSE_EVT_FREQUENCY_CHANGED) << "no FREQUENCY_CHANGED {\"locked\":true} on the lock flip";
    int locked = -1;
    EXPECT_EQ(centre(&locked), 100e6);
    EXPECT_EQ(locked, 1);

    const int tunes = src.tunes.load();
    ASSERT_EQ(zse_tune_vfo(kTuneVfo, 100.5e6), ZSE_OK) << zse_last_error();
    EXPECT_EQ(vfoOffset(), 500e3);
    EXPECT_EQ(src.tunes.load(), tunes);
    EXPECT_EQ(centre(), 100e6);

    // Centre mode cannot recentre a fixed centre either: the VFO moves inside the band
    ASSERT_EQ(zse_set_value("core", "tuning.mode", "\"center\""), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_tune_vfo(kTuneVfo, 99.6e6), ZSE_OK) << zse_last_error();
    EXPECT_EQ(vfoOffset(), -400e3);
    EXPECT_EQ(src.tunes.load(), tunes);
    ASSERT_EQ(zse_set_value("core", "tuning.mode", "\"normal\""), ZSE_OK) << zse_last_error();

    // Retuning the centre itself is refused
    EXPECT_EQ(zse_tune_vfo("", 101e6), ZSE_ERR_REJECTED);
    EXPECT_EQ(centre(), 100e6);
}

// Fixed-centre source (Review Focus 2): a target outside the recording is refused; VFO, view and centre unchanged.
TEST(TuneVfo, LockedCenterOutOfSpanRejected) {
    REQUIRE_ABI_ENGINE();
    Recorder rec;
    ASSERT_EQ(zse_tune(100e6), ZSE_OK) << zse_last_error();
    Band band(2.4e6);
    FullView fullView;
    TestVfo vfo(1, 200e3);
    ASSERT_NE(vfo.vfo, nullptr);
    FakeSource src("LockedFake");
    makeLocked(src);
    ASSERT_EQ(zse_select_source("LockedFake"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_set_view(100e3, 600e3), ZSE_OK) << zse_last_error();
    // Events are queued in order: once the lock flip has arrived, everything the set-up emitted has been delivered
    ASSERT_EQ(rec.waitFor([](const Recorder::Event& e) { return isFrequency(e, 100e6, true); }).type, ZSE_EVT_FREQUENCY_CHANGED);
    const size_t mark = rec.snapshot().size();
    const int tunes = src.tunes.load();

    EXPECT_EQ(zse_tune_vfo(kTuneVfo, 101.5e6), ZSE_ERR_REJECTED);
    EXPECT_NE(std::string(zse_last_error()), "");
    EXPECT_EQ(zse_tune_vfo(kTuneVfo, 98.5e6), ZSE_ERR_REJECTED);
    EXPECT_EQ(vfoOffset(), 200e3);
    EXPECT_EQ(view(), (std::pair<double, double>(100e3, 600e3)));
    EXPECT_EQ(centre(), 100e6);
    EXPECT_EQ(src.tunes.load(), tunes);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const auto events = rec.snapshot();
    for (size_t i = mark; i < events.size(); i++) {
        const auto& e = events[i];
        EXPECT_NE(e.type, ZSE_EVT_VFO_CHANGED) << e.payload.dump();
        EXPECT_NE(e.type, ZSE_EVT_VIEW_CHANGED) << e.payload.dump();
        EXPECT_NE(e.type, ZSE_EVT_FREQUENCY_CHANGED) << e.payload.dump();
    }
}

TEST(TuneVfo, UnknownVfoAndBadArgs) {
    REQUIRE_ABI_ENGINE();
    EXPECT_EQ(zse_tune_vfo("NoSuchVfo", 100e6), ZSE_ERR_NOT_FOUND);
    EXPECT_NE(std::string(zse_last_error()).find("NoSuchVfo"), std::string::npos) << zse_last_error();
    Band band(2.4e6);
    TestVfo vfo;
    ASSERT_NE(vfo.vfo, nullptr);
    EXPECT_EQ(zse_tune_vfo(kTuneVfo, NAN), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_tune_vfo(kTuneVfo, INFINITY), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_tune_vfo(kTuneVfo, -1.0), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_tune_vfo("Tune\xFF", 100e6), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_get_center_frequency(nullptr, nullptr), ZSE_ERR_INVALID_ARG);
    double d = 0;
    EXPECT_EQ(zse_get_view(nullptr, &d), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_get_view(&d, nullptr), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_set_view(0, 0), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_set_view(0, -5), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_set_view(NAN, 600e3), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_set_view(0, INFINITY), ZSE_ERR_INVALID_ARG);
}

// zse_set_view is the renderer's zoom: clamped into the band, not echoed. When engine tuning moves the view (to keep
// the VFO inside it) VIEW_CHANGED is emitted.
TEST(View, SetGetAndEngineMoveEmitsViewChanged) {
    REQUIRE_ABI_ENGINE();
    ASSERT_EQ(zse_tune(100e6), ZSE_OK) << zse_last_error();  // nothing selected: the view centre only
    Band band(2.4e6);
    FullView fullView;
    EXPECT_EQ(view(), (std::pair<double, double>(0, 2.4e6)));  // default: the full band
    TestVfo vfo;
    ASSERT_NE(vfo.vfo, nullptr);
    Recorder rec;

    ASSERT_EQ(zse_set_view(0, 600e3), ZSE_OK) << zse_last_error();
    EXPECT_EQ(view(), (std::pair<double, double>(0, 600e3)));
    ASSERT_EQ(zse_set_view(2e6, 600e3), ZSE_OK) << zse_last_error();  // window clamped into the band
    EXPECT_EQ(view(), (std::pair<double, double>(900e3, 600e3)));
    ASSERT_EQ(zse_set_view(500e3, 5e6), ZSE_OK) << zse_last_error();  // wider than the band: the full band
    EXPECT_EQ(view(), (std::pair<double, double>(0, 2.4e6)));
    ASSERT_EQ(zse_set_view(0, 600e3), ZSE_OK) << zse_last_error();

    // VFO 300..500 kHz leaves the 600 kHz window: the view follows it (upstream: 540 kHz)
    ASSERT_EQ(zse_tune_vfo(kTuneVfo, 100.4e6), ZSE_OK) << zse_last_error();
    EXPECT_EQ(vfoOffset(), 400e3);
    EXPECT_EQ(view(), (std::pair<double, double>(540e3, 600e3)));
    auto ev = rec.waitFor([](const Recorder::Event& e) { return e.type == ZSE_EVT_VIEW_CHANGED; });
    ASSERT_EQ(ev.type, ZSE_EVT_VIEW_CHANGED);
    EXPECT_EQ(ev.owner, "core");
    EXPECT_EQ(ev.payload, (nlohmann::json{{"offsetHz", 540e3}, {"spanHz", 600e3}}));
    int viewEvents = 0;
    for (const auto& e : rec.snapshot())
        if (e.type == ZSE_EVT_VIEW_CHANGED) viewEvents++;
    EXPECT_EQ(viewEvents, 1) << "zse_set_view must not echo VIEW_CHANGED";

    // Recentring resets the view offset
    ASSERT_EQ(zse_tune_vfo("", 100e6), ZSE_OK) << zse_last_error();
    EXPECT_EQ(view(), (std::pair<double, double>(0, 600e3)));
    // the FullView guard puts the view back to the full band
}

// ---- VFO offset persistence (conf["vfoOffsets"]) and re-clamp on a sample rate change ----
namespace {

// A VFO created through sigpath::vfoManager (so the engine's onVfoCreated restore runs); deleted at scope end.
struct NamedVfo {
    std::string name;
    VFOManager::VFO* vfo = nullptr;
    NamedVfo(std::string n, int reference = 1 /* REF_CENTER */, double offset = 0, double bw = 200e3) : name(std::move(n)) {
        vfo = sigpath::vfoManager.createVFO(name, reference, offset, bw, bw, bw, bw, false);
    }
    ~NamedVfo() { reset(); }
    void reset() {
        if (vfo) sigpath::vfoManager.deleteVFO(vfo);
        vfo = nullptr;
    }
    double offset() const {
        auto st = zeesdr::vfos().get(name);
        return st ? st->offsetHz : NAN;
    }
};

// conf["vfoOffsets"][name] (null if absent), read under the config lock.
nlohmann::json storedOffset(const std::string& name) {
    core::configManager.acquire();
    nlohmann::json v;
    const nlohmann::json& all = core::configManager.conf["vfoOffsets"];
    if (all.is_object() && all.contains(name)) v = all[name];
    core::configManager.release();
    return v;
}

void setStoredOffset(const std::string& name, const nlohmann::json& v) {
    core::configManager.acquire();
    core::configManager.conf["vfoOffsets"][name] = v;
    core::configManager.release(true);
}

}  // namespace

// The offset a VFO was tuned to is persisted and restored when a VFO of the same name is created again.
TEST(VfoOffsets, RestoredOnRecreate) {
    REQUIRE_ABI_ENGINE();
    VfoOffsetKeys keys({"T1"});
    ASSERT_EQ(zse_tune(100e6), ZSE_OK) << zse_last_error();  // nothing selected: the view centre only
    Band band(2.4e6);
    {
        NamedVfo t1("T1");
        ASSERT_NE(t1.vfo, nullptr);
        t1.vfo->setSnapInterval(1000);
        ASSERT_EQ(zse_tune_vfo("T1", 100.123e6), ZSE_OK) << zse_last_error();
        EXPECT_EQ(t1.offset(), 123000);
        EXPECT_EQ(storedOffset("T1"), nlohmann::json(123000.0));
    }
    EXPECT_EQ(storedOffset("T1"), nlohmann::json(123000.0)) << "deleting the VFO must keep its stored offset";
    NamedVfo again("T1");  // created at offset 0 (the constructor publishes 0 before the restore)
    ASSERT_NE(again.vfo, nullptr);
    EXPECT_EQ(again.offset(), 123000);
    EXPECT_EQ(storedOffset("T1"), nlohmann::json(123000.0));

    core::configManager.save();
    const nlohmann::json saved = readConfig();
    ASSERT_TRUE(saved.is_object());
    ASSERT_TRUE(saved.contains("vfoOffsets") && saved["vfoOffsets"].contains("T1")) << saved.dump();
    EXPECT_EQ(saved["vfoOffsets"]["T1"], nlohmann::json(123000.0));
}

// A stored offset outside the band is clamped so the passband stays inside it (also for an upper-referenced VFO,
// whose reference point is its upper edge). The clamp is the engine's, not the user's: the saved value is kept.
TEST(VfoOffsets, RestoreClampsIntoBand) {
    REQUIRE_ABI_ENGINE();
    VfoOffsetKeys keys({"T1", "T2"});
    ASSERT_EQ(zse_tune(100e6), ZSE_OK) << zse_last_error();  // nothing selected: the view centre only
    Band band(2.4e6);
    setStoredOffset("T1", 9e9);
    setStoredOffset("T2", 9e9);
    NamedVfo t1("T1");  // centre-referenced, 200 kHz: 1.2 MHz - 100 kHz
    ASSERT_NE(t1.vfo, nullptr);
    EXPECT_EQ(t1.offset(), 1.1e6);
    EXPECT_EQ(storedOffset("T1"), nlohmann::json(9e9));
    NamedVfo t2("T2", 2 /* REF_UPPER */, 0, 10e3);  // the upper edge on the band edge
    ASSERT_NE(t2.vfo, nullptr);
    EXPECT_EQ(t2.offset(), 1.2e6);
    EXPECT_EQ(storedOffset("T2"), nlohmann::json(9e9));
    // Tuning it is the user's choice: saved
    t2.vfo->setSnapInterval(1000);
    ASSERT_EQ(zse_tune_vfo("T2", 100.3e6), ZSE_OK) << zse_last_error();
    EXPECT_EQ(storedOffset("T2"), nlohmann::json(300e3));
}

TEST(VfoOffsets, NonNumericIgnored) {
    REQUIRE_ABI_ENGINE();
    VfoOffsetKeys keys({"T2"});
    Band band(2.4e6);
    setStoredOffset("T2", "x");
    NamedVfo t2("T2", 1, 50e3);
    ASSERT_NE(t2.vfo, nullptr);
    EXPECT_EQ(t2.offset(), 50e3);
    EXPECT_EQ(storedOffset("T2"), nlohmann::json("x"));
}

// Review Focus 3: the sample rate drops while a VFO sits near the band edge (RTL-SDR 2.4 MS/s -> 250 kS/s). The VFO is
// clamped live (VFO_CHANGED) and the view reset (VIEW_CHANGED), but the saved position is kept for when the rate is
// back up (controller ruling: re-clamps are not persisted).
TEST(VfoOffsets, ReclampOnSampleRateDrop) {
    REQUIRE_ABI_ENGINE();
    VfoOffsetKeys keys({"T1"});
    ASSERT_EQ(zse_tune(100e6), ZSE_OK) << zse_last_error();
    Band band(2.4e6);
    NamedVfo t1("T1");
    ASSERT_NE(t1.vfo, nullptr);
    ASSERT_EQ(zse_tune_vfo("T1", 101e6), ZSE_OK) << zse_last_error();
    ASSERT_EQ(t1.offset(), 1.0e6);
    ASSERT_EQ(storedOffset("T1"), nlohmann::json(1.0e6));
    ASSERT_EQ(zse_set_view(900e3, 600e3), ZSE_OK) << zse_last_error();
    Recorder rec;

    core::setInputSampleRate(250000);
    EXPECT_EQ(t1.offset(), 125000 - 100e3);
    EXPECT_EQ(storedOffset("T1"), nlohmann::json(1.0e6)) << "the re-clamp must not overwrite the saved position";
    EXPECT_EQ(view(), (std::pair<double, double>(0, 250000)));
    auto viewEv = rec.waitFor([](const Recorder::Event& e) { return e.type == ZSE_EVT_VIEW_CHANGED; });
    ASSERT_EQ(viewEv.type, ZSE_EVT_VIEW_CHANGED) << "no VIEW_CHANGED";
    EXPECT_EQ(viewEv.owner, "core");
    EXPECT_EQ(viewEv.payload, (nlohmann::json{{"offsetHz", 0.0}, {"spanHz", 250000.0}}));

    // Order: SAMPLE_RATE_CHANGED, then VFO_CHANGED (re-clamped offset), then VIEW_CHANGED
    int rateAt = -1, vfoAt = -1, viewAt = -1;
    const auto events = rec.snapshot();
    for (int i = 0; i < (int)events.size(); i++) {
        const auto& e = events[i];
        if (rateAt < 0 && e.type == ZSE_EVT_SAMPLE_RATE_CHANGED && e.payload.value("effectiveSampleRate", 0.0) == 250000.0) rateAt = i;
        if (vfoAt < 0 && e.type == ZSE_EVT_VFO_CHANGED && e.owner == "T1" && e.payload.value("offsetHz", 0.0) == 25000.0) vfoAt = i;
        if (viewAt < 0 && e.type == ZSE_EVT_VIEW_CHANGED) viewAt = i;
    }
    ASSERT_GE(rateAt, 0) << "no SAMPLE_RATE_CHANGED";
    ASSERT_GE(vfoAt, 0) << "no VFO_CHANGED with the re-clamped offset";
    EXPECT_LT(rateAt, vfoAt);
    EXPECT_LT(vfoAt, viewAt);

    // Changes that do not move the VFO do not save the clamped offset either; a user move does
    t1.vfo->setBandwidth(150e3);
    zeesdr::vfos().select("T1");
    EXPECT_EQ(storedOffset("T1"), nlohmann::json(1.0e6));
    ASSERT_EQ(zse_tune_vfo("T1", 100e6 - 30e3), ZSE_OK) << zse_last_error();
    EXPECT_EQ(t1.offset(), -30e3);
    EXPECT_EQ(storedOffset("T1"), nlohmann::json(-30e3));
}

// Ruling: a source re-selected or refreshed at the same rate keeps the user's zoom (no VIEW_CHANGED); VFOs that fit
// stay where they are.
TEST(VfoOffsets, SameRateKeepsZoom) {
    REQUIRE_ABI_ENGINE();
    VfoOffsetKeys keys({"T1"});
    ASSERT_EQ(zse_tune(100e6), ZSE_OK) << zse_last_error();
    Band band(2.4e6);
    NamedVfo t1("T1", 1, 400e3);
    ASSERT_NE(t1.vfo, nullptr);
    ASSERT_EQ(zse_set_view(500e3, 600e3), ZSE_OK) << zse_last_error();
    Recorder rec;

    core::setInputSampleRate(2.4e6);
    // Events are queued in order: once SAMPLE_RATE_CHANGED has arrived, a VIEW_CHANGED from the same call would have too
    auto rateEv = rec.waitFor([](const Recorder::Event& e) { return e.type == ZSE_EVT_SAMPLE_RATE_CHANGED; });
    ASSERT_EQ(rateEv.type, ZSE_EVT_SAMPLE_RATE_CHANGED);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    EXPECT_EQ(view(), (std::pair<double, double>(500e3, 600e3)));
    EXPECT_EQ(t1.offset(), 400e3);
    for (const auto& e : rec.snapshot()) {
        EXPECT_NE(e.type, ZSE_EVT_VIEW_CHANGED) << e.payload.dump();
        EXPECT_NE(e.type, ZSE_EVT_VFO_CHANGED) << e.payload.dump();
    }
}

// Ruling (fix round 2): the saved offset is the user's intended position, so a VFO clamped by a rate drop goes back to
// it when the rate rises again, without a restart (and the placement is still not saved).
TEST(VfoOffsets, ReturnsOnSampleRateRise) {
    REQUIRE_ABI_ENGINE();
    VfoOffsetKeys keys({"T1"});
    ASSERT_EQ(zse_tune(100e6), ZSE_OK) << zse_last_error();
    Band band(2.4e6);
    NamedVfo t1("T1");
    ASSERT_NE(t1.vfo, nullptr);
    ASSERT_EQ(zse_tune_vfo("T1", 101e6), ZSE_OK) << zse_last_error();
    ASSERT_EQ(t1.offset(), 1.0e6);

    core::setInputSampleRate(250000);
    EXPECT_EQ(t1.offset(), 125000 - 100e3);
    EXPECT_EQ(storedOffset("T1"), nlohmann::json(1.0e6));

    Recorder rec;
    core::setInputSampleRate(2.4e6);
    EXPECT_EQ(t1.offset(), 1.0e6);
    EXPECT_EQ(storedOffset("T1"), nlohmann::json(1.0e6));
    auto ev = rec.waitFor([](const Recorder::Event& e) {
        return e.type == ZSE_EVT_VFO_CHANGED && e.owner == "T1" && e.payload.value("offsetHz", 0.0) == 1.0e6;
    });
    EXPECT_EQ(ev.type, ZSE_EVT_VFO_CHANGED) << "no VFO_CHANGED back at the saved offset";
}

// Absolute frequencies above 1e12 Hz (1 THz, far above any receiver) are rejected, never applied or saved.
TEST(TuneVfo, AbsurdFrequenciesRejectedNotSaved) {
    REQUIRE_ABI_ENGINE();
    Band band(2.4e6);
    TestVfo vfo;
    ASSERT_NE(vfo.vfo, nullptr);
    ASSERT_EQ(zse_tune(100e6), ZSE_OK) << zse_last_error();
    for (double hz : {1.0000001e12, 1e13, 1e300, (double)INFINITY, (double)NAN, -(double)INFINITY}) {
        EXPECT_EQ(zse_tune(hz), ZSE_ERR_INVALID_ARG) << hz;
        EXPECT_EQ(zse_tune_vfo(kTuneVfo, hz), ZSE_ERR_INVALID_ARG) << hz;
        EXPECT_EQ(zse_tune_vfo(nullptr, hz), ZSE_ERR_INVALID_ARG) << hz;
    }
    EXPECT_EQ(centre(), 100e6);
    core::configManager.acquire();
    const double saved = core::configManager.conf["frequency"].get<double>();
    core::configManager.release();
    EXPECT_EQ(saved, 100e6);
    EXPECT_EQ(zse_tune(1e12), ZSE_OK) << zse_last_error();  // the limit itself is accepted
    EXPECT_EQ(zse_tune(100e6), ZSE_OK) << zse_last_error();
}
