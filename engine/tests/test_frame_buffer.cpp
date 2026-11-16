// SPDX-License-Identifier: GPL-3.0-or-later
// Smoke test for the ZeeSDR patch in dsp/buffer/frame_buffer.h: SampleFrameBuffer::doStop used to set
// stopWorker without holding bufMtx, so the read worker (which evaluates its wait predicate under bufMtx) could miss
// the wakeup and block forever; stop() then joined forever (IQFrontEnd::stop, setInput -> inBuf.tempStop in bypass
// mode). Each cycle starts a bypass-mode buffer, whose read worker goes straight to waiting, and stops it from another
// thread after a varying delay that sweeps across the moment the worker starts waiting. A stop that does not return
// within the deadline counts as stuck instead of hanging the test.
// Smoke test only: with the patch reverted 0/2000 cycles got stuck (the window is too small to hit reliably here), so
// it guards against a stop that never returns rather than proving the fix. 200 cycles: each one allocates the
// buffer's 32 stream-sized frames (~40 ms per cycle in Debug).
#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <dsp/buffer/frame_buffer.h>

namespace {

// Everything the stopper thread touches, held by a shared_ptr captured by value (a detached late or lost stopper
// never touches a dead stack frame); leaked on a stuck cycle. `in` is declared first, so it outlives `fb`.
struct CycleState {
    dsp::stream<dsp::complex_t> in;
    dsp::buffer::SampleFrameBuffer<dsp::complex_t> fb{&in};
    std::atomic<bool> done{false};
};

int runCycles(int cycles, int maxStuck = 3, std::chrono::milliseconds deadline = std::chrono::seconds(2)) {
    int stuck = 0;
    for (int i = 0; i < cycles && stuck < maxStuck; i++) {
        auto st = std::make_shared<CycleState>();
        st->fb.bypass = true;
        st->fb.start();
        for (int spin = 0, n = i % 32; spin < n; spin++) std::this_thread::yield();  // sweep the stop across the wait
        std::thread stopper([st] {
            st->fb.stop();
            st->done.store(true);
        });
        const auto until = std::chrono::steady_clock::now() + deadline;
        while (!st->done.load() && std::chrono::steady_clock::now() < until) std::this_thread::yield();
        if (st->done.load()) {
            stopper.join();
        } else {
            new std::shared_ptr<CycleState>(st);  // leak: the stopper may still be joining a blocked worker
            stopper.detach();
            stuck++;
        }
    }
    return stuck;
}

}  // namespace

TEST(SampleFrameBufferStop, BypassStopWakesReadWorker) {
    EXPECT_EQ(runCycles(200), 0) << "SampleFrameBuffer::stop() hung: the read worker missed stopWorker";
}
