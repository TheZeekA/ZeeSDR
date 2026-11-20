// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR (Phase 4a, P5): with "Find it automatically" the pager decoder runs one chain per speed, and a strong signal
// can decode on more than one of them. Dedupe drops a message whose (address, function, text) was seen within the
// window. Pure; the caller serialises calls (one mutex for all chains). Remembers at most kMaxEntries messages.
#pragma once
#include <chrono>
#include <cstdint>
#include <deque>
#include <string>

namespace pocsag {

class Dedupe {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr size_t kMaxEntries = 256;

    explicit Dedupe(std::chrono::milliseconds window = std::chrono::milliseconds(2000)) : window_(window) {}

    // True when the message is new (and remembers it); false for a repeat within the window.
    bool accept(uint32_t address, int function, const std::string& text, Clock::time_point now = Clock::now()) {
        while (!seen_.empty() && now - seen_.front().when > window_) seen_.pop_front();
        for (const auto& e : seen_)
            if (e.address == address && e.function == function && e.text == text) return false;
        if (seen_.size() >= kMaxEntries) seen_.pop_front();
        seen_.push_back({ address, function, text, now });
        return true;
    }
    void clear() { seen_.clear(); }

private:
    struct Entry {
        uint32_t address;
        int function;
        std::string text;
        Clock::time_point when;
    };
    std::chrono::milliseconds window_;
    std::deque<Entry> seen_;
};

}  // namespace pocsag
