#include "vor_decoder.h"
#include <cmath>

namespace vor {
    Decoder::Decoder(dsp::stream<dsp::complex_t>* in, double integrationTime) {
        rx.init(in);
        reshape.init(&rx.out, round(1000.0 * integrationTime), 0);
        symSink.init(&reshape.out, dataHandler, this);
    }

    Decoder::~Decoder() {
        // TODO
    }

    void Decoder::setInput(dsp::stream<dsp::complex_t>* in) {
        rx.setInput(in);
    }

    void Decoder::start() {
        rx.start();
        reshape.start();
        symSink.start();
    }

    void Decoder::stop() {
        rx.stop();
        reshape.stop();
        symSink.stop();
    }

    void Decoder::dataHandler(float* data, int count, void* ctx) {
        // Get the instance from context
        Decoder* _this = (Decoder*)ctx;
        if (count <= 0) { return; }

        // ZeeSDR (Phase 4a second review I-4): the phase differences are angles that wrap at +-pi, so upstream's
        // arithmetic mean (volk_32f_stddev_and_mean_32f_x2) was wrong near the 180 degree radial, where readings
        // straddle +-pi. The circular mean atan2(sum sin, sum cos) is used instead, and the quality is the mean
        // resultant length R (1 = every reading agrees, 0 = uniformly spread) instead of 1 - stddev / (2 pi / sqrt 12).
        double s = 0, c = 0;
        for (int i = 0; i < count; i++) {
            s += std::sin((double)data[i]);
            c += std::cos((double)data[i]);
        }
        float mean = (float)std::atan2(s, c);
        float quality = (float)(std::sqrt(s * s + c * c) / (double)count);

        // Convert the phase difference to a compass heading
        mean = -mean;
        if (mean < 0) { mean = 2.0f*FL_M_PI + mean; }

        // Call the handler
        _this->onBearing(mean, quality);
    }
}
