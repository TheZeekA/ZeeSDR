#pragma once
#include <dsp/stream.h>
#include <dsp/processor.h>
#include <dsp/demod/quadrature.h>
#include <dsp/filter/fir.h>
#include <dsp/clock_recovery/mm.h>
#include <dsp/taps/tap.h>
#include <dsp/digital/binary_slicer.h>
#include <cmath>
#include <vector>

// ZeeSDR (Phase 4a, P5): one POCSAG demodulator chain: FM discriminator, a boxcar matched to the bit length, M&M clock
// recovery and a slicer. Changes from upstream:
//  - the FIR is a boxcar of round(samplerate / baud) taps (upstream's fixed 10 taps fit 2400 baud only);
//  - the soft-symbol output stream (read by the ImGui symbol diagram) is gone: nothing would read it, and a stream
//    nobody reads blocks its writer;
//  - invert swaps the tones. The discriminator's deviation is -4500 Hz as upstream: a tone below the centre (binary 1
//    in ITU-R M.584) gives a positive output, which the slicer turns into 1. invert uses +4500 Hz.
class POCSAGDSP : public dsp::Processor<dsp::complex_t, uint8_t> {
    using base_type = dsp::Processor<dsp::complex_t, uint8_t>;
public:
    POCSAGDSP() {}
    ~POCSAGDSP() {
        if (base_type::_block_init) { dsp::taps::free(shape); }
    }

    void init(dsp::stream<dsp::complex_t>* in, double samplerate, double baudrate, bool invert) {
        demod.init(NULL, invert ? 4500.0 : -4500.0, samplerate);
        const int n = (std::max)(1, (int)std::lround(samplerate / baudrate));
        shape = dsp::taps::alloc<float>(n);
        for (int i = 0; i < n; i++) { shape.taps[i] = 1.0f / (float)n; }
        fir.init(NULL, shape);
        recov.init(NULL, samplerate / baudrate, 1e-4, 1.0, 0.05);
        fir.out.free();
        recov.out.free();
        base_type::init(in);
    }

    int process(int count, dsp::complex_t* in, uint8_t* out) {
        count = demod.process(count, in, demod.out.readBuf);
        count = fir.process(count, demod.out.readBuf, demod.out.readBuf);
        if ((int)soft.size() < count) { soft.resize(count); }
        count = recov.process(count, demod.out.readBuf, soft.data());
        dsp::digital::BinarySlicer::process(count, soft.data(), out);
        return count;
    }

    int run() {
        int count = base_type::_in->read();
        if (count < 0) { return -1; }
        count = process(count, base_type::_in->readBuf, base_type::out.writeBuf);
        base_type::_in->flush();
        if (!base_type::out.swap(count)) { return -1; }
        return count;
    }

private:
    dsp::demod::Quadrature demod;
    dsp::tap<float> shape;
    dsp::filter::FIR<float, float> fir;
    dsp::clock_recovery::MM<float> recov;
    std::vector<float> soft;
};
