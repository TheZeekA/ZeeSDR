// SPDX-License-Identifier: GPL-3.0-or-later
// Telemetry hub (throttle/dedupe/snapshot/clear) with a fake clock and no flusher thread, and the per-VFO signal
// meter (port of ImGui::WaterFall::calculateVFOSignalInfo).
#include <gtest/gtest.h>
#include <zeesdr/telemetry/signal_meter.h>
#include <zeesdr/telemetry/telemetry.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace zeesdr;
using namespace std::chrono_literals;
using nlohmann::json;

namespace {

struct Emitted {
    std::string owner, key;
    json value;
};

// Telemetry with a fake clock and no flusher; every emission lands in `got`.
struct Fixture {
    std::chrono::steady_clock::time_point now = std::chrono::steady_clock::time_point(1h);
    std::vector<Emitted> got;
    Telemetry t{[this](const std::string& o, const std::string& k, const json& v) { got.push_back({o, k, v}); },
                [this] { return now; }, 100ms, false};
};

}  // namespace

TEST(Telemetry, FirstValueEmittedImmediately) {
    Fixture f;
    f.t.publish("Radio", "signalDbfs", -42.5);
    ASSERT_EQ(f.got.size(), 1u);
    EXPECT_EQ(f.got[0].owner, "Radio");
    EXPECT_EQ(f.got[0].key, "signalDbfs");
    EXPECT_EQ(f.got[0].value, json(-42.5));
    EXPECT_TRUE(f.t.hasOwner("Radio"));
}

TEST(Telemetry, ThrottledTo10HzPerKey) {
    Fixture f;
    for (int i = 0; i < 10; i++) {
        f.t.publish("Radio", "signalDbfs", -50.0 + i);
        f.now += 5ms;  // 10 publishes within 50 ms
    }
    ASSERT_EQ(f.got.size(), 1u);
    EXPECT_EQ(f.got[0].value, json(-50.0));
    f.t.pump();  // interval not elapsed yet
    EXPECT_EQ(f.got.size(), 1u);
    f.now += 100ms;
    f.t.pump();
    ASSERT_EQ(f.got.size(), 2u);
    EXPECT_EQ(f.got[1].value, json(-41.0));  // the last value is never lost
    f.t.pump();
    EXPECT_EQ(f.got.size(), 2u);  // nothing pending any more
    EXPECT_EQ(f.t.snapshot("Radio"), (json{{"signalDbfs", -41.0}}));
}

TEST(Telemetry, KeysThrottledIndependently) {
    Fixture f;
    f.t.publish("Radio", "signalDbfs", -40.0);
    f.now += 10ms;
    f.t.publish("Radio", "snrDb", 20.0);    // another key: not throttled by signalDbfs
    f.t.publish("Other", "signalDbfs", 1);  // another owner, same key
    f.t.publish("Radio", "signalDbfs", -39.0);  // throttled
    ASSERT_EQ(f.got.size(), 3u);
    EXPECT_EQ(f.got[1].key, "snrDb");
    EXPECT_EQ(f.got[2].owner, "Other");
    f.now += 90ms;  // 100 ms after signalDbfs, 90 ms after snrDb
    f.t.publish("Radio", "snrDb", 21.0);  // still throttled
    f.t.pump();
    ASSERT_EQ(f.got.size(), 4u);
    EXPECT_EQ(f.got[3].key, "signalDbfs");
    EXPECT_EQ(f.got[3].value, json(-39.0));
    f.now += 10ms;
    f.t.pump();
    ASSERT_EQ(f.got.size(), 5u);
    EXPECT_EQ(f.got[4].key, "snrDb");
    EXPECT_EQ(f.got[4].value, json(21.0));
}

