// SPDX-License-Identifier: GPL-3.0-or-later
// Throttled forwarding of flog warnings/errors (ZSE_EVT_LOG).
#pragma once
#include <zeesdr/api.h>
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

namespace zeesdr {

// s cut to at most maxBytes without splitting a UTF-8 sequence.
ZEESDR_API std::string truncateUtf8(const std::string& s, size_t maxBytes);

// Forwards TYPE_WARNING / TYPE_ERROR lines to a sink through a token bucket (ratePerSec, burst). Dropped lines are
// counted and reported as `suppressed` with the next forwarded one. Thread-safe; the sink runs outside the lock; a
// call made from inside the sink (on the same thread) is ignored, so a log emitted while forwarding cannot recurse.
class ZEESDR_API LogForwarder {
public:
    using Sink = std::function<void(const std::string& level, const std::string& message, uint64_t suppressed)>;
    using Clock = std::function<std::chrono::steady_clock::time_point()>;

    LogForwarder(Sink sink, Clock clock = std::chrono::steady_clock::now, double ratePerSec = 10.0, int burst = 20);
    void onLog(int flogType, const std::string& message);

private:
    Sink sink_;
    Clock clock_;
    double rate_;
    double burst_;
    std::mutex mtx_;
    double tokens_;
    std::chrono::steady_clock::time_point last_;
    uint64_t suppressed_ = 0;
};

}  // namespace zeesdr
