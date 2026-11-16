// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR addition (not upstream): detects ADC overload in the RTL-SDR sample stream.
// Header-only and free of librtlsdr/engine dependencies so it can be unit-tested (engine/tests/test_rtl_sdr.cpp).
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace zeesdr {

// Counts samples at full scale (an 8-bit I or Q value of 0 or 255) in windows of about 100 ms. A window is
// "overloaded" when more than 1% of its samples are clipped. process() returns a report only when the state worth
// telling the user changes or is renewed:
//  - overloaded: at most once per second while the overload lasts;
//  - cleared: once, after the overload has been absent for 3 consecutive windows (300 ms), so a signal that flickers
//    around the limit does not flood the event queue.
// takeWindowFraction() additionally hands out every completed window's fraction once (overloadFraction telemetry).
// Not thread-safe: one instance belongs to the sample worker.
class OverloadMeter {
public:
    struct Report {
        bool overloaded;
        double fraction;  // clipped samples / samples in the window just evaluated
    };

    static constexpr double kWindowSeconds = 0.1;
    static constexpr double kThreshold = 0.01;
    static constexpr double kMinRepeatSeconds = 1.0;
    static constexpr int kCleanWindowsToClear = 3;

    void reset(double sampleRate) {
        double w = sampleRate * kWindowSeconds;
        windowSamples_ = (w >= 1.0 && w < 4e9) ? static_cast<uint64_t>(w) : 1;
        total_ = clipped_ = 0;
        cleanWindows_ = 0;
        active_ = false;
        haveLast_ = false;
        lastReport_ = 0;
        windowFraction_.reset();
    }

    // ZeeSDR: the clipped fraction of the last completed window, once per window (nullopt until the next
    // window completes), for the overloadFraction telemetry. Independent of the reports process() returns.
    std::optional<double> takeWindowFraction() {
        std::optional<double> f = windowFraction_;
        windowFraction_.reset();
        return f;
    }

    // buf: interleaved unsigned 8-bit I/Q as delivered by librtlsdr; len in bytes. nowSeconds: any monotonic clock.
    std::optional<Report> process(const uint8_t* buf, size_t len, double nowSeconds) {
        const size_t pairs = len / 2;
        uint64_t clip = 0;
        for (size_t i = 0; i < pairs; i++) {
            const uint8_t a = buf[2 * i], b = buf[2 * i + 1];
            clip += (a == 0 || a == 255 || b == 0 || b == 255);
        }
        clipped_ += clip;
        total_ += pairs;
        if (total_ < windowSamples_) { return std::nullopt; }

        const double fraction = static_cast<double>(clipped_) / static_cast<double>(total_);
        total_ = clipped_ = 0;
        windowFraction_ = fraction;

        if (fraction > kThreshold) {
            cleanWindows_ = 0;
            if (!haveLast_ || nowSeconds - lastReport_ >= kMinRepeatSeconds) {
                haveLast_ = true;
                lastReport_ = nowSeconds;
                active_ = true;
                return Report{true, fraction};
            }
            return std::nullopt;
        }
        cleanWindows_ = std::min(cleanWindows_ + 1, 1000);
        if (active_ && cleanWindows_ >= kCleanWindowsToClear) {
            active_ = false;
            return Report{false, fraction};
        }
        return std::nullopt;
    }

private:
    uint64_t windowSamples_ = 1, total_ = 0, clipped_ = 0;
    int cleanWindows_ = 0;
    bool active_ = false, haveLast_ = false;
    double lastReport_ = 0;
    std::optional<double> windowFraction_;  // completed window not yet taken
};

}  // namespace zeesdr
