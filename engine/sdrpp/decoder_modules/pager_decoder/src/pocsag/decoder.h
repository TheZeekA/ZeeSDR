#pragma once
// ZeeSDR (Phase 4a): upstream's POCSAGDecoder (ImGui baud combo with a TODO, symbol diagram, messages to flog::debug)
// is replaced by PocsagChain: one demodulator chain for one speed, fed by the module's splitter, whose decoded
// messages go to a callback. The module (main.cpp) owns the VFO, the chains and the output. Nothing here logs.
#include <dsp/sink/handler_sink.h>
#include <functional>
#include <memory>
#include "dsp.h"
#include "pocsag.h"

constexpr double kPocsagSampleRate = 24000.0;  // the VFO's output rate

class PocsagChain {
public:
    using MessageFn = std::function<void(const pocsag::Message&, int baud)>;

    PocsagChain(int baud, bool invert, MessageFn onMessage) : baud_(baud), onMessage_(std::move(onMessage)) {
        dsp_.init(&in, kPocsagSampleRate, baud, invert);
        sink_.init(&dsp_.out, &PocsagChain::handler, this);
        decoder_.onMessage = [this](const pocsag::Message& m) { onMessage_(m, baud_); };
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

    dsp::stream<dsp::complex_t> in;  // bound to the module's splitter

private:
    static void handler(uint8_t* data, int count, void* ctx) {
        auto* self = static_cast<PocsagChain*>(ctx);
        self->decoder_.process(data, count);
    }

    int baud_;
    MessageFn onMessage_;
    POCSAGDSP dsp_;
    dsp::sink::Handler<uint8_t> sink_;
    pocsag::Decoder decoder_;
    bool running_ = false;
};
