// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR addition (not upstream): tells an expected end of rtlsdr_read_async (the stop handler cancelled it) from an
// unexpected one (the dongle was unplugged or the USB transfer failed). Free of librtlsdr and the engine so the
// decision can be unit-tested without hardware (engine/tests/test_rtl_sdr.cpp).
#pragma once
#include <atomic>
#include <chrono>
#include <thread>
#include <optional>
#include <string>
#include <json.hpp>

namespace zeesdr {

// What the worker passes to zeesdr::reportSourceLost: the message and the extra DEVICE_LOST payload keys.
struct DeviceLossReport {
    std::string message;
    nlohmann::json extra;  // {"code": <rtlsdr_read_async return value>}
};

inline const char* deviceLostMessage() {
    return "The RTL-SDR stopped sending samples. It was probably unplugged, or the USB connection failed. "
           "Check the cable, then stop and start again.";
}

// One per source module. Order of use:
//  - start, before the worker thread is created: arm();
//  - stop handler (also on shutdown and module deletion), BEFORE rtlsdr_cancel_async: beginStop();
//  - worker, after rtlsdr_read_async returned: readEnded(ret) -> a report only if beginStop() was not called.
// beginStop() happens-before the cancel that makes read_async return, so a cancelled read always sees it; a read that
// ends on its own before beginStop() is a real loss even if a stop follows (the engine then ignores the report as stale).
class ReadEndGate {
public:
    void arm() { stopping_.store(false); }
    void beginStop() { stopping_.store(true); }
    bool stopRequested() const { return stopping_.load(); }  // worker: checked before it starts reading
    std::optional<DeviceLossReport> readEnded(int ret) const {
        if (stopping_.load()) { return std::nullopt; }
        return DeviceLossReport{deviceLostMessage(), nlohmann::json{{"code", ret}}};
    }

private:
    std::atomic<bool> stopping_{false};
};

// librtlsdr's rtlsdr_cancel_async only acts while the read is RUNNING (it returns -2 and does nothing before
// rtlsdr_read_async has set that state, e.g. while the worker is still in rtlsdr_reset_buffer), so a stop right
// after a start could cancel too early and then wait forever for the read. The stop handler calls cancel() until
// done() (the worker has left or skipped the read), sleeping `poll` in between, with no deadline: a worker that only
// reaches RUNNING late is still cancelled. onSlow() is called once when `slowAfter` has passed without done() (for a
// log line). Returns whether onSlow() was called.
template <class Cancel, class Done, class OnSlow>
bool cancelUntilDone(Cancel&& cancel, Done&& done, std::chrono::milliseconds poll, std::chrono::milliseconds slowAfter,
                     OnSlow&& onSlow) {
    const auto slowAt = std::chrono::steady_clock::now() + slowAfter;
    bool slow = false;
    while (!done()) {
        cancel();
        if (done()) { break; }
        if (!slow && std::chrono::steady_clock::now() >= slowAt) {
            slow = true;
            onSlow();
        }
        std::this_thread::sleep_for(poll);
    }
    return slow;
}

}  // namespace zeesdr
