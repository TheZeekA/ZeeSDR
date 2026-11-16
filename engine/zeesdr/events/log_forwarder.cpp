// SPDX-License-Identifier: GPL-3.0-or-later
#include <zeesdr/events/log_forwarder.h>

#include <algorithm>
#include <utils/flog.h>

namespace zeesdr {

namespace {
thread_local bool inForwarder = false;
}

std::string truncateUtf8(const std::string& s, size_t maxBytes) {
    if (s.size() <= maxBytes) return s;
    size_t n = maxBytes;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) n--;  // s[n] is a continuation byte: back up
    return s.substr(0, n);
}

LogForwarder::LogForwarder(Sink sink, Clock clock, double ratePerSec, int burst)
    : sink_(std::move(sink)), clock_(std::move(clock)), rate_(ratePerSec), burst_(burst), tokens_(burst), last_(clock_()) {}

void LogForwarder::onLog(int flogType, const std::string& message) {
    if (flogType != flog::TYPE_WARNING && flogType != flog::TYPE_ERROR) return;
    if (inForwarder) return;
    uint64_t suppressed = 0;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        const auto now = clock_();
        if (now > last_) {
            tokens_ = std::min(burst_, tokens_ + std::chrono::duration<double>(now - last_).count() * rate_);
            last_ = now;
        }
        if (tokens_ < 1.0) {
            ++suppressed_;
            return;
        }
        tokens_ -= 1.0;
        suppressed = suppressed_;
        suppressed_ = 0;
    }
    inForwarder = true;
    try {
        sink_(flogType == flog::TYPE_ERROR ? "error" : "warning", message, suppressed);
    }
    catch (...) {
    }
    inForwarder = false;
}

}  // namespace zeesdr
