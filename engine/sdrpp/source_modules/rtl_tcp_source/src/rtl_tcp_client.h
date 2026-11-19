#pragma once
// ZeeSDR: the socket is a zeesdr::BoundedTcp (bounded connect, greeting and reads, cancel from any thread; R11)
// instead of upstream's net::Socket, and the connection now starts with the 12-byte rtl_tcp greeting check. The
// upstream command methods are kept (they return whether the command was sent). The reader thread converts with
// zeesdr::IqConverter (an odd byte count keeps its I/Q pairing) into a buffer allocated once (R12), and reports how
// it ended so the module can tell the engine the server is gone.
#include <dsp/stream.h>
#include <dsp/types.h>
#include <atomic>
#include <functional>
#include <optional>
#include <string>
#include <thread>
#include <vector>
#include "bounded_tcp.h"
#include "rtl_tcp_proto.h"

namespace rtltcp {
    class Client {
    public:
        // ZeeSDR: how the reader thread ended on its own (not by close())
        enum class End { Closed, Stalled };
        struct Hooks {
            std::function<void(const uint8_t* bytes, size_t n)> onData;  // raw u8 I/Q, on the reader thread
            std::function<void(End)> onEnd;                               // on the reader thread, then it returns
        };

        explicit Client(dsp::stream<dsp::complex_t>* stream);
        ~Client();
        Client(const Client&) = delete;
        Client& operator=(const Client&) = delete;

        // ZeeSDR: connects (name lookup 5 s, connect 5 s) and reads the greeting (3 s). "" or the message for the user.
        std::string open(const std::string& host, int port);
        const zeesdr::RtlTcpGreeting& greeting() const { return greet; }

        // ZeeSDR: starts the reader thread after open() succeeded and the settings were sent.
        void startReader(double sampleRate, Hooks hooks);

        bool isOpen();
        // ZeeSDR: cancels every wait, joins the reader, then closes the socket (owner only; R11).
        void close();

        bool setFrequency(double freq);
        bool setSampleRate(double sr);
        bool setGainMode(int mode);
        bool setGain(double gain);
        bool setPPM(int ppm);
        bool setAGCMode(int mode);
        bool setDirectSampling(int mode);
        bool setOffsetTuning(bool enabled);
        bool setGainIndex(int index);
        bool setBiasTee(bool enabled);

    private:
        bool sendCommand(uint8_t command, uint32_t param);
        void worker();

        zeesdr::BoundedTcp sock;
        std::thread workerThread;
        dsp::stream<dsp::complex_t>* stream;
        zeesdr::RtlTcpGreeting greet{0, 0};
        std::vector<uint8_t> buffer;    // ZeeSDR: maxReadBytes(sampleRate), allocated once per start (R12)
        zeesdr::IqConverter converter;  // owned by the reader thread
        Hooks hooks;
        std::atomic<bool> stopping{false};
    };
}
