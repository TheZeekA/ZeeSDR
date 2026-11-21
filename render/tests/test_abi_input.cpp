// SPDX-License-Identifier: GPL-3.0-or-later
// Input through zeesdr_render.dll (Task 12), offscreen on WARP: requests arrive on the zsr_render_frame caller, the
// callback may re-enter the renderer, and destroy / resize / recover from inside it are state errors.
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "support/test_env.h"
#include "zeesdr_render.h"

using namespace zsr_test;

namespace {

constexpr int kW = 640, kH = 400;

zsr_pointer_event ev(int32_t kind, float x, float y, int64_t tUs = 0, float delta = 0) {
    zsr_pointer_event e{};
    e.struct_size = sizeof e;
    e.kind = kind;
    e.device = ZSR_DEV_MOUSE;
    e.x = x;
    e.y = y;
    e.wheel_delta = delta;
    e.time_us = tUs;
    return e;
}

zsr_status send(zsr_renderer* r, zsr_pointer_event e) { return zsr_pointer(r, &e); }

struct Recorder {
    std::mutex m;
    std::vector<zsr_request> reqs;
    std::vector<std::thread::id> threads;
    void add(const zsr_request* q) {
        std::lock_guard<std::mutex> g(m);
        reqs.push_back(*q);
        threads.push_back(std::this_thread::get_id());
    }
};

// An offscreen renderer with a band, so input has a frequency mapping.
zsr_renderer* makeRenderer(zsr_callback cb, void* user) {
    zsr_create_desc d = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, kW, kH);
    d.callback = cb;
    d.user = user;
    zsr_renderer* r = nullptr;
    if (zsr_create(&d, &r) != ZSR_OK) {
        ADD_FAILURE() << "zsr_create: " << zsr_last_error();
        return nullptr;
    }
    EXPECT_EQ(zsr_set_center_frequency(r, 100e6, 0), ZSR_OK);
    EXPECT_EQ(zsr_set_sample_rate(r, 2.048e6), ZSR_OK);
    return r;
}

}  // namespace