TEST(Telemetry, EqualValueNotReemitted) {
    Fixture f;
    f.t.publish("Radio", "snrDb", 12.5);
    f.now += 200ms;
    f.t.publish("Radio", "snrDb", 12.5);
    EXPECT_EQ(f.got.size(), 1u);
    // A change that is reverted before the interval elapses leaves nothing to emit
    f.t.publish("Radio", "snrDb", 13.0);  // emitted (interval elapsed)
    f.now += 10ms;
    f.t.publish("Radio", "snrDb", 14.0);  // pending
    f.t.publish("Radio", "snrDb", 13.0);  // equal to the last emitted: pending dropped
    f.now += 200ms;
    f.t.pump();
    ASSERT_EQ(f.got.size(), 2u);
    EXPECT_EQ(f.got[1].value, json(13.0));
}

TEST(Telemetry, SnapshotOmitsNulls) {
    Fixture f;
    f.t.publish("Radio", "signalDbfs", -40.0);
    f.t.publish("Radio", "snrDb", 30.0);
    f.now += 200ms;
    f.t.publish("Radio", "snrDb", nullptr);
    EXPECT_EQ(f.t.snapshot("Radio"), (json{{"signalDbfs", -40.0}}));
    EXPECT_EQ(f.got.back().value, json());
    EXPECT_EQ(f.t.snapshot("nobody"), json::object());
    EXPECT_TRUE(f.t.snapshot("nobody").is_object());
    // null for a key never published creates nothing
    f.t.publish("ghost", "x", nullptr);
    EXPECT_FALSE(f.t.hasOwner("ghost"));
    EXPECT_EQ(f.got.size(), 3u);
}

TEST(Telemetry, ClearOwnerPublishesNulls) {
    Fixture f;
    f.t.publish("Radio", "signalDbfs", -40.0);
    f.t.publish("Radio", "snrDb", 30.0);
    f.t.publish("Radio", "gone", 1);
    f.now += 200ms;
    f.t.publish("Radio", "gone", nullptr);  // already null: no second null on clear
    f.now += 10ms;
    f.t.publish("Radio", "signalDbfs", -41.0);  // pending (throttled): dropped by the clear
    f.got.clear();
    f.t.clearOwner("Radio");  // unthrottled, though signalDbfs was emitted 10 ms ago
    ASSERT_EQ(f.got.size(), 2u);
    for (auto& e : f.got) {
        EXPECT_EQ(e.owner, "Radio");
        EXPECT_TRUE(e.value.is_null()) << e.key;
    }
    EXPECT_TRUE((f.got[0].key == "signalDbfs" && f.got[1].key == "snrDb") || (f.got[0].key == "snrDb" && f.got[1].key == "signalDbfs"));
    EXPECT_EQ(f.t.snapshot("Radio"), json::object());
    EXPECT_FALSE(f.t.hasOwner("Radio"));
    f.now += 1s;
    f.t.pump();
    EXPECT_EQ(f.got.size(), 2u);  // the dropped pending value does not come back
    f.t.clearOwner("Radio");     // unknown owner: nothing
    EXPECT_EQ(f.got.size(), 2u);
}

TEST(Telemetry, PublishNowIsUnthrottled) {
    Fixture f;
    f.t.publish("Radio", "signalDbfs", -40.0);
    f.now += 10ms;
    f.t.publish("Radio", "signalDbfs", -41.0);  // pending
    f.t.publishNow("Radio", "signalDbfs", nullptr);
    ASSERT_EQ(f.got.size(), 2u);
    EXPECT_TRUE(f.got[1].value.is_null());
    f.now += 1s;
    f.t.pump();
    EXPECT_EQ(f.got.size(), 2u);  // the pending value was superseded
    EXPECT_TRUE(f.t.hasOwner("Radio"));
    EXPECT_EQ(f.t.snapshot("Radio"), json::object());
}

TEST(Telemetry, StopFlusherFlushesPending) {
    Fixture f;
    f.t.publish("Radio", "signalDbfs", -40.0);
    f.t.publish("Radio", "signalDbfs", -41.0);  // pending
    f.t.stopFlusher();                          // final flush, interval or not
    ASSERT_EQ(f.got.size(), 2u);
    EXPECT_EQ(f.got[1].value, json(-41.0));
}

