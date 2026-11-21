#pragma once
// ZeeSDR (Phase 4a): upstream's POCSAGDecoder (ImGui baud combo with a TODO, symbol diagram, messages to flog::debug)
// is replaced by PocsagChain: one demodulator chain for one speed, fed by the module's splitter, whose decoded
// messages go to a callback. The module (main.cpp) owns the VFO, the chains and the output. Nothing here logs.
#include <dsp/sink/handler_sink.h>
#include <atomic>
#include <functional>
#include <memory>
#include <vector>
#include "dsp.h"
#include "pocsag.h"

constexpr double kPocsagSampleRate = 24000.0;  // the VFO's output rate

// Both tone polarities at once: the bits and their complement go to two decoders (a network or a receiver can swap the
// tones; the clock recovery doesn't care which way round they are). A decoder only reports messages that pass its own
// sync/BCH checks, so the wrong-way one stays silent. `swapped` is true for the complement's decoder.
class PocsagBitDecoder {
public:
    std::function<void(const pocsag::Message&, bool swapped)> onMessage;
    PocsagBitDecoder() {
        normal.onMessage = [this](const pocsag::Message& m) { if (onMessage) onMessage(m, false); };
        swapped.onMessage = [this](const pocsag::Message& m) { if (onMessage) onMessage(m, true); };
    }
    void process(const uint8_t* bits, int count) {
        normal.process(bits, count);
        if ((int)flipped.size() < count) flipped.resize(count);
        for (int i = 0; i < count; i++) flipped[i] = bits[i] ^ 1u;
        swapped.process(flipped.data(), count);
    }
    pocsag::Decoder normal, swapped;

private:
    std::vector<uint8_t> flipped;
};

class PocsagChain {
public:
    using MessageFn = std::function<void(const pocsag::Message&, int baud, bool swapped)>;

    PocsagChain(int baud, bool invert, MessageFn onMessage) : baud_(baud), onMessage_(std::move(onMessage)) {
        dsp_.init(&in, kPocsagSampleRate, baud, invert);
        sink_.init(&dsp_.out, &PocsagChain::handler, this);
        decoder_.onMessage = [this](const pocsag::Message& m, bool swapped) { onMessage_(m, baud_, swapped); };
    }
    ~PocsagChain() { stop(); }
    PocsagChain(const PocsagChain&) = delete;
    PocsagChain& operator=(const PocsagChain&) = delete;

    void start() {
        dsp_.start();
        sink_.start();
        running_ = true;
    }
    // Joins the chain's threads (each block has one)
    void stop() {
        if (!running_) return;
        dsp_.stop();
        sink_.stop();
        running_ = false;
    }
    int runningBlocks() const { return running_ ? 2 : 0; }
    int baud() const { return baud_; }
    // Called from the chain's thread when the counters moved: (baud, tones swapped, new syncs, newly corrected, newly lost codewords)
    std::function<void(int, bool, int64_t, int64_t, int64_t)> onDiag;

    dsp::stream<dsp::complex_t> in;  // bound to the module's splitter

private:
    static void handler(uint8_t* data, int count, void* ctx) {
        auto* self = static_cast<PocsagChain*>(ctx);
        auto& d = self->decoder_;
        const int64_t n0 = d.normal.syncs, s0 = d.swapped.syncs;
        const int64_t c0 = d.normal.codewordsCorrected + d.swapped.codewordsCorrected;
        const int64_t f0 = d.normal.codewordsFailed + d.swapped.codewordsFailed;
        d.process(data, count);
        const int64_t dn = d.normal.syncs - n0, ds = d.swapped.syncs - s0;
        const int64_t dc = d.normal.codewordsCorrected + d.swapped.codewordsCorrected - c0;
        const int64_t df = d.normal.codewordsFailed + d.swapped.codewordsFailed - f0;
        if ((dn || ds || dc || df) && self->onDiag) self->onDiag(self->baud_, ds > dn, dn + ds, dc, df);
    }

    int baud_;
    MessageFn onMessage_;
    POCSAGDSP dsp_;
    dsp::sink::Handler<uint8_t> sink_;
    PocsagBitDecoder decoder_;
    bool running_ = false;
};