TEST(AbiInput, RequestsArriveOnFrameThread) {
    Recorder rec;
    zsr_renderer* r = makeRenderer([](const zsr_request* q, void* u) { static_cast<Recorder*>(u)->add(q); }, &rec);
    ASSERT_NE(r, nullptr);
    ASSERT_EQ(send(r, ev(ZSR_PTR_MOVE, 300.0f, 300.0f)), ZSR_OK) << zsr_last_error();
    EXPECT_EQ(zsr_set_wheel_mode(r, 7), ZSR_ERR_INVALID_ARG) << "an unknown wheel mode";
    EXPECT_EQ(zsr_set_wheel_step(r, -1), ZSR_ERR_INVALID_ARG) << "a negative wheel step";
    EXPECT_EQ(zsr_set_wheel_step(r, std::numeric_limits<double>::infinity()), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_set_wheel_step(r, 0), ZSR_OK) << zsr_last_error();
    ASSERT_EQ(zsr_set_wheel_mode(r, ZSR_WHEEL_ZOOM), ZSR_OK) << zsr_last_error();  // ABI v3: the plain wheel zooms
    ASSERT_EQ(send(r, ev(ZSR_PTR_WHEEL, 300.0f, 300.0f, 0, 120.0f)), ZSR_OK);
    EXPECT_TRUE(rec.reqs.empty()) << "nothing is delivered from zsr_pointer itself";
    std::thread::id frameThread;
    std::thread t([&] {
        frameThread = std::this_thread::get_id();
        for (int i = 0; i < 40; ++i) ASSERT_EQ(zsr_render_frame(r, 1'000'000'000LL + i * 16'000'000LL), ZSR_OK);
    });
    t.join();
    ASSERT_FALSE(rec.reqs.empty());
    bool cursor = false, view = false;
    for (size_t i = 0; i < rec.reqs.size(); ++i) {
        EXPECT_EQ(rec.threads[i], frameThread);
        EXPECT_NE(rec.threads[i], std::this_thread::get_id());
        cursor |= rec.reqs[i].kind == ZSR_REQ_CURSOR && rec.reqs[i].a == static_cast<double>(ZSR_CURSOR_CROSS);
        view |= rec.reqs[i].kind == ZSR_REQ_VIEW;
    }
    EXPECT_TRUE(cursor);
    EXPECT_TRUE(view) << "the wheel zoom reports its view";
    // The zoom settled: the last VIEW is the final 0.8 x span.
    zsr_request last{};
    for (const zsr_request& q : rec.reqs)
        if (q.kind == ZSR_REQ_VIEW) last = q;
    EXPECT_NEAR(last.b, 0.8 * 2.048e6, 1.0);
    zsr_destroy(r);
}

TEST(AbiInput, CallbackReentryDoesNotDeadlock) {
    struct Ctx {
        zsr_renderer* r = nullptr;
        std::atomic<int> calls{0};
        std::atomic<int> errors{0};
    } ctx;
    zsr_renderer* r = makeRenderer(
        [](const zsr_request*, void* u) {
            auto* c = static_cast<Ctx*>(u);
            if (zsr_set_view(c->r, 1e5, 0.5e6, 1) != ZSR_OK) ++c->errors;
            zsr_stats s{};
            s.struct_size = sizeof s;
            if (zsr_get_stats(c->r, &s) != ZSR_OK) ++c->errors;
            zsr_pointer_event e{};
            e.struct_size = sizeof e;
            e.kind = ZSR_PTR_MOVE;
            e.x = 10.0f;
            e.y = 300.0f;
            if (zsr_pointer(c->r, &e) != ZSR_OK) ++c->errors;
            ++c->calls;
        },
        &ctx);
    ASSERT_NE(r, nullptr);
    ctx.r = r;
    std::mutex m;
    std::condition_variable cv;
    bool done = false;
    std::thread worker([&] {
        send(r, ev(ZSR_PTR_MOVE, 300.0f, 300.0f));
        zsr_key(r, 0x27 /* VK_RIGHT */, 1, 0);
        for (int i = 0; i < 30; ++i) zsr_render_frame(r, 1'000'000'000LL + i * 16'000'000LL);
        std::lock_guard<std::mutex> g(m);
        done = true;
        cv.notify_all();
    });
    {
        std::unique_lock<std::mutex> lk(m);
        const bool finished = cv.wait_for(lk, std::chrono::seconds(2), [&] { return done; });
        if (!finished) {
            ADD_FAILURE() << "deadlock: the frames did not finish within 2 s";
            worker.detach();  // leak rather than hang the suite
            return;
        }
    }
    worker.join();
    EXPECT_GT(ctx.calls.load(), 0);
    EXPECT_EQ(ctx.errors.load(), 0);
    zsr_destroy(r);
}

TEST(AbiInput, DestroyAndResizeFromCallbackAreStateErrors) {
    struct Ctx {
        zsr_renderer* r = nullptr;
        int calls = 0;
        zsr_status resize = ZSR_OK, recover = ZSR_OK, frame = ZSR_OK;
        std::string destroyError;
    } ctx;
    zsr_renderer* r = makeRenderer(
        [](const zsr_request*, void* u) {
            auto* c = static_cast<Ctx*>(u);
            if (c->calls++ != 0) return;
            c->resize = zsr_resize(c->r, 320, 200, 1.0f);
            c->recover = zsr_recover(c->r);
            c->frame = zsr_render_frame(c->r, 0);
            zsr_destroy(c->r);  // logged no-op
            c->destroyError = zsr_last_error();
        },
        &ctx);
    ASSERT_NE(r, nullptr);
    ctx.r = r;
    ASSERT_EQ(send(r, ev(ZSR_PTR_MOVE, 300.0f, 300.0f)), ZSR_OK);
    ASSERT_EQ(zsr_render_frame(r, 1'000'000'000LL), ZSR_OK) << zsr_last_error();
    ASSERT_GE(ctx.calls, 1);
    EXPECT_EQ(ctx.resize, ZSR_ERR_STATE);
    EXPECT_EQ(ctx.recover, ZSR_ERR_STATE);
    EXPECT_EQ(ctx.frame, ZSR_ERR_STATE);
    EXPECT_NE(ctx.destroyError.find("callback"), std::string::npos) << ctx.destroyError;
    // Still alive and usable.
    EXPECT_EQ(zsr_render_frame(r, 1'016'000'000LL), ZSR_OK) << zsr_last_error();
    zsr_destroy(r);
}

TEST(AbiInput, RejectsBadEvent) {
    zsr_renderer* r = makeRenderer(nullptr, nullptr);
    ASSERT_NE(r, nullptr);
    zsr_pointer_event e = ev(ZSR_PTR_MOVE, 10.0f, 10.0f);
    e.kind = 0;
    EXPECT_EQ(zsr_pointer(r, &e), ZSR_ERR_INVALID_ARG);
    e = ev(ZSR_PTR_MOVE, std::numeric_limits<float>::quiet_NaN(), 10.0f);
    EXPECT_EQ(zsr_pointer(r, &e), ZSR_ERR_INVALID_ARG);
    e = ev(ZSR_PTR_DOWN, 10.0f, std::numeric_limits<float>::infinity());
    EXPECT_EQ(zsr_pointer(r, &e), ZSR_ERR_INVALID_ARG);
    e = ev(ZSR_PTR_MOVE, 10.0f, 10.0f);
    e.struct_size = sizeof e - 4;
    EXPECT_EQ(zsr_pointer(r, &e), ZSR_ERR_INVALID_ARG);
    EXPECT_NE(std::string(zsr_last_error()), "");
    // Manipulation: finite values and scale > 0.
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    EXPECT_EQ(zsr_manipulation(r, nan, 0, 10, 10), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_manipulation(r, 0.0f, 0, 10, 10), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_manipulation(r, -1.0f, 0, 10, 10), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_manipulation(r, 1.0f, inf, 10, 10), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_manipulation(r, 1.0f, 0, nan, 10), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_manipulation(r, 1.0f, 0, 10, inf), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_manipulation(r, 1.5f, 3.0f, 10, 10), ZSR_OK) << zsr_last_error();
    // Keys: a virtual-key code in [1, 254] and known modifier bits.
    EXPECT_EQ(zsr_key(r, 0, 1, 0), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_key(r, 256, 1, 0), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_key(r, -5, 1, 0), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_key(r, 0x27, 1, 0x80u), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_key(r, 0x27, 1, ZSR_MOD_SHIFT), ZSR_OK) << zsr_last_error();
    EXPECT_EQ(zsr_manipulation(nullptr, 1.0f, 0, 0, 0), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_key(nullptr, 0x27, 1, 0), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_render_frame(r, 1'000'000'000LL), ZSR_OK);
    zsr_destroy(r);
}

TEST(AbiInput, FloodStaysBoundedAndKeepsPresses) {
    Recorder rec;
    zsr_renderer* r = makeRenderer([](const zsr_request* q, void* u) { static_cast<Recorder*>(u)->add(q); }, &rec);
    ASSERT_NE(r, nullptr);
    ASSERT_EQ(zsr_set_view(r, 0, 0.5e6, 0), ZSR_OK);
    ASSERT_EQ(zsr_render_frame(r, 1'000'000'000LL), ZSR_OK);
    // A drag whose 20000 MOVEs arrive between two frames: the queue drops the oldest MOVEs, never the DOWN or the UP.
    const float y = static_cast<float>(kH) - 20.0f;  // in the waterfall
    ASSERT_EQ(send(r, ev(ZSR_PTR_DOWN, 100.0f, y, 0)), ZSR_OK);
    for (int i = 1; i <= 20000; ++i)
        ASSERT_EQ(send(r, ev(ZSR_PTR_MOVE, 100.0f + 100.0f * i / 20000, y, i * 10)), ZSR_OK);
    ASSERT_EQ(send(r, ev(ZSR_PTR_UP, 200.0f, y, 2'000'000)), ZSR_OK);
    for (int i = 1; i <= 60; ++i) ASSERT_EQ(zsr_render_frame(r, 1'000'000'000LL + i * 16'000'000LL), ZSR_OK);
    zsr_request last{};
    bool grab = false, crossAfter = false;
    for (const zsr_request& q : rec.reqs) {
        if (q.kind == ZSR_REQ_VIEW) last = q;
        if (q.kind == ZSR_REQ_CURSOR && q.a == static_cast<double>(ZSR_CURSOR_GRAB)) grab = true;
        if (q.kind == ZSR_REQ_CURSOR && q.a == static_cast<double>(ZSR_CURSOR_CROSS) && grab) crossAfter = true;
    }
    EXPECT_NEAR(last.a, -100.0 * 0.5e6 / kW, 1.0) << "the whole drag (DOWN at 100, UP at 200) applied";
    EXPECT_TRUE(crossAfter) << "the UP ended the drag";
    zsr_destroy(r);
}
