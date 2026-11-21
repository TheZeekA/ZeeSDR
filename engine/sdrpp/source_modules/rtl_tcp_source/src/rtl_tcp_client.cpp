#include "rtl_tcp_client.h"
#include <algorithm>
#include <chrono>
#include <cmath>

namespace rtltcp {
    namespace {
        // ZeeSDR: every network wait is bounded (Global Constraints, Network)
        constexpr std::chrono::milliseconds RESOLVE_BUDGET{5000};
        constexpr std::chrono::milliseconds CONNECT_BUDGET{5000};
        constexpr std::chrono::milliseconds GREETING_BUDGET{3000};
        constexpr std::chrono::milliseconds READ_WAIT{1000};
        constexpr std::chrono::seconds STALL_LIMIT{10};

        // The protocol carries 32-bit parameters: clamp before the cast (a cast out of range is undefined)
        uint32_t toParam(double v) {
            if (!std::isfinite(v)) { return 0; }
            return (uint32_t)std::clamp(v, 0.0, 4294967295.0);
        }
    }

    Client::Client(dsp::stream<dsp::complex_t>* stream) {
        this->stream = stream;
    }

    Client::~Client() {
        close();
    }

    std::string Client::open(const std::string& host, int port) {
        zeesdr::TcpError err = sock.connect(host, port, RESOLVE_BUDGET, CONNECT_BUDGET);
        if (err != zeesdr::TcpError::None) { return zeesdr::tcpErrorText(err, host, port); }

        uint8_t hello[zeesdr::kRtlTcpGreetingSize] = {};
        err = sock.recvExact(hello, sizeof hello, GREETING_BUDGET);
        if (err == zeesdr::TcpError::Stalled) { return zeesdr::greetingTimeoutText(host, port); }
        if (err == zeesdr::TcpError::Closed) { return zeesdr::notRtlTcpText(host, port); }  // it never introduced itself
        if (err != zeesdr::TcpError::None) { return zeesdr::tcpErrorText(err, host, port); }
        auto g = zeesdr::parseGreeting(hello, sizeof hello);
        if (!g) { return zeesdr::notRtlTcpText(host, port); }
        greet = *g;
        return "";
    }

    void Client::startReader(double sampleRate, Hooks h) {
        hooks = std::move(h);
        buffer.assign(zeesdr::maxReadBytes(sampleRate), 0);
        converter.reset();
        stopping = false;
        workerThread = std::thread(&Client::worker, this);
    }

    bool Client::isOpen() {
        return sock.isOpen();
    }

    void Client::close() {
        stopping = true;  // before the cancel: the reader then knows its read ended because of us
        sock.cancel();
        stream->stopWriter();
        if (workerThread.joinable()) {
            workerThread.join();
        }
        stream->clearWriteStop();
        sock.close();
    }

    bool Client::setFrequency(double freq) {
        return sendCommand(zeesdr::rtl_tcp_cmd::SetFrequency, toParam(freq));
    }

    bool Client::setSampleRate(double sr) {
        return sendCommand(zeesdr::rtl_tcp_cmd::SetSampleRate, toParam(sr));
    }

    bool Client::setGainMode(int mode) {
        return sendCommand(zeesdr::rtl_tcp_cmd::SetGainMode, (uint32_t)mode);
    }

    bool Client::setGain(double gain) {
        return sendCommand(zeesdr::rtl_tcp_cmd::SetGain, (uint32_t)(int32_t)std::lround(gain));
    }

    bool Client::setPPM(int ppm) {
        return sendCommand(zeesdr::rtl_tcp_cmd::SetFreqCorrection, (uint32_t)ppm);
    }

    bool Client::setAGCMode(int mode) {
        return sendCommand(zeesdr::rtl_tcp_cmd::SetAgcMode, (uint32_t)mode);
    }

    bool Client::setDirectSampling(int mode) {
        return sendCommand(zeesdr::rtl_tcp_cmd::SetDirectSampling, (uint32_t)mode);
    }

    bool Client::setOffsetTuning(bool enabled) {
        return sendCommand(zeesdr::rtl_tcp_cmd::SetOffsetTuning, enabled);
    }

    bool Client::setGainIndex(int index) {
        return sendCommand(zeesdr::rtl_tcp_cmd::SetGainByIndex, (uint32_t)index);
    }

    bool Client::setBiasTee(bool enabled) {
        return sendCommand(zeesdr::rtl_tcp_cmd::SetBiasTee, enabled);
    }

    bool Client::sendCommand(uint8_t command, uint32_t param) {
        const auto bytes = zeesdr::encodeCommand(command, param);  // ZeeSDR: big-endian, packed
        return sock.sendAll(bytes.data(), bytes.size());
    }

    void Client::worker() {
        auto lastData = std::chrono::steady_clock::now();
        while (true) {
            // Read data (ZeeSDR: at most maxReadBytes, waiting at most 1 s, so stalls are noticed)
            int count = sock.recvSome(buffer.data(), buffer.size(), READ_WAIT);
            if (stopping) { break; }
            if (count < 0) {
                if (stopping) { break; }  // re-check: a Stop that landed after the read ended is not a lost device
                if (hooks.onEnd) { hooks.onEnd(End::Closed); }
                break;
            }
            if (count == 0) {
                if (std::chrono::steady_clock::now() - lastData >= STALL_LIMIT) {
                    if (stopping) { break; }
                    if (hooks.onEnd) { hooks.onEnd(End::Stalled); }
                    break;
                }
                continue;
            }
            lastData = std::chrono::steady_clock::now();
            if (hooks.onData) { hooks.onData(buffer.data(), (size_t)count); }

            // Convert to complex float (ZeeSDR: an odd byte waits for its partner; at most count/2 + 1 samples,
            // which fits the stream buffer by maxReadBytes)
            size_t scount = converter.convert(buffer.data(), (size_t)count, stream->writeBuf);
            if (scount == 0) { continue; }

            // Swap buffer
            if (!stream->swap((int)scount)) { break; }
        }
    }
}
