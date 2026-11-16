// SPDX-License-Identifier: GPL-3.0-or-later
// Regression test for the ZeeSDR patch in dsp/buffer/ring_buffer.h: stopWriter()/stopReader() used to set the stop
// flag without holding the condition variable's mutex, so a writer (reader) that had just evaluated the wait predicate
// missed the wakeup and blocked forever; Reshaper::doStop then joined forever (IQFrontEnd::setFFTSize hang).
// Each cycle blocks a thread in the ring buffer and stops it after a varying delay that lands around the moment the
// thread starts waiting. A lost wakeup leaves the thread blocked: the cycle counts as stuck after a deadline instead
// of hanging the test. Fails on pre-fix code: 21/2000 (writer) and 37/2000 (reader) cycles stuck, observed with the
// patch reverted (Debug build, counting every cycle with a 100 ms deadline).
#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <vector>
#include <dsp/buffer/ring_buffer.h>

namespace {

enum class Side { Writer, Reader };

// Everything the cycle's thread touches. Held by a shared_ptr captured by value, so a thread that is detached after
// the deadline (late or lost) never touches a dead stack frame; on a stuck cycle the state and the ring are leaked.
struct CycleState {
    dsp::buffer::RingBuffer<float> rb{16};  // writable = RING_BUF_SZ, maxLatency 16: a 64-sample write blocks after 16
    std::vector<float> data = std::vector<float>(64, 1.0f);
    std::atomic<bool> started{false}, done{false};
};

// Runs `cycles` block+stop+join cycles, stopping early after `maxStuck` stuck cycles. Returns the stuck count
// (cycles whose thread did not return within `deadline`).
int runCycles(Side side, int cycles, int maxStuck = 3, std::chrono::milliseconds deadline = std::chrono::seconds(2)) {
    int stuck = 0;
    for (int i = 0; i < cycles && stuck < maxStuck; i++) {
        auto st = std::make_shared<CycleState>();
        std::thread t([st, side] {
            st->started.store(true);
            if (side == Side::Writer) st->rb.write(st->data.data(), (int)st->data.size());
            else st->rb.read(st->data.data(), (int)st->data.size());  // empty: blocks at once
            st->done.store(true);
        });
        while (!st->started.load()) std::this_thread::yield();
        for (int spin = 0, n = i % 64; spin < n; spin++) std::this_thread::yield();  // sweep the stop across the wait
        if (side == Side::Writer) st->rb.stopWriter();
        else st->rb.stopReader();
        const auto until = std::chrono::steady_clock::now() + deadline;
        while (!st->done.load() && std::chrono::steady_clock::now() < until) std::this_thread::yield();
        if (st->done.load()) {
            t.join();
        } else {
            new std::shared_ptr<CycleState>(st);  // leak: the detached thread may still be blocked on st->rb
            t.detach();
            stuck++;
        }
    }
    return stuck;
}

}  // namespace

TEST(RingBufferStop, StopWriterWakesBlockedWriter) {
    EXPECT_EQ(runCycles(Side::Writer, 2000), 0) << "a writer blocked in waitUntilwritable missed stopWriter()";
}

TEST(RingBufferStop, StopReaderWakesBlockedReader) {
    EXPECT_EQ(runCycles(Side::Reader, 2000), 0) << "a reader blocked in waitUntilReadable missed stopReader()";
}