TEST(Telemetry, FlusherThreadEmitsPending) {
    std::mutex m;
    std::vector<json> got;
    Telemetry t([&](const std::string&, const std::string&, const json& v) {
        std::lock_guard<std::mutex> lk(m);
        got.push_back(v);
    });
    t.publish("Radio", "x", 1);
    t.publish("Radio", "x", 2);  // pending; the flusher emits it within ~100 ms
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    for (;;) {
        {
            std::lock_guard<std::mutex> lk(m);
            if (got.size() >= 2) break;
        }
        ASSERT_LT(std::chrono::steady_clock::now(), deadline) << "flusher did not emit the pending value";
        std::this_thread::sleep_for(5ms);
    }
    std::lock_guard<std::mutex> lk(m);
    EXPECT_EQ(got[1], json(2));
}

// ---- Signal meter ----------------------------------------------------------------------------------------------

TEST(SignalMeter, MatchesUpstreamFormula) {
    const uint32_t bins = 1024;
    const double span = 1e6, offset = 100e3, bw = 10e3;
    std::vector<float> fft(bins, -100.0f);
    const int carrierBin = (int)((offset / (span / 2.0)) * (double)(bins / 2) + (bins / 2));  // 614
    fft[carrierBin] = -40.0f;
    float strength = 0, snr = 0;
    ASSERT_TRUE(meter::vfoSignalInfo(fft.data(), bins, span, offset, bw, strength, snr));
    EXPECT_NEAR(strength, -40.0f, 0.01);
    EXPECT_NEAR(snr, 60.0f, 0.01);

    // Side bins: left [604, 609) (5 bins), right [620, 624) (4 bins). Raise the left ones to -90: avg = -100 + 50/9
    for (int i = 604; i < 609; i++) fft[i] = -90.0f;
    ASSERT_TRUE(meter::vfoSignalInfo(fft.data(), bins, span, offset, bw, strength, snr));
    EXPECT_NEAR(snr, 60.0 - 50.0 / 9.0, 0.01);
}

TEST(SignalMeter, EdgeVfoClampsIndices) {
    const uint32_t bins = 1024;
    const double span = 1e6, bw = 10e3;
    // One extra float past `bins` holds a sentinel: any out-of-range read would show up as +100 dB
    std::vector<float> fft(bins + 1, -100.0f);
    fft[bins] = 100.0f;
    fft[bins - 1] = -40.0f;
    float strength = 1, snr = 1;

    // Passband over the upper band edge (centre 498 kHz of a +-500 kHz band): upstream's max loop reads
    // fftLine[bins]. Indices: side [1011, 1016), passband [1016, 1023] (1027 clamped), right side empty.
    ASSERT_TRUE(meter::vfoSignalInfo(fft.data(), bins, span, 498e3, bw, strength, snr));
    EXPECT_FLOAT_EQ(strength, -40.0f);
    EXPECT_FLOAT_EQ(snr, 60.0f);

    // Entirely beyond the upper edge: no side bins -> false (upstream divides by zero), outputs untouched
    strength = 1;
    snr = 1;
    EXPECT_FALSE(meter::vfoSignalInfo(fft.data(), bins, span, 600e3, bw, strength, snr));
    EXPECT_EQ(strength, 1.0f);
    EXPECT_EQ(snr, 1.0f);

    // Entirely beyond the lower edge: likewise false
    EXPECT_FALSE(meter::vfoSignalInfo(fft.data(), bins, span, -600e3, bw, strength, snr));

    // Over the lower edge: passband [0, 7] (negative clamped), left side empty, right side [8, 12)
    std::vector<float> low(bins, -100.0f);
    low[0] = -30.0f;
    ASSERT_TRUE(meter::vfoSignalInfo(low.data(), bins, span, -498e3, bw, strength, snr));
    EXPECT_FLOAT_EQ(strength, -30.0f);
    EXPECT_FLOAT_EQ(snr, 70.0f);
}

