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
