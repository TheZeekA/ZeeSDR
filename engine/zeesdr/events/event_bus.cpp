// SPDX-License-Identifier: GPL-3.0-or-later
#include <zeesdr/events/event_bus.h>

#include <utils/flog.h>

namespace zeesdr {

void EventBus::emit(zse_event_type type, const std::string& owner, const std::string& payloadJson) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (!running_ || cb_ == nullptr) return;
        if (queue_.size() >= kMaxQueued) {
            if (!overflowWarned_) {
                overflowWarned_ = true;
                flog::warn("Event queue full ({0} events), dropping events until the callback catches up", queue_.size());
            }
            return;
        }
        overflowWarned_ = false;
        queue_.push_back({type, owner, payloadJson});
    }
    cv_.notify_one();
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
