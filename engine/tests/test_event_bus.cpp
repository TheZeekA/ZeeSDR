// SPDX-License-Identifier: GPL-3.0-or-later
// EventBus::emit must never throw and must only deliver valid UTF-8, whatever a module passes in.
#include <gtest/gtest.h>
#include <zeesdr/events/event_bus.h>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <vector>
#include <json.hpp>

namespace {

struct Captured {
    std::mutex m;
    std::condition_variable cv;
    std::vector<std::pair<std::string, std::string>> events;  // owner, payload

    static void cb(zse_event_type, const char* owner, const char* payload, void* user) {
        auto* self = static_cast<Captured*>(user);
        std::lock_guard<std::mutex> lk(self->m);
        self->events.emplace_back(owner, payload);
        self->cv.notify_all();
    }
    bool waitFor(size_t n) {
        std::unique_lock<std::mutex> lk(m);
        return cv.wait_for(lk, std::chrono::seconds(5), [&] { return events.size() >= n; });
    }
};

const std::string kBad = std::string("dev\xff\xfe") + "ice";  // not valid UTF-8
const std::string kReplacement = "\xEF\xBF\xBD";              // U+FFFD

}  // namespace

TEST(EventBus, StringPayloadAndOwnerWithInvalidUtf8AreSanitised) {
    zeesdr::EventBus bus;
    Captured cap;
    bus.setCallback(&Captured::cb, &cap);
    bus.start();
    std::string payload = "{\"message\":\"" + kBad + "\"}";
    EXPECT_NO_THROW(bus.emit(ZSE_EVT_DEVICE_LOST, kBad, payload));
    ASSERT_TRUE(cap.waitFor(1));
    bus.stop();

    const auto& [owner, text] = cap.events[0];
    EXPECT_NE(owner.find(kReplacement), std::string::npos) << owner;
    auto j = nlohmann::json::parse(text, nullptr, false);  // parse() rejects invalid UTF-8
    ASSERT_FALSE(j.is_discarded()) << text;
    EXPECT_EQ(j["message"].get<std::string>(), "dev" + kReplacement + kReplacement + "ice");
}

TEST(EventBus, JsonPayloadWithInvalidUtf8DoesNotThrow) {
    zeesdr::EventBus bus;
    Captured cap;
    bus.setCallback(&Captured::cb, &cap);
    bus.start();
    EXPECT_NO_THROW(bus.emit(ZSE_EVT_DEVICE_LOST, "RTL-SDR", nlohmann::json{{"message", kBad}}));
    EXPECT_NO_THROW(bus.emit(ZSE_EVT_OVERLOAD, "RTL-SDR", "{}"));  // const char* still works
    ASSERT_TRUE(cap.waitFor(2));
    bus.stop();

    auto j = nlohmann::json::parse(cap.events[0].second, nullptr, false);
    ASSERT_FALSE(j.is_discarded()) << cap.events[0].second;
    EXPECT_NE(j["message"].get<std::string>().find(kReplacement), std::string::npos);
    EXPECT_EQ(cap.events[1].second, "{}");
}

TEST(EventBus, ValidUtf8IsUnchanged) {
    zeesdr::EventBus bus;
    Captured cap;
    bus.setCallback(&Captured::cb, &cap);
    bus.start();
    const std::string owner = "Gerät \xE7\x94\xA8\xE6\x88\xB7 \xF0\x9F\x93\xBB";  // Latin-1, CJK, 4-byte emoji
    const std::string payload = "{\"message\":\"" + owner + "\"}";
    bus.emit(ZSE_EVT_DEVICE_LOST, owner, payload);
    ASSERT_TRUE(cap.waitFor(1));
    bus.stop();
    EXPECT_EQ(cap.events[0].first, owner);
    EXPECT_EQ(cap.events[0].second, payload);
}

// When the queue overflows, events are dropped; once there is room again exactly one ZSE_EVT_EVENTS_DROPPED
// {"dropped": N} is delivered, after every event that was queued before the drop, so the UI can resync.
TEST(EventBus, OverflowDeliversOneEventsDroppedAfterTheQueuedEvents) {
    struct Slow {
        std::mutex m;
        std::condition_variable cv;
        bool entered = false, release = false;
        std::vector<std::pair<zse_event_type, std::string>> events;
        static void cb(zse_event_type type, const char*, const char* payload, void* user) {
            auto* self = static_cast<Slow*>(user);
            std::unique_lock<std::mutex> lk(self->m);
            self->events.emplace_back(type, payload);
            self->entered = true;
            self->cv.notify_all();
            self->cv.wait(lk, [&] { return self->release; });  // the first call blocks until released
        }
    } slow;
    zeesdr::EventBus bus;
    bus.setCallback(&Slow::cb, &slow);
    bus.start();
    bus.emit(ZSE_EVT_SETTING_CHANGED, "first", "{}");
    {
        std::unique_lock<std::mutex> lk(slow.m);
        ASSERT_TRUE(slow.cv.wait_for(lk, std::chrono::seconds(5), [&] { return slow.entered; }));
    }
    // The dispatcher is stuck in the callback: fill the queue and overflow it by 100
    const size_t extra = 100;
    for (size_t i = 0; i < zeesdr::EventBus::kMaxQueued + extra; i++) bus.emit(ZSE_EVT_SETTING_CHANGED, "o", "{}");
    {
        std::lock_guard<std::mutex> lk(slow.m);
        slow.release = true;
    }
    slow.cv.notify_all();
    bus.stop();  // drains everything

    ASSERT_EQ(slow.events.size(), 1 + zeesdr::EventBus::kMaxQueued + 1);
    size_t dropped = 0;
    for (size_t i = 0; i + 1 < slow.events.size(); i++) {
        if (slow.events[i].first == ZSE_EVT_EVENTS_DROPPED) dropped++;
    }
    EXPECT_EQ(dropped, 0u) << "only one EVENTS_DROPPED, after the queued events";
    EXPECT_EQ(slow.events.back().first, ZSE_EVT_EVENTS_DROPPED);
    auto j = nlohmann::json::parse(slow.events.back().second, nullptr, false);
    EXPECT_EQ(j["dropped"], extra);
}
