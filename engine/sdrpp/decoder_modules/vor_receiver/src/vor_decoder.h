#include "vor_receiver.h"
#include <dsp/buffer/reshaper.h>
#include <dsp/sink/handler_sink.h>
#include <utils/new_event.h>

namespace vor {
    // Note: hard coded to 25 kHz samplerate (VOR_IN_SR; ZeeSDR: upstream's comment said 22 kHz)
    class Decoder {
    public:
        /**
         * Create an instance of a VOR decoder.
         * @param in Input IQ stream at 25 kHz sampling rate (VOR_IN_SR).
         * @param integrationTime Integration time of the bearing data in seconds.
        */
        Decoder(dsp::stream<dsp::complex_t>* in, double integrationTime);

        // Destructor
        ~Decoder();

        /**
         * Set the input stream.
         * @param in Input IQ stream at 25 kHz sampling rate (VOR_IN_SR).
        */
        void setInput(dsp::stream<dsp::complex_t>* in);

        /**
         * Start the decoder.
        */
        void start();

        /**
         * Stop the decoder.
        */
        void stop();

        /**
         * handler(bearing, signalQuality);
        */
        NewEvent<float, float> onBearing;

    private:
        static void dataHandler(float* data, int count, void* ctx);

        // DSP
        Receiver rx;
        dsp::buffer::Reshaper<float> reshape;
        dsp::sink::Handler<float> symSink;
    };
}