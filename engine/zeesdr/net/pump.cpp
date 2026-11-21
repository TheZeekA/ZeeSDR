// SPDX-License-Identifier: GPL-3.0-or-later
#include "pump.h"

#include <algorithm>
#include <chrono>
#include <thread>
#include <vector>

namespace zeesdr::net {

using namespace std::chrono;

PumpEnd pumpRing(ByteRing& ring, Connection& conn, const std::atomic<bool>* stop) {
    constexpr size_t kChunk = 64 * 1024;
    constexpr int kReadsPerSlice = 16;
    constexpr milliseconds kSlice{5};
    std::vector<uint8_t> out(std::max(kChunk - kChunk % ring.unit(), ring.unit()));
    uint8_t discard[4096];
    bool peerDone = false;  // the program half-closed (or its side failed): only sends from now on
    int reads = 0;
    auto sliceStart = steady_clock::now();
    // Reads (and throws away) what the program sent, within the per-slice read budget; waits up to `wait`
    auto drainInput = [&](milliseconds wait) {
        const auto now = steady_clock::now();
        if (now - sliceStart >= kSlice) {
            sliceStart = now;
            reads = 0;
        }
        if (peerDone || reads >= kReadsPerSlice) {
            if (wait.count() > 0) std::this_thread::sleep_for(wait);
            return;
        }
        reads++;
        if (conn.recvSome(discard, sizeof discard, wait) < 0 && !conn.cancelled()) peerDone = true;
    };
    while (!conn.cancelled() && !(stop && stop->load())) {
        const size_t n = ring.pop(out.data(), out.size());
        if (n > 0) {
            const auto t0 = steady_clock::now();
            if (!conn.sendAll(out.data(), n)) {
                if (conn.cancelled()) break;
                return steady_clock::now() - t0 >= milliseconds(2500) ? PumpEnd::Stalled : PumpEnd::Closed;
            }
            drainInput(milliseconds(0));
        }
        else drainInput(kSlice);
    }
    return PumpEnd::Stopped;
}

}  // namespace zeesdr::net
