// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <zeesdr/abi/zeesdr_engine.h>
#include <json.hpp>
#include <zeesdr/api.h>

namespace zeesdr {

// Queue of engine events delivered to the C ABI callback (zse_set_event_callback) on a dedicated dispatcher thread.
//
// Threading:
//  - emit() may be called from any thread, with any locks held: it only takes the bus's own mutex briefly to
//    enqueue. The callback is invoked on the dispatcher thread with no bus or engine lock held.
//  - Events are dropped (not queued) while no callback is set or the dispatcher is not running, and once the
//    queue holds kMaxQueued events (a warning is logged once per overflow episode). Overflow drops are counted: as
//    soon as the dispatcher has taken an event off the full queue, it queues one ZSE_EVT_EVENTS_DROPPED
//    (owner "core", {"dropped": N}) behind the events already waiting.
//  - setCallback(): replaces the callback. Unless called on the dispatcher thread, it waits until any invocation of
//    the previous callback that had already started has returned. Callers must not hold a lock the callback could
//    need while calling it (zse_set_event_callback releases the API mutex first).
//  - start(): starts the dispatcher thread (no-op if running). stop(): delivers every queued event (including events
//    emitted by callbacks during the drain), then joins the thread. Idempotent. Must not be called on the dispatcher
//    thread or while holding a lock the callback could need.
class ZEESDR_API EventBus {
public:
    static constexpr size_t kMaxQueued = 65536;

    // Module-facing entry point (e.g. ZSE_EVT_DEVICE_LOST / ZSE_EVT_OVERLOAD from source modules).
    // payloadJson must be a JSON object ("{}" when there is nothing to say).
    // Never throws (failures are logged and the event dropped). Invalid UTF-8 in owner or payloadJson is replaced by
    // U+FFFD, so the C callback always receives valid UTF-8.
    void emit(zse_event_type type, const std::string& owner, const std::string& payloadJson);
    void emit(zse_event_type type, const std::string& owner, const char* payloadJson);
    // Dumps payload with invalid UTF-8 strings replaced by U+FFFD (nlohmann error_handler_t::replace).
    void emit(zse_event_type type, const std::string& owner, const nlohmann::json& payload);

    void setCallback(zse_event_cb cb, void* user);
    void start();
    void stop();
    bool onDispatcherThread() const;

private:
    struct Event {
        zse_event_type type;
        std::string owner, payload;
    };
    void run();

    mutable std::mutex mtx_;
    std::condition_variable cv_;      // queue/stop changes -> dispatcher
    std::condition_variable doneCv_;  // invocation finished -> setCallback waiters
    std::deque<Event> queue_;
    zse_event_cb cb_ = nullptr;
    void* user_ = nullptr;
    bool running_ = false, stopping_ = false, overflowWarned_ = false;
    uint64_t dropped_ = 0;  // events dropped because the queue was full, not yet reported
    uint64_t started_ = 0, finished_ = 0;  // callback invocations
    std::thread thread_;
    std::thread::id threadId_;
};

// Process-wide bus (lives in zeesdr_core.dll; deliberately leaked so process exit never joins its thread).
ZEESDR_API EventBus& events();

}  // namespace zeesdr
