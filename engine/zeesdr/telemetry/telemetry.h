// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <json.hpp>
#include <zeesdr/api.h>

namespace zeesdr {

// Latest live readouts (signal level, SNR, ...) per (owner, key), throttled and deduplicated on the way to a sink
// (the process-wide telemetry() feeds ZSE_EVT_TELEMETRY). A null value means "unavailable".
//
// Rules, per (owner, key):
//  - The first non-null value is emitted at once. A null for a key never published is ignored (creates nothing).
//  - A value equal to the last emitted one is not emitted again (and drops a pending value).
//  - Otherwise it is emitted at once if >= minInterval has passed since that key's last emission, else it is stored as
//    pending (replacing an older pending value) and emitted by pump() once the interval has elapsed: the final value
//    is never lost.
//  - publishNow() and clearOwner() bypass the throttle.
//
// Threading: every method may be called from any thread (also the DSP/FFT thread). State is guarded by one short
// mutex. The sink is never called under it: emissions are queued in an outbox under the mutex and delivered in queue
// order by whichever thread finds no delivery in progress (one deliverer at a time), so the sink sees every key's
// values in emission order. The sink must not call back into this Telemetry, and must not throw (it is caught and
// logged anyway).
//
// Flusher: with startFlusher, a thread calls pump() every 20 ms until stopFlusher() or destruction.
class ZEESDR_API Telemetry {
public:
    using Sink = std::function<void(const std::string& owner, const std::string& key, const nlohmann::json& value)>;
    using Clock = std::function<std::chrono::steady_clock::time_point()>;

    Telemetry(Sink sink, Clock clock = std::chrono::steady_clock::now,
              std::chrono::milliseconds minInterval = std::chrono::milliseconds(100), bool startFlusher = true);
    // Stops and joins the flusher; does NOT flush pending values (the sink may already be gone).
    ~Telemetry();
    Telemetry(const Telemetry&) = delete;
    Telemetry& operator=(const Telemetry&) = delete;

    void publish(const std::string& owner, const std::string& key, nlohmann::json value);  // null = unavailable
    // Like publish, but emitted at once (unless equal to the last emitted value); supersedes a pending value. Used for
    // the null that clears a meter when its source stops.
    void publishNow(const std::string& owner, const std::string& key, nlohmann::json value);
    nlohmann::json snapshot(const std::string& owner) const;  // {"key": value} of the latest values, without nulls; {} if unknown
    bool hasOwner(const std::string& owner) const;
    void clearOwner(const std::string& owner);  // publishes null (unthrottled) for every non-null key, forgets owner
    void pump();                                 // emits pending values whose interval elapsed

    // Stops and joins the flusher thread (idempotent), then emits every pending value regardless of its interval.
    // Engine::shutdown calls it before the event dispatcher drains. Must not be called from the sink.
    void stopFlusher();

    // Returns once every value queued before the call has been handed to the sink, also when another thread is the
    // active deliverer (whose deliver() call is the one that makes the sink calls). Used after publishNow() when the
    // values must be in the event queue before the caller emits its own event (null meters before SOURCE_STOPPED).
    // Must not be called from the sink (it would wait for itself).
    void waitDelivered();

private:
    struct Entry {
        nlohmann::json current;       // latest published value (snapshot)
        nlohmann::json lastEmitted;   // last value handed to the outbox
        std::chrono::steady_clock::time_point lastEmit{};
        bool hasPending = false;
        nlohmann::json pending;
    };
    struct Out {
        std::string owner, key;
        nlohmann::json value;
    };

    void publishImpl(const std::string& owner, const std::string& key, nlohmann::json value, bool now);
    void emitLocked(const std::string& owner, const std::string& key, Entry& e, nlohmann::json value,
                    std::chrono::steady_clock::time_point t);  // mtx_ held
    void pumpImpl(bool all);
    void deliver();       // drains outbox_ (mtx_ NOT held)
    void stopThread();

    Sink sink_;
    Clock clock_;
    std::chrono::milliseconds minInterval_;

    mutable std::mutex mtx_;  // guards owners_, outbox_, delivering_, queued_, delivered_
    std::map<std::string, std::map<std::string, Entry>> owners_;
    std::deque<Out> outbox_;
    bool delivering_ = false;
    uint64_t queued_ = 0, delivered_ = 0;  // values ever put in outbox_ / handed to the sink (in queue order)
    std::condition_variable deliveredCv_;  // delivered_ advanced (with mtx_)

    std::mutex threadMtx_;  // serialises stopThread (join); guards stop_ for cv_
    std::condition_variable cv_;
    bool stop_ = false;
    std::thread flusher_;
};

// Process-wide hub (lives in zeesdr_core.dll; constructed on first use with its flusher, deliberately leaked so no
// thread is ever joined from DllMain). Sink: ZSE_EVT_TELEMETRY, owner = owner,
// payload {"owner": .., "key": .., "value": ..}. Engine::shutdown calls stopFlusher(); the engine is one-shot per
// process, so the flusher is never restarted.
// Reserved keys: under an owner named after a VFO, "signalDbfs" and "snrDb" belong to the engine's per-VFO signal
// meter (published from the FFT thread, nulled when the source stops). Modules must not publish these keys: the engine
// would overwrite their values and null them on every stop.
ZEESDR_API Telemetry& telemetry();

// Gate for readouts a module publishes from a DSP thread under an owner named after a VFO (the radio's squelchOpen,
// rdsPS, ...). When the source stops, the engine clears every VFO owner's telemetry (all keys) before
// SOURCE_STOPPED; without the gate, a block still in the DSP pipeline could republish a stale value afterwards.
// Runs fn (which should only call telemetry().publish) and returns true while a source is streaming; returns false
// without running fn when no source is running, or when the engine's meter lock is busy at that moment (it is
// try-locked, so this never blocks: skip and retry on a later block). fn runs under the engine's meter lock: it must
// not take any lock that a thread may hold while it waits for that thread, and must not join threads.
// Lock order: the caller's own locks -> meter lock -> Telemetry -> EventBus.
ZEESDR_API bool publishIfStreaming(const std::function<void()>& fn);

}  // namespace zeesdr
