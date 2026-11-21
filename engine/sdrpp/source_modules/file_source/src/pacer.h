// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <chrono>
#include <cstdint>
#include <thread>

namespace zeesdr {

// ZeeSDR: holds a file playback to its own sample rate, as a live radio is. Upstream relied on the audio output to
// pace the stream, so with no output ("None") a file played as fast as the CPU allowed and a 3 s recording held minutes
// of signal. After each block the worker asks how long to wait until `samples / rate` seconds have passed since the
// start (or since the last time playback fell behind by more than a quarter second: a stall is not made up for with a
// burst). The decision is pure (sleepFor), the sleeping is not.
class Pacer {
public:
    using Clock = std::chrono::steady_clock;

    explicit Pacer(double sampleRate) : rate(sampleRate > 0 ? sampleRate : 1.0) {}

    // How long to sleep after delivering `samples` more samples, at time `now` (the first call starts the clock).
    Clock::duration sleepFor(uint64_t samples, Clock::time_point now) {
        if (!started) { started = true; origin = now; delivered = 0; }
        delivered += samples;
        const auto due = origin + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(delivered / rate));
        if (now > due + std::chrono::milliseconds(250)) {  // far behind: start counting again from here
            origin = now;
            delivered = 0;
            return Clock::duration::zero();
        }
        return due > now ? due - now : Clock::duration::zero();
    }

    void pace(uint64_t samples) {
        const auto d = sleepFor(samples, Clock::now());
        if (d > Clock::duration::zero()) { std::this_thread::sleep_for(d); }
    }

private:
    double rate;
    bool started = false;
    Clock::time_point origin{};
    uint64_t delivered = 0;
};

}  // namespace zeesdr
