// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR addition (not upstream): the rtl_tcp wire protocol, header-only and free of SDR++ GUI code so it can be
// unit-tested (engine/tests/test_rtl_tcp.cpp). Everything the server sends is untrusted: the greeting is checked
// byte for byte and the gain count is clamped, and the sample converter never writes past n/2 + 1 samples.
//
// Protocol (librtlsdr rtl_tcp.c): on connect the server sends a 12-byte greeting, "RTL0" + tuner type + gain count
// (both big-endian uint32), then an endless stream of interleaved unsigned 8-bit I/Q bytes. The client sends 5-byte
// commands: a command byte + a big-endian uint32 parameter.
#pragma once
#include <dsp/stream.h>  // STREAM_BUFFER_SIZE
#include <dsp/types.h>   // dsp::complex_t
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace zeesdr {

struct RtlTcpGreeting {
    uint32_t tunerType;  // librtlsdr enum rtlsdr_tuner (0 unknown, 1 E4000 ... 6 R828D)
    uint32_t gainCount;  // clamped to kMaxGainCount
};

inline constexpr size_t kRtlTcpGreetingSize = 12;
inline constexpr uint32_t kMaxGainCount = 64;

// rtl_tcp command bytes (librtlsdr rtl_tcp.c / SDR++ rtl_tcp_client).
namespace rtl_tcp_cmd {
inline constexpr uint8_t SetFrequency = 0x01;
inline constexpr uint8_t SetSampleRate = 0x02;
inline constexpr uint8_t SetGainMode = 0x03;  // 0 automatic, 1 manual
inline constexpr uint8_t SetGain = 0x04;      // tenths of a dB
inline constexpr uint8_t SetFreqCorrection = 0x05;
inline constexpr uint8_t SetAgcMode = 0x08;
inline constexpr uint8_t SetDirectSampling = 0x09;
inline constexpr uint8_t SetOffsetTuning = 0x0A;
inline constexpr uint8_t SetGainByIndex = 0x0D;
inline constexpr uint8_t SetBiasTee = 0x0E;
}  // namespace rtl_tcp_cmd

// Exactly 12 bytes starting with "RTL0"; anything else (short, long, wrong magic, null) is nullopt.
inline std::optional<RtlTcpGreeting> parseGreeting(const uint8_t* p, size_t n) {
    if (p == nullptr || n != kRtlTcpGreetingSize) return std::nullopt;
    if (p[0] != 'R' || p[1] != 'T' || p[2] != 'L' || p[3] != '0') return std::nullopt;
    auto be32 = [](const uint8_t* b) {
        return (uint32_t(b[0]) << 24) | (uint32_t(b[1]) << 16) | (uint32_t(b[2]) << 8) | uint32_t(b[3]);
    };
    RtlTcpGreeting g{be32(p + 4), be32(p + 8)};
    if (g.gainCount > kMaxGainCount) g.gainCount = kMaxGainCount;
    return g;
}

// 5 packed bytes: the command, then the parameter big-endian.
inline std::array<uint8_t, 5> encodeCommand(uint8_t cmd, uint32_t param) {
    return {cmd, uint8_t(param >> 24), uint8_t(param >> 16), uint8_t(param >> 8), uint8_t(param)};
}

// Gain steps in tenths of a dB, copied from librtlsdr (librtlsdr.c, rtlsdr_get_tuner_gains). An unknown tuner type
// (0, or anything the server makes up) gets the R820T table, the tuner of nearly every dongle sold today.
inline const std::vector<int>& tunerGainTable(uint32_t tunerType) {
    static const std::vector<int> e4000 = {-10, 15, 40, 65, 90, 115, 140, 165, 190, 215, 240, 290, 340, 420};
    static const std::vector<int> fc0012 = {-99, -40, 71, 179, 192};
    static const std::vector<int> fc0013 = {-99, -73, -65, -63, -60, -58, -54, 58, 61, 63, 65, 67,
                                            68, 70, 71, 179, 181, 182, 184, 186, 188, 191, 197};
    static const std::vector<int> fc2580 = {0 /* no gain values */};
    static const std::vector<int> r82xx = {0,   9,   14,  27,  37,  77,  87,  125, 144, 157, 166, 197, 207, 229, 254,
                                           280, 297, 328, 338, 364, 372, 386, 402, 421, 434, 439, 445, 480, 496};
    switch (tunerType) {
    case 1: return e4000;
    case 2: return fc0012;
    case 3: return fc0013;
    case 4: return fc2580;
    case 5:  // R820T
    case 6:  // R828D
    default: return r82xx;
    }
}

// Index of the table step nearest to `db` (ties go to the lower step). NaN gives 0.
inline int gainIndexForDb(uint32_t tunerType, double db) {
    const auto& t = tunerGainTable(tunerType);
    if (!(db == db)) return 0;
    const double tenths = db * 10.0;
    int best = 0;
    double bestDiff = std::fabs(t[0] - tenths);
    for (size_t i = 1; i < t.size(); i++) {
        double d = std::fabs(t[i] - tenths);
        if (d < bestDiff) {
            bestDiff = d;
            best = static_cast<int>(i);
        }
    }
    return best;
}

// Unsigned 8-bit interleaved I/Q to complex floats, (b - 127.5) / 127.5 per component. A read can end between the
// I and Q bytes of a sample: the odd byte is held (at most one) and paired with the first byte of the next call, so
// the stream never shifts out of alignment. convert writes at most n/2 + 1 samples; the caller sizes `out`.
// Not thread-safe: one instance belongs to the reader.
class IqConverter {
public:
    size_t convert(const uint8_t* in, size_t n, dsp::complex_t* out) {
        if (in == nullptr || n == 0) return 0;
        size_t written = 0;
        size_t i = 0;
        if (hasPending_) {
            out[written++] = {scale(pending_), scale(in[0])};
            hasPending_ = false;
            i = 1;
        }
        for (; i + 1 < n; i += 2) out[written++] = {scale(in[i]), scale(in[i + 1])};
        if (i < n) {
            pending_ = in[i];
            hasPending_ = true;
        }
        return written;
    }
    void reset() { hasPending_ = false; }  // a new connection starts on an I byte

private:
    static float scale(uint8_t b) { return (static_cast<float>(b) - 127.5f) / 127.5f; }
    uint8_t pending_ = 0;
    bool hasPending_ = false;
};

// Read size for one network read (R12): about 10 ms of samples, capped so that the converted samples
// (bytes / 2 + 1, with a pending odd byte) always fit one stream buffer of STREAM_BUFFER_SIZE samples. A rate that is
// not a positive number gives the minimum of 2 bytes. The module allocates a buffer of this size once at start.
inline constexpr size_t kMaxReadBytesCap = 2 * (size_t(STREAM_BUFFER_SIZE) - 1);
constexpr size_t maxReadBytes(double sampleRate) {
    if (!(sampleRate > 0.0)) return 2;
    const double bytes = sampleRate / 100.0;
    if (bytes >= static_cast<double>(kMaxReadBytesCap)) return kMaxReadBytesCap;
    const size_t v = static_cast<size_t>(bytes);
    return v < 2 ? 2 : v;
}
inline constexpr double kMaxOfferedSampleRate = 3.2e6;
static_assert(maxReadBytes(kMaxOfferedSampleRate) <= 2 * (size_t(STREAM_BUFFER_SIZE) - 1),
              "one read at the highest offered rate must fit one stream buffer");

}  // namespace zeesdr
