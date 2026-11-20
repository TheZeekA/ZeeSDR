// SPDX-License-Identifier: GPL-3.0-or-later
// Engine ABI v3 (zse_call / zse_last_call_result, zse_select_vfo) and the engine task API (postEngineTask /
// cancelEngineTasks), against the shared module engine (module_env.h). Tests that add owners, methods or radio
// instances remove them again when they end; a test that changes the selected VFO selects "Radio" again.
#include "module_env.h"
#include <zeesdr/engine.h>
#include <zeesdr/methods/method_registry.h>
#include <zeesdr/view/vfo_registry.h>
#include <algorithm>
#include <cmath>
#include <atomic>
#include <future>
#include <optional>
#include <stdexcept>

using namespace abitest;
using namespace std::chrono_literals;

namespace {

constexpr const char* kRadio = "Radio";
constexpr const char* kSecond = "Radio 2";

// Registers methods for one test and removes the owner when the test ends.
struct TestMethods {
    std::string owner;
    explicit TestMethods(std::string o) : owner(std::move(o)) {}
    ~TestMethods() { zeesdr::methods().unregisterOwner(owner); }
    void add(const std::string& method, zeesdr::MethodHandler h) {
        ASSERT_TRUE(zeesdr::methods().registerMethod(owner, method, std::move(h))) << owner << "/" << method;
    }
};

// zse_call with a buffer of `cap` bytes; returns the status and, on ZSE_OK, the result text.
struct CallOut {
    zse_status status;
    size_t needed;
    std::string text;
};
CallOut callWith(const char* owner, const char* method, const char* params, size_t cap = 4096) {
    std::string buf(cap, '\0');
    size_t needed = 0;
    zse_status s = zse_call(owner, method, params, cap ? buf.data() : nullptr, cap, &needed);
    return {s, needed, s == ZSE_OK ? std::string(buf.c_str()) : std::string()};
}

std::string lastCallResult() {
    size_t needed = 0;
    EXPECT_EQ(zse_last_call_result(nullptr, 0, &needed), ZSE_ERR_BUFFER_TOO_SMALL);
    std::string buf(needed, '\0');
    EXPECT_EQ(zse_last_call_result(buf.data(), buf.size(), &needed), ZSE_OK) << zse_last_error();
    return std::string(buf.c_str());
}

std::optional<nlohmann::json> vfo(const std::string& name) {
    nlohmann::json vfos = fetchJson([](char* b, size_t c, size_t* n) { return zse_list_vfos(b, c, n); });
    for (const auto& v : vfos)
        if (v.value("name", std::string()) == name) return v;
    return std::nullopt;
}

nlohmann::json readModuleConfig() {
    std::ifstream f(moduletest::root() / "config" / "config.json", std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return nlohmann::json::parse(text, nullptr, false);
}

// config.json is autosaved about once a second: polls it for up to 6 s.
bool waitForModuleConfig(const std::function<bool(const nlohmann::json&)>& pred) {
    for (int i = 0; i < 60; i++) {
        nlohmann::json j = readModuleConfig();
        if (j.is_object() && pred(j)) return true;
        std::this_thread::sleep_for(100ms);
    }
    return false;
}

}  // namespace

TEST(AbiV3, VersionIsThree) {
    EXPECT_EQ(zse_abi_version(), 3u);
    EXPECT_EQ(ZSE_ABI_VERSION, 3u);
}

TEST(AbiV3, CallUnknownOwnerOrMethodNotFound) {
    REQUIRE_ENGINE();
    TestMethods m("AbiV3Owner");
    m.add("known", [](const nlohmann::json&, nlohmann::json& r) {
        r = 1;
        return ZSE_OK;
    });
    EXPECT_EQ(callWith("NoSuchOwnerV3", "known", nullptr).status, ZSE_ERR_NOT_FOUND);
    EXPECT_NE(std::string(zse_last_error()).find("NoSuchOwnerV3"), std::string::npos) << zse_last_error();
    EXPECT_EQ(callWith("AbiV3Owner", "unknown", nullptr).status, ZSE_ERR_NOT_FOUND);
    EXPECT_NE(std::string(zse_last_error()).find("unknown"), std::string::npos) << zse_last_error();
    EXPECT_EQ(lastCallResult(), "null");  // a failed call keeps no result
    auto ok = callWith("AbiV3Owner", "known", nullptr);
    EXPECT_EQ(ok.status, ZSE_OK) << zse_last_error();
    EXPECT_EQ(ok.text, "1");
}

TEST(AbiV3, CallBadJsonInvalidArg) {
    REQUIRE_ENGINE();
    std::atomic<int> calls{0};
    TestMethods m("AbiV3Json");
    m.add("echo", [&](const nlohmann::json& p, nlohmann::json& r) {
        calls++;
        r = p;
        return ZSE_OK;
    });
    EXPECT_EQ(callWith("AbiV3Json", "echo", "{").status, ZSE_ERR_INVALID_ARG);
    std::string deep(33, '[');
    deep += std::string(33, ']');
    EXPECT_EQ(callWith("AbiV3Json", "echo", deep.c_str()).status, ZSE_ERR_INVALID_ARG);
    std::string at32(32, '[');
    at32 += std::string(32, ']');
    EXPECT_EQ(callWith("AbiV3Json", "echo", at32.c_str(), 1 << 10).status, ZSE_OK) << zse_last_error();
    std::string huge = "\"" + std::string((1u << 20) - 1, 'a') + "\"";  // 1 MiB + 1 byte
    ASSERT_EQ(huge.size(), (1u << 20) + 1);
    EXPECT_EQ(callWith("AbiV3Json", "echo", huge.c_str()).status, ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(callWith("AbiV3Json", "echo", "\"\xFF\"").status, ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(callWith("AbiV3Json", "\xFF", "null").status, ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(calls.load(), 1);  // only the 32-deep call reached the method
    // NULL params is JSON null
    auto n = callWith("AbiV3Json", "echo", nullptr);
    EXPECT_EQ(n.status, ZSE_OK) << zse_last_error();
    EXPECT_EQ(n.text, "null");
    size_t needed = 0;
    EXPECT_EQ(zse_call("AbiV3Json", "echo", "1", nullptr, 0, nullptr), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_call(nullptr, "echo", "1", nullptr, 0, &needed), ZSE_ERR_INVALID_ARG);
}

TEST(AbiV3, CallRunsOnceAndKeepsResultWhenBufferTooSmall) {
    REQUIRE_ENGINE();
    std::atomic<int> calls{0};
    const std::string big(300, 'x');
    TestMethods m("AbiV3Once");
    m.add("big", [&](const nlohmann::json&, nlohmann::json& r) {
        calls++;
        r = big;
        return ZSE_OK;
    });
    auto tiny = callWith("AbiV3Once", "big", "{}", 16);
    EXPECT_EQ(tiny.status, ZSE_ERR_BUFFER_TOO_SMALL);
    EXPECT_EQ(tiny.needed, 303u);
    EXPECT_EQ(calls.load(), 1);
    EXPECT_EQ(lastCallResult(), nlohmann::json(big).dump());
    EXPECT_EQ(calls.load(), 1) << "zse_last_call_result must not run the method again";
    // A NULL buffer behaves the same: it ran, the result is kept
    size_t needed = 0;
    EXPECT_EQ(zse_call("AbiV3Once", "big", nullptr, nullptr, 0, &needed), ZSE_ERR_BUFFER_TOO_SMALL);
    EXPECT_EQ(needed, 303u);
    EXPECT_EQ(calls.load(), 2);
    // The kept result is per thread
    std::string other;
    std::thread([&] { other = lastCallResult(); }).join();
    EXPECT_EQ(other, "null");
    EXPECT_EQ(lastCallResult(), nlohmann::json(big).dump());
}

TEST(AbiV3, CallRejectReasonReachesLastError) {
    REQUIRE_ENGINE();
    TestMethods m("AbiV3Reject");
    m.add("nope", [](const nlohmann::json&, nlohmann::json&) {
        zeesdr::MethodRegistry::rejectReason("Nope.");
        return ZSE_ERR_REJECTED;
    });
    m.add("range", [](const nlohmann::json&, nlohmann::json&) { return ZSE_ERR_OUT_OF_RANGE; });
    EXPECT_EQ(callWith("AbiV3Reject", "nope", "{}").status, ZSE_ERR_REJECTED);
    EXPECT_STREQ(zse_last_error(), "Nope.");
    EXPECT_EQ(callWith("AbiV3Reject", "range", "{}").status, ZSE_ERR_OUT_OF_RANGE);
    EXPECT_STRNE(zse_last_error(), "Nope.");  // a reason never leaks into the next call
    EXPECT_STRNE(zse_last_error(), "");
}

TEST(AbiV3, CallMethodThrowingIsInternal) {
    REQUIRE_ENGINE();
    TestMethods m("AbiV3Throw");
    m.add("boom", [](const nlohmann::json&, nlohmann::json&) -> zse_status { throw std::runtime_error("kaboom"); });
    m.add("fine", [](const nlohmann::json&, nlohmann::json& r) {
        r = "ok";
        return ZSE_OK;
    });
    EXPECT_EQ(callWith("AbiV3Throw", "boom", "{}").status, ZSE_ERR_INTERNAL);
    EXPECT_NE(std::string(zse_last_error()).find("kaboom"), std::string::npos) << zse_last_error();
    auto ok = callWith("AbiV3Throw", "fine", "{}");
    EXPECT_EQ(ok.status, ZSE_OK) << zse_last_error();
    EXPECT_EQ(ok.text, "\"ok\"");
}

TEST(AbiV3, MethodRegistryOwnership) {
    REQUIRE_ENGINE();
    TestMethods m("AbiV3Own");
    m.add("a", [](const nlohmann::json&, nlohmann::json&) { return ZSE_OK; });
    EXPECT_FALSE(zeesdr::methods().registerMethod("AbiV3Own", "a", [](const nlohmann::json&, nlohmann::json&) { return ZSE_OK; }))
        << "a taken method name must be refused";
    zeesdr::methods().unregisterOwner("AbiV3Own");
    EXPECT_EQ(callWith("AbiV3Own", "a", "{}").status, ZSE_ERR_NOT_FOUND);
}

TEST(AbiV3, SelectVfoEmitsAndPersists) {
    REQUIRE_ENGINE();
    struct Cleanup {
        ~Cleanup() {
            zse_select_vfo(kRadio);
            if (zeesdr::settings().hasOwner(kSecond)) EXPECT_EQ(zse_delete_instance(kSecond), ZSE_OK) << zse_last_error();
        }
    } cleanup;
    ASSERT_TRUE(vfo(kRadio).has_value()) << "the default Radio VFO is missing";
    ASSERT_EQ(zse_select_vfo(kRadio), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_create_instance("radio", kSecond), ZSE_OK) << zse_last_error();
    ASSERT_TRUE(vfo(kSecond).has_value());
    EXPECT_FALSE((*vfo(kSecond))["selected"].get<bool>());

    {
        Recorder rec;
        ASSERT_EQ(zse_select_vfo(kSecond), ZSE_OK) << zse_last_error();
        auto isVfo = [](const char* name, bool selected) {
            return [=](const Recorder::Event& e) {
                return e.type == ZSE_EVT_VFO_CHANGED && e.owner == name && e.payload.value("selected", !selected) == selected;
            };
        };
        EXPECT_EQ(rec.waitFor(isVfo(kSecond, true)).type, ZSE_EVT_VFO_CHANGED) << "no VFO_CHANGED for the new selection";
        EXPECT_EQ(rec.waitFor(isVfo(kRadio, false)).type, ZSE_EVT_VFO_CHANGED) << "no VFO_CHANGED for the old selection";
    }
    EXPECT_TRUE((*vfo(kSecond))["selected"].get<bool>());
    EXPECT_FALSE((*vfo(kRadio))["selected"].get<bool>());
    EXPECT_TRUE(waitForModuleConfig([&](const nlohmann::json& j) { return j.value("selectedVfo", std::string()) == kSecond; }))
        << "config.json has no selectedVfo == \"Radio 2\"";

    {
        // Selecting the selected VFO is OK and emits nothing. A later offset change is the barrier: events are queued
        // in order, so once its VFO_CHANGED is recorded, any event of the select would be recorded before it.
        Recorder rec;
        ASSERT_EQ(zse_select_vfo(kSecond), ZSE_OK) << zse_last_error();
        const double off = (*vfo(kRadio))["offsetHz"].get<double>() == 1000 ? 2000 : 1000;
        ASSERT_EQ(zse_vfo_set_offset(kRadio, off), ZSE_OK) << zse_last_error();
        auto barrier = rec.waitFor([&](const Recorder::Event& e) {
            return e.type == ZSE_EVT_VFO_CHANGED && e.owner == kRadio && e.payload.value("offsetHz", 0.0) == off;
        });
        ASSERT_EQ(barrier.type, ZSE_EVT_VFO_CHANGED);
        for (const auto& e : rec.snapshot()) EXPECT_FALSE(e.type == ZSE_EVT_VFO_CHANGED && e.owner == kSecond) << e.payload.dump();
    }

    EXPECT_EQ(zse_select_vfo("nope"), ZSE_ERR_NOT_FOUND);
    EXPECT_EQ(zse_select_vfo(nullptr), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_select_vfo("\xFF"), ZSE_ERR_INVALID_ARG);
    EXPECT_TRUE((*vfo(kSecond))["selected"].get<bool>()) << "a failed select must not move the selection";
}

// Ruling B1: a task posted for an owner is dropped once that owner is unregistered, whether it was still queued or
// already taken by the task thread and waiting there for the API mutex.
TEST(AbiV3, PostedTaskDroppedAfterOwnerUnregistered) {
    REQUIRE_ENGINE();
    std::atomic<int> ran{0};
    {
        TestMethods m("AbiV3Tasks");
        m.add("noop", [](const nlohmann::json&, nlohmann::json&) { return ZSE_OK; });
        std::lock_guard<std::recursive_mutex> api(zeesdr::Engine::apiMutex());  // no task can run meanwhile
        zeesdr::postEngineTask("AbiV3Tasks", [&] { ran++; });
        std::this_thread::sleep_for(100ms);  // the task thread takes it and polls for the API mutex
        zeesdr::postEngineTask("AbiV3Tasks", [&] { ran++; });  // still queued
        zeesdr::methods().unregisterOwner("AbiV3Tasks");
    }
    std::promise<void> marker;
    zeesdr::postEngineTask("AbiV3Marker", [&] { marker.set_value(); });
    ASSERT_EQ(marker.get_future().wait_for(5s), std::future_status::ready) << "the task thread did not run the marker";
    EXPECT_EQ(ran.load(), 0);
}

TEST(AbiV3, PostedTasksRunInOrderUnderApiMutex) {
    REQUIRE_ENGINE();
    std::mutex m;
    std::vector<int> order;
    std::atomic<bool> held{true};
    std::promise<void> done;
    for (int i = 0; i < 3; i++) {
        zeesdr::postEngineTask("AbiV3Order", [&, i] {
            // The task thread holds the (recursive) API mutex: another thread cannot take it now
            std::thread probe([&] {
                if (zeesdr::Engine::apiMutex().try_lock()) {
                    held = false;
                    zeesdr::Engine::apiMutex().unlock();
                }
            });
            probe.join();
            std::lock_guard<std::mutex> lk(m);
            order.push_back(i);
            if (i == 2) done.set_value();
        });
    }
    ASSERT_EQ(done.get_future().wait_for(5s), std::future_status::ready);
    EXPECT_EQ(order, (std::vector<int>{0, 1, 2}));
    EXPECT_TRUE(held.load()) << "a posted task ran without the API mutex";
}

TEST(AbiV3, CancelEngineTasksDropsOnlyThatOwner) {
    REQUIRE_ENGINE();
    std::atomic<int> a{0}, b{0};
    std::promise<void> marker;
    {
        std::lock_guard<std::recursive_mutex> api(zeesdr::Engine::apiMutex());
        zeesdr::postEngineTask("AbiV3CancelA", [&] { a++; });
        zeesdr::postEngineTask("AbiV3CancelB", [&] { b++; });
        zeesdr::cancelEngineTasks("AbiV3CancelA");
        zeesdr::postEngineTask("AbiV3CancelA", [&] { a += 10; });  // posted after the cancel: runs
        zeesdr::postEngineTask("AbiV3Marker", [&] { marker.set_value(); });
    }
    ASSERT_EQ(marker.get_future().wait_for(5s), std::future_status::ready);
    EXPECT_EQ(a.load(), 10);
    EXPECT_EQ(b.load(), 1);
}

// ---- Review of Tasks 3+5: task and method lifetimes ------------------------------------------------------------------

// cancelEngineTasks off the task thread, without the API mutex, returns only after that owner's running task ended.
TEST(AbiV3, CancelFromAnotherThreadWaitsForRunningTask) {
    REQUIRE_ENGINE();
    std::atomic<bool> running{false}, finished{false};
    zeesdr::postEngineTask("AbiV3Running", [&] {
        running = true;
        std::this_thread::sleep_for(300ms);
        finished = true;
    });
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!running && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(1ms);
    ASSERT_TRUE(running.load()) << "the task did not start";
    zeesdr::cancelEngineTasks("AbiV3Running");
    EXPECT_TRUE(finished.load()) << "cancelEngineTasks returned while the owner's task was still running";
}

// A task that cancels its own owner drops the rest and does not wait for itself.
TEST(AbiV3, CancelFromInsideOwnTaskDoesNotDeadlock) {
    REQUIRE_ENGINE();
    std::atomic<int> later{0};
    std::promise<void> cancelled;
    zeesdr::postEngineTask("AbiV3Self", [&] {
        zeesdr::postEngineTask("AbiV3Self", [&] { later++; });
        zeesdr::cancelEngineTasks("AbiV3Self");
        cancelled.set_value();
    });
    ASSERT_EQ(cancelled.get_future().wait_for(5s), std::future_status::ready) << "cancel inside the owner's task hung";
    std::promise<void> marker;
    zeesdr::postEngineTask("AbiV3Marker", [&] { marker.set_value(); });
    ASSERT_EQ(marker.get_future().wait_for(5s), std::future_status::ready);
    EXPECT_EQ(later.load(), 0);
}

// A task taken by the task thread but still waiting for the API mutex is dropped by the cancel, and its function (with
// its captures) is destroyed before cancelEngineTasks returns.
TEST(AbiV3, CancelDestroysATakenTaskBeforeReturning) {
    REQUIRE_ENGINE();
    std::atomic<bool> destroyed{false}, ran{false};
    {
        std::lock_guard<std::recursive_mutex> api(zeesdr::Engine::apiMutex());
        auto token = std::shared_ptr<int>(new int(0), [&](int* p) {
            delete p;
            destroyed = true;
        });
        zeesdr::postEngineTask("AbiV3Taken", [token, &ran] { ran = true; });
        token.reset();
        std::this_thread::sleep_for(100ms);  // the task thread takes it and waits for the API mutex
        zeesdr::cancelEngineTasks("AbiV3Taken");
        EXPECT_TRUE(destroyed.load()) << "the cancelled task's captures outlived cancelEngineTasks";
    }
    std::promise<void> marker;
    zeesdr::postEngineTask("AbiV3Marker", [&] { marker.set_value(); });
    ASSERT_EQ(marker.get_future().wait_for(5s), std::future_status::ready);
    EXPECT_FALSE(ran.load());
}

// unregisterOwner waits for a call of that owner running on another thread.
TEST(AbiV3, UnregisterOwnerWaitsForInFlightCall) {
    REQUIRE_ENGINE();
    std::atomic<bool> entered{false}, done{false};
    ASSERT_TRUE(zeesdr::methods().registerMethod("AbiV3InFlight", "slow", [&](const nlohmann::json&, nlohmann::json&) {
        entered = true;
        std::this_thread::sleep_for(300ms);
        done = true;
        return ZSE_OK;
    }));
    zse_status st = ZSE_ERR_INTERNAL;
    std::thread caller([&] { st = callWith("AbiV3InFlight", "slow", "{}").status; });
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!entered && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(1ms);
    ASSERT_TRUE(entered.load());
    zeesdr::methods().unregisterOwner("AbiV3InFlight");  // not through the ABI: no API mutex here
    EXPECT_TRUE(done.load()) << "unregisterOwner returned while the call was running";
    caller.join();
    EXPECT_EQ(st, ZSE_OK);
    EXPECT_FALSE(zeesdr::methods().hasOwner("AbiV3InFlight"));
}

// A handler may unregister its own owner: its call completes, later calls are NOT_FOUND.
TEST(AbiV3, HandlerMayUnregisterItsOwnOwner) {
    REQUIRE_ENGINE();
    ASSERT_TRUE(zeesdr::methods().registerMethod("AbiV3SelfUnreg", "bye", [](const nlohmann::json&, nlohmann::json& r) {
        zeesdr::methods().unregisterOwner("AbiV3SelfUnreg");
        r = "bye";
        return ZSE_OK;
    }));
    auto first = callWith("AbiV3SelfUnreg", "bye", nullptr);
    EXPECT_EQ(first.status, ZSE_OK) << zse_last_error();
    EXPECT_EQ(first.text, "\"bye\"");
    EXPECT_EQ(callWith("AbiV3SelfUnreg", "bye", nullptr).status, ZSE_ERR_NOT_FOUND);
}

// Review M3: a method may return only OK, REJECTED, OUT_OF_RANGE, TYPE_MISMATCH, DEVICE or INTERNAL.
TEST(AbiV3, CallMapsDisallowedStatusesToInternal) {
    REQUIRE_ENGINE();
    TestMethods m("AbiV3Status");
    m.add("small", [](const nlohmann::json&, nlohmann::json&) { return ZSE_ERR_BUFFER_TOO_SMALL; });
    m.add("missing", [](const nlohmann::json&, nlohmann::json&) { return ZSE_ERR_NOT_FOUND; });
    m.add("stray", [](const nlohmann::json&, nlohmann::json&) { return static_cast<zse_status>(99); });
    m.add("device", [](const nlohmann::json&, nlohmann::json&) { return ZSE_ERR_DEVICE; });
    m.add("type", [](const nlohmann::json&, nlohmann::json&) { return ZSE_ERR_TYPE_MISMATCH; });
    for (const char* name : {"small", "missing", "stray"}) {
        EXPECT_EQ(callWith("AbiV3Status", name, nullptr).status, ZSE_ERR_INTERNAL) << name;
        EXPECT_NE(std::string(zse_last_error()).find("may not return"), std::string::npos) << zse_last_error();
    }
    EXPECT_EQ(callWith("AbiV3Status", "device", nullptr).status, ZSE_ERR_DEVICE);
    EXPECT_EQ(callWith("AbiV3Status", "type", nullptr).status, ZSE_ERR_TYPE_MISMATCH);
}

// Review of Task 10, I5: cancelEngineTasks waits only for the task that was running when it was called, even if the owner
// keeps posting and the task thread takes its next task at once.
TEST(AbiV3, CancelWaitsOnlyForTheTaskRunningAtTheCall) {
    REQUIRE_ENGINE();
    std::atomic<bool> running{false}, posting{true};
    zeesdr::postEngineTask("AbiV3Busy", [&] {
        running = true;
        std::this_thread::sleep_for(200ms);
    });
    std::thread poster([&] {
        while (posting) {
            zeesdr::postEngineTask("AbiV3Busy", [] { std::this_thread::sleep_for(50ms); });
            std::this_thread::sleep_for(5ms);
        }
    });
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!running && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(1ms);
    ASSERT_TRUE(running.load());
    const auto t0 = std::chrono::steady_clock::now();
    zeesdr::cancelEngineTasks("AbiV3Busy");
    const auto took = std::chrono::steady_clock::now() - t0;
    posting = false;
    poster.join();
    zeesdr::cancelEngineTasks("AbiV3Busy");
    EXPECT_LT(took, 2s) << "cancel kept waiting for tasks posted after it was called";
}

// Owner bug (beta.5, double-click off-target): zse_tune_vfo rounds to the VFO's snap interval; zse_tune_vfo_exact
// (additive, beta.6) lands on the frequency itself.
TEST(AbiV3, TuneVfoExactSkipsTheSnap) {
    REQUIRE_ENGINE();
    ASSERT_EQ(zse_set_value("Radio", "mode", "\"NFM\""), ZSE_OK) << zse_last_error();
    const auto st = zeesdr::vfos().get("Radio");
    ASSERT_TRUE(st.has_value());
    ASSERT_GT(st->snapInterval, 1.0) << "NFM snaps (2.5 kHz by default)";
    double centre = 0;
    int locked = 0;
    ASSERT_EQ(zse_get_center_frequency(&centre, &locked), ZSE_OK);
    const double target = centre + 10000 + st->snapInterval * 0.37;
    ASSERT_EQ(zse_tune_vfo_exact("Radio", target), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_get_center_frequency(&centre, &locked), ZSE_OK);
    EXPECT_NEAR(centre + zeesdr::vfos().get("Radio")->offsetHz, target, 1e-3) << "exactly there";
    ASSERT_EQ(zse_tune_vfo("Radio", target), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_get_center_frequency(&centre, &locked), ZSE_OK);
    const double snapped = std::round(target / st->snapInterval) * st->snapInterval;
    EXPECT_NEAR(centre + zeesdr::vfos().get("Radio")->offsetHz, snapped, 1e-3) << "zse_tune_vfo still snaps";
    EXPECT_EQ(zse_tune_vfo_exact("Radio", -5), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_tune_vfo_exact("No such VFO", 100e6), ZSE_ERR_NOT_FOUND);
}
