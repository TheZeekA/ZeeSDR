// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR file (not upstream): see docs/upstream-sync.md.
#pragma once
#include <dsp/processor.h>
#include <cstring>
#include <functional>

// Pass-through block placed in the radio's IF chain right after the power squelch (always enabled). It reports, per
// block, whether the squelch let the signal through: PowerSquelch zeroes every sample of a closed block, so a block is
// "open" if any sample is non-zero (with the power squelch disabled every real signal block is open).
//
// onBlock runs on this block's worker thread (the DSP thread), between reading the input and handing the block on. Set
// it before the block is started and never change it while it runs. It must be short and must never block on a lock
// that a thread stopping this block may hold (stopping joins this thread).
class SquelchProbe : public dsp::Processor<dsp::complex_t, dsp::complex_t> {
    using base_type = dsp::Processor<dsp::complex_t, dsp::complex_t>;
public:
    SquelchProbe() {}

    void init(dsp::stream<dsp::complex_t>* in) { base_type::init(in); }

    static bool anyNonZero(int count, const dsp::complex_t* in) {
        for (int i = 0; i < count; i++) {
            if (in[i].re != 0.0f || in[i].im != 0.0f) { return true; }
        }
        return false;
    }

    int run() {
        int count = base_type::_in->read();
        if (count < 0) { return -1; }
        const bool open = anyNonZero(count, base_type::_in->readBuf);
        memcpy(base_type::out.writeBuf, base_type::_in->readBuf, count * sizeof(dsp::complex_t));
        base_type::_in->flush();
        if (onBlock) { onBlock(open); }
        if (!base_type::out.swap(count)) { return -1; }
        return count;
    }

    std::function<void(bool open)> onBlock;
};
