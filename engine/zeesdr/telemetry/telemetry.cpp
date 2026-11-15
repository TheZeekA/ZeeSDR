// SPDX-License-Identifier: GPL-3.0-or-later
#include <zeesdr/telemetry/telemetry.h>

#include <utils/flog.h>
#include <zeesdr/events/event_bus.h>

namespace zeesdr {

Telemetry::Telemetry(Sink sink, Clock clock, std::chrono::milliseconds minInterval, bool startFlusher)
    : sink_(std::move(sink)), clock_(std::move(clock)), minInterval_(minInterval) {
    if (startFlusher) {
        flusher_ = std::thread([this] {
            std::unique_lock<std::mutex> lk(threadMtx_);
            while (!stop_) {
                cv_.wait_for(lk, std::chrono::milliseconds(20), [this] { return stop_; });
                if (stop_) { break; }
                lk.unlock();
                pump();
                lk.lock();
            }
        });
    }
}

Telemetry::~Telemetry() { stopThread(); }

void Telemetry::stopThread() {
    std::thread t;
    {
        std::lock_guard<std::mutex> lk(threadMtx_);
        stop_ = true;
        t = std::move(flusher_);
    }
    cv_.notify_all();
    if (t.joinable() && t.get_id() != std::this_thread::get_id()) { t.join(); }
    else if (t.joinable()) { t.detach(); }  // stopFlusher from the sink on the flusher thread: never self-join
}

void Telemetry::stopFlusher() {
    stopThread();
    pumpImpl(true);
    // A delivery another thread started may still hold outbox entries: wait until it has handed them all over, so
    // every value reaches the sink before the caller goes on (Engine::shutdown then drains the event queue).
    waitDelivered();
}

void Telemetry::waitDelivered() {
    std::unique_lock<std::mutex> lk(mtx_);
    const uint64_t target = queued_;  // only what was queued so far: a steady stream of new values cannot starve us
    deliveredCv_.wait(lk, [&] { return delivered_ >= target; });
}

void Telemetry::emitLocked(const std::string& owner, const std::string& key, Entry& e, nlohmann::json value,
                           std::chrono::steady_clock::time_point t) {
    e.lastEmitted = value;
    e.lastEmit = t;
    e.hasPending = false;
    e.pending = nullptr;
    outbox_.push_back({owner, key, std::move(value)});
    ++queued_;
}

void Telemetry::publishImpl(const std::string& owner, const std::string& key, nlohmann::json value, bool now) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        auto oit = owners_.find(owner);
        if (oit == owners_.end()) {
            if (value.is_null()) { return; }  // nothing to make unavailable
            oit = owners_.emplace(owner, std::map<std::string, Entry>{}).first;
        }
        auto kit = oit->second.find(key);
        const auto t = clock_();
        if (kit == oit->second.end()) {
            if (value.is_null()) { return; }
            Entry& e = oit->second[key];
            e.current = value;
            emitLocked(owner, key, e, std::move(value), t);  // first value: at once
        }
        else {
            Entry& e = kit->second;
            e.current = value;
            if (value == e.lastEmitted) {
                e.hasPending = false;  // the sink already shows this value
                e.pending = nullptr;
            }
            else if (now || t - e.lastEmit >= minInterval_) {
                emitLocked(owner, key, e, std::move(value), t);
            }
            else {
                e.hasPending = true;
                e.pending = std::move(value);
            }
        }
    }
    deliver();
}

void Telemetry::publish(const std::string& owner, const std::string& key, nlohmann::json value) {
    publishImpl(owner, key, std::move(value), false);
}

void Telemetry::publishNow(const std::string& owner, const std::string& key, nlohmann::json value) {
    publishImpl(owner, key, std::move(value), true);
}

nlohmann::json Telemetry::snapshot(const std::string& owner) const {
    nlohmann::json out = nlohmann::json::object();
    std::lock_guard<std::mutex> lk(mtx_);
    auto oit = owners_.find(owner);
    if (oit == owners_.end()) { return out; }
    for (const auto& [key, e] : oit->second) {
        if (!e.current.is_null()) { out[key] = e.current; }
    }
    return out;
}

bool Telemetry::hasOwner(const std::string& owner) const {
    std::lock_guard<std::mutex> lk(mtx_);
    return owners_.count(owner) != 0;
}

void Telemetry::clearOwner(const std::string& owner) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        auto oit = owners_.find(owner);
        if (oit == owners_.end()) { return; }
        for (const auto& [key, e] : oit->second) {
            if (!e.lastEmitted.is_null()) {
                outbox_.push_back({owner, key, nullptr});
                ++queued_;
            }
        }
        owners_.erase(oit);
    }
    deliver();
}

void Telemetry::pump() { pumpImpl(false); }

void Telemetry::pumpImpl(bool all) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        const auto t = clock_();
        for (auto& [owner, keys] : owners_) {
            for (auto& [key, e] : keys) {
                if (e.hasPending && (all || t - e.lastEmit >= minInterval_)) {
                    nlohmann::json v = std::move(e.pending);
                    emitLocked(owner, key, e, std::move(v), t);
                }
            }
        }
    }
    deliver();
}

void Telemetry::deliver() {
    std::unique_lock<std::mutex> lk(mtx_);
    if (delivering_) { return; }  // the active deliverer picks up what we queued, in order
    delivering_ = true;
    while (!outbox_.empty()) {
        Out o = std::move(outbox_.front());
        outbox_.pop_front();
        lk.unlock();
        try {
            if (sink_) { sink_(o.owner, o.key, o.value); }
        }
        catch (const std::exception& e) {
            flog::error("Telemetry sink failed for {0}/{1}: {2}", o.owner, o.key, e.what());
        }
        catch (...) {
            flog::error("Telemetry sink failed for {0}/{1}", o.owner, o.key);
        }
        lk.lock();
        ++delivered_;  // in queue order, so delivered_ >= n means the first n queued values reached the sink
        deliveredCv_.notify_all();
    }
    delivering_ = false;
}

Telemetry& telemetry() {
    static Telemetry* t = new Telemetry([](const std::string& owner, const std::string& key, const nlohmann::json& value) {
        events().emit(ZSE_EVT_TELEMETRY, owner, nlohmann::json{{"owner", owner}, {"key", key}, {"value", value}});
    });
    return *t;
}

}  // namespace zeesdr
