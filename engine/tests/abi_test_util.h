// SPDX-License-Identifier: GPL-3.0-or-later
// Helpers shared by the C ABI test executables.
#pragma once
#include <gtest/gtest.h>
#include <zeesdr/abi/zeesdr_engine.h>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <vector>
#include <json.hpp>

namespace abitest {

namespace fs = std::filesystem;

// UTF-8 bytes of a path, as the ABI expects them.
inline std::string u8(const fs::path& p) {
    std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

// Temp directory whose name contains non-ASCII characters (Latin-1 and CJK): "zeesdr_tëst_用户_<tag>_<stamp>".
inline fs::path unicodeTempDir(const char* tag) {
    auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    std::u8string name = u8"zeesdr_tëst_用户_";
    for (char c : std::string(tag) + "_" + std::to_string(stamp)) name.push_back(static_cast<char8_t>(c));
    return fs::temp_directory_path() / fs::path(name);
}

// Calls a (buf, cap, needed) function twice (size query, then fetch) and parses the result.
template <class F>
nlohmann::json fetchJson(F f) {
    size_t needed = 0;
    EXPECT_EQ(f(nullptr, 0, &needed), ZSE_ERR_BUFFER_TOO_SMALL);
    std::string buf(needed, 'x');
    EXPECT_EQ(f(buf.data(), buf.size(), &needed), ZSE_OK) << zse_last_error();
    EXPECT_EQ(buf.size(), needed);
    return nlohmann::json::parse(buf.c_str());
}

// Records events delivered to the ABI callback. Installs itself as the callback; the destructor clears it (which
// waits until an in-flight invocation has returned).
class Recorder {
public:
    struct Event {
        zse_event_type type;
        std::string owner;
        nlohmann::json payload;
    };
    using Handler = std::function<void(const Event&)>;

    // onEvent (optional) runs on the dispatcher thread before an event is recorded. It is fixed at construction,
    // before the callback is installed, so the dispatcher never reads it while it is being assigned.
    explicit Recorder(Handler onEvent = {}) : onEvent_(std::move(onEvent)) {
        EXPECT_EQ(zse_set_event_callback(&Recorder::cb, this), ZSE_OK);
    }
    ~Recorder() { zse_set_event_callback(nullptr, nullptr); }

    // Waits until an event matching pred has been recorded; returns it (type 0 on timeout).
    Event waitFor(std::function<bool(const Event&)> pred, std::chrono::milliseconds timeout = std::chrono::seconds(5)) {
        std::unique_lock<std::mutex> lk(m_);
        Event found{};
        cv_.wait_for(lk, timeout, [&] {
            for (auto& e : events_)
                if (pred(e)) { found = e; return true; }
            return false;
        });
        return found;
    }
    std::vector<Event> snapshot() {
        std::lock_guard<std::mutex> lk(m_);
        return events_;
    }

private:
    static void cb(zse_event_type type, const char* owner, const char* payload, void* user) {
        auto* self = static_cast<Recorder*>(user);
        Event e{type, owner ? owner : "", nlohmann::json::parse(payload ? payload : "null", nullptr, false)};
        if (self->onEvent_) self->onEvent_(e);
        {
            std::lock_guard<std::mutex> lk(self->m_);
            self->events_.push_back(std::move(e));
        }
        self->cv_.notify_all();
    }
    const Handler onEvent_;
    std::mutex m_;
    std::condition_variable cv_;
    std::vector<Event> events_;
};

}  // namespace abitest
