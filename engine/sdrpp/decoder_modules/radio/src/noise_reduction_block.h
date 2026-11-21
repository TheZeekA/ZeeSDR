// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR file (not upstream): see docs/upstream-sync.md.
#pragma once
#include <dsp/processor.h>
#include <zeesdr/audio_nr/noise_reduction.h>

// "Reduce hiss & static" as a block of the radio's audio chain (after the de-emphasis). All the processing is in
// zeesdr::nr::NoiseReducer (unit-tested on its own); this only moves SDR++ blocks of stereo samples through it. The chain
// leaves the block out entirely while it is off, so Off costs nothing and changes nothing (bit for bit).
class NoiseReductionBlock : public dsp::Processor<dsp::stereo_t, dsp::stereo_t> {
    using base_type = dsp::Processor<dsp::stereo_t, dsp::stereo_t>;
    static_assert(sizeof(dsp::stereo_t) == 2 * sizeof(float), "stereo_t is two floats, l then r");
public:
    NoiseReductionBlock() {}

    void init(dsp::stream<dsp::stereo_t>* in) { base_type::init(in); }

    int run() {
        int count = base_type::_in->read();
        if (count < 0) { return -1; }
        nr.process(reinterpret_cast<const float*>(base_type::_in->readBuf), reinterpret_cast<float*>(base_type::out.writeBuf), count);
        base_type::_in->flush();
        if (!base_type::out.swap(count)) { return -1; }
        return count;
    }

    zeesdr::nr::NoiseReducer nr;
};
