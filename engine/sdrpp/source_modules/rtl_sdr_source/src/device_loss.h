// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR addition (not upstream): tells an expected end of rtlsdr_read_async (the stop handler cancelled it) from an
// unexpected one (the dongle was unplugged or the USB transfer failed). Free of librtlsdr and the engine so the
// decision can be unit-tested without hardware (engine/tests/test_rtl_sdr.cpp).
#pragma once
#include <atomic>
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
    std::optional<DeviceLossReport> readEnded(int ret) const {
        if (stopping_.load()) { return std::nullopt; }
        return DeviceLossReport{deviceLostMessage(), nlohmann::json{{"code", ret}}};
    }

private:
    std::atomic<bool> stopping_{false};
};

}  // namespace zeesdr
