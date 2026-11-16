// SPDX-License-Identifier: GPL-3.0-or-later
// Regression test for the ZeeSDR patch in dsp/buffer/ring_buffer.h: stopWriter()/stopReader() used to set the stop
// flag without holding the condition variable's mutex, so a writer (reader) that had just evaluated the wait predicate
// missed the wakeup and blocked forever; Reshaper::doStop then joined forever (IQFrontEnd::setFFTSize hang).
// Each cycle blocks a thread in the ring buffer and stops it after a varying delay that lands around the moment the
// thread starts waiting. A lost wakeup leaves the thread blocked: the cycle fails after a deadline instead of hanging.
#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <thread>
#include <vector>
#include <dsp/buffer/ring_buffer.h>

namespace {

enum class Side { Writer, Reader };

// Runs `cycles` block+stop+join cycles. Returns the number of cycles whose thread did not return within 2 s
// (it is then detached with its ring buffer leaked, so the test can report instead of hanging).
int runCycles(Side side, int cycles) {
    int stuck = 0;
    std::vector<float> data(64, 1.0f);
    for (int i = 0; i < cycles && stuck == 0; i++) {
        // The ring buffer starts with writable = RING_BUF_SZ; maxLatency 16 makes a 64-sample write block after 16.
        auto* rb = new dsp::buffer::RingBuffer<float>(16);
        std::atomic<bool> started{false}, done{false};
        std::thread t([&, rb] {
            started.store(true);
            if (side == Side::Writer) rb->write(data.data(), (int)data.size());
            else rb->read(data.data(), (int)data.size());  // empty: blocks at once
            done.store(true);
        });
        while (!started.load()) std::this_thread::yield();
        for (int spin = 0, n = i % 64; spin < n; spin++) std::this_thread::yield();  // sweep the stop across the wait
        if (side == Side::Writer) rb->stopWriter();
        else rb->stopReader();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!done.load() && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
        if (done.load()) {
            t.join();
            delete rb;
        } else {
            t.detach();  // blocked forever on rb: leak rb so the thread never touches freed memory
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