TEST(SignalMeter, RejectsDegenerateInput) {
    std::vector<float> fft(1024, -100.0f);
    float s = 0, n = 0;
    EXPECT_FALSE(meter::vfoSignalInfo(nullptr, 1024, 1e6, 0, 10e3, s, n));
    EXPECT_FALSE(meter::vfoSignalInfo(fft.data(), 0, 1e6, 0, 10e3, s, n));
    EXPECT_FALSE(meter::vfoSignalInfo(fft.data(), 1024, 0, 0, 10e3, s, n));
    EXPECT_FALSE(meter::vfoSignalInfo(fft.data(), 1024, NAN, 0, 10e3, s, n));
    EXPECT_FALSE(meter::vfoSignalInfo(fft.data(), 1024, 1e6, INFINITY, 10e3, s, n));
    EXPECT_FALSE(meter::vfoSignalInfo(fft.data(), 1024, 1e6, 0, NAN, s, n));
}

// Fix round 1 ruling: a passband entirely outside the band returns false (no bogus reading from the edge bins), even
// though one side band still overlaps the band.
TEST(SignalMeter, PassbandOutsideBandReturnsFalse) {
    std::vector<float> fft(1024, -100.0f);
    fft[1023] = -40.0f;
    fft[0] = -40.0f;
    float s = 1, n = 1;
    EXPECT_FALSE(meter::vfoSignalInfo(fft.data(), 1024, 1e6, 507e3, 10e3, s, n));   // passband [502, 512] kHz
    EXPECT_FALSE(meter::vfoSignalInfo(fft.data(), 1024, 1e6, -507e3, 10e3, s, n));  // passband [-512, -502] kHz
    EXPECT_FALSE(meter::vfoSignalInfo(fft.data(), 1024, 1e6, 505e3, 10e3, s, n));   // lower edge exactly at +span/2
    EXPECT_EQ(s, 1.0f);
    EXPECT_EQ(n, 1.0f);
}

// Fix round 1: when another thread is the active deliverer (here: stuck inside the sink), publishNow() only queues;
// waitDelivered() returns only once the value has reached the sink.
TEST(Telemetry, WaitDeliveredWaitsForOtherDeliverer) {
    std::mutex m;
    std::condition_variable cv;
    bool inSink = false, release = false;
    std::vector<std::string> order;
    Telemetry t([&](const std::string& o, const std::string&, const json&) {
        std::unique_lock<std::mutex> lk(m);
        order.push_back(o);
        if (o == "blocker") {
            inSink = true;
            cv.notify_all();
            cv.wait_for(lk, 5s, [&] { return release; });
        }
    }, std::chrono::steady_clock::now, 100ms, false);

    std::thread deliverer([&] { t.publish("blocker", "k", 1); });
    {
        std::unique_lock<std::mutex> lk(m);
        ASSERT_TRUE(cv.wait_for(lk, 5s, [&] { return inSink; }));
    }
    t.publishNow("vfo", "signalDbfs", 1.0);  // queued behind the blocked deliverer, not delivered by this call
    {
        std::lock_guard<std::mutex> lk(m);
        EXPECT_EQ(order, (std::vector<std::string>{"blocker"}));
    }
    std::atomic<bool> waited{false};
    std::thread waiter([&] {
        t.waitDelivered();
        waited = true;
        std::lock_guard<std::mutex> lk(m);
        order.push_back("after-wait");
    });
    std::this_thread::sleep_for(50ms);
    EXPECT_FALSE(waited.load()) << "waitDelivered returned before the queued value reached the sink";
    {
        std::lock_guard<std::mutex> lk(m);
        release = true;
    }
    cv.notify_all();
    deliverer.join();
    waiter.join();
    EXPECT_EQ(order, (std::vector<std::string>{"blocker", "vfo", "after-wait"}));
}
