// SPDX-License-Identifier: GPL-3.0-or-later
#include <zeesdr/events/event_bus.h>

#include <utils/flog.h>

namespace zeesdr {

namespace {

// s with every byte that does not start a well-formed UTF-8 sequence (RFC 3629: no overlongs, surrogates or code
// points above U+10FFFF) replaced by U+FFFD. Returns s unchanged (no copy work beyond the scan) when it is valid.
std::string sanitizeUtf8(const std::string& s) {
    std::string out;
    bool changed = false;
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = 0;
        unsigned char lo = 0x80, hi = 0xBF;  // allowed range of the second byte
        if (c < 0x80) len = 1;
        else if (c >= 0xC2 && c <= 0xDF) len = 2;
        else if (c >= 0xE0 && c <= 0xEF) {
            len = 3;
            if (c == 0xE0) lo = 0xA0;
            if (c == 0xED) hi = 0x9F;
        }
        else if (c >= 0xF0 && c <= 0xF4) {
            len = 4;
            if (c == 0xF0) lo = 0x90;
            if (c == 0xF4) hi = 0x8F;
        }
        bool ok = len != 0 && i + len <= s.size();
        for (size_t k = 1; ok && k < len; k++) {
            const unsigned char b = static_cast<unsigned char>(s[i + k]);
            ok = k == 1 ? (b >= lo && b <= hi) : (b >> 6) == 0x2;
        }
        if (!ok) {
            if (!changed) out.assign(s, 0, i);
            changed = true;
            out += "\xEF\xBF\xBD";
            i += 1;
            continue;
        }
        if (changed) out.append(s, i, len);
        i += len;
    }
    return changed ? out : s;
}

}  // namespace

void EventBus::emit(zse_event_type type, const std::string& owner, const std::string& payloadJson) {
    try {
        Event ev{type, sanitizeUtf8(owner), sanitizeUtf8(payloadJson)};
        size_t warnQueued = 0;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            if (!running_ || cb_ == nullptr) return;
            if (queue_.size() >= kMaxQueued) {
                if (!overflowWarned_) {
                    overflowWarned_ = true;
                    warnQueued = queue_.size();
                }
                ++dropped_;  // reported by run() as ZSE_EVT_EVENTS_DROPPED once there is room
            }
            else {
                overflowWarned_ = false;
                queue_.push_back(std::move(ev));
            }
        }
        if (warnQueued != 0) {
            // Outside mtx_: flog forwards warnings as ZSE_EVT_LOG events, which takes mtx_ again.
            flog::warn("Event queue full ({0} events), dropping events until the callback catches up", warnQueued);
            return;
        }
        cv_.notify_one();
    }
    catch (...) {
        flog::error("EventBus::emit: could not queue event {0}", (int)type);
    }
}

void EventBus::emit(zse_event_type type, const std::string& owner, const char* payloadJson) {
    try {
        emit(type, owner, std::string(payloadJson ? payloadJson : "{}"));
    }
    catch (...) {
        flog::error("EventBus::emit: could not queue event {0}", (int)type);
    }
}

void EventBus::emit(zse_event_type type, const std::string& owner, const nlohmann::json& payload) {
    try {
        emit(type, owner, payload.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
    }
    catch (...) {
        flog::error("EventBus::emit: could not serialise event {0}", (int)type);
    }
}

void EventBus::setCallback(zse_event_cb cb, void* user) {
    std::unique_lock<std::mutex> lk(mtx_);
    cb_ = cb;
    user_ = user;
    if (std::this_thread::get_id() == threadId_) return;  // inside the callback: it returns after us
    // Wait for invocations of the old callback that had already started
    const uint64_t target = started_;
    doneCv_.wait(lk, [&] { return finished_ >= target; });
}

void EventBus::start() {
    std::lock_guard<std::mutex> lk(mtx_);
    if (running_) return;
    running_ = true;
    stopping_ = false;
    thread_ = std::thread(&EventBus::run, this);
    threadId_ = thread_.get_id();
}

void EventBus::stop() {
    std::thread t;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (!running_ || stopping_) return;
        stopping_ = true;
        t = std::move(thread_);
    }
    cv_.notify_all();
    if (t.joinable()) t.join();
    std::lock_guard<std::mutex> lk(mtx_);
    running_ = false;
    stopping_ = false;
    threadId_ = std::thread::id();
    queue_.clear();  // events emitted after the dispatcher exited (none are expected)
    dropped_ = 0;
}

bool EventBus::onDispatcherThread() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return running_ && std::this_thread::get_id() == threadId_;
}

void EventBus::run() {
    std::unique_lock<std::mutex> lk(mtx_);
    for (;;) {
        cv_.wait(lk, [&] { return !queue_.empty() || stopping_; });
        if (queue_.empty()) break;  // stopping and drained
        Event ev = std::move(queue_.front());
        queue_.pop_front();
        if (dropped_ != 0) {
            // Room again: tell the callback how many events it missed, after everything queued before the drop
            queue_.push_back(Event{ZSE_EVT_EVENTS_DROPPED, "core", "{\"dropped\":" + std::to_string(dropped_) + "}"});
            dropped_ = 0;
        }
        zse_event_cb cb = cb_;
        void* user = user_;
        if (cb == nullptr) continue;  // callback cleared after the event was queued
        ++started_;
        lk.unlock();
        try {
            cb(ev.type, ev.owner.c_str(), ev.payload.c_str(), user);
        }
        catch (...) {
            flog::error("Event callback threw an exception; ignored");
        }
        lk.lock();
        ++finished_;
        doneCv_.notify_all();
    }
}

EventBus& events() {
    static EventBus* bus = new EventBus();  // leaked: no join at process exit
    return *bus;
}

}  // namespace zeesdr
