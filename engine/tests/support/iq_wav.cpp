// SPDX-License-Identifier: GPL-3.0-or-later
#include "iq_wav.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace zeesdr::test {

namespace {

constexpr double kTwoPi = 6.283185307179586476925286766559;

template <class T>
void put(std::ofstream& f, T v) {
    f.write(reinterpret_cast<const char*>(&v), sizeof v);
}

size_t sampleCount(uint32_t sr, double seconds) { return static_cast<size_t>(std::llround(sr * seconds)); }

}  // namespace

void writeIqWav(const std::filesystem::path& path, const std::vector<std::complex<float>>& samples, uint32_t sampleRate,
                bool float32) {
    const uint16_t channels = 2;
    const uint16_t bits = float32 ? 32 : 16;
    const uint16_t blockAlign = channels * bits / 8;
    // RIFF sizes are 32-bit: the data chunk plus the 36 header bytes counted in the RIFF size must fit
    if (static_cast<uint64_t>(samples.size()) * blockAlign > 0xFFFFFFFFull - 36)
        throw std::runtime_error("writeIqWav: recording too large for a WAV file (over 4 GB)");
    const uint32_t dataBytes = static_cast<uint32_t>(samples.size() * blockAlign);
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) throw std::runtime_error("writeIqWav: cannot create file");

    f.write("RIFF", 4);
    put<uint32_t>(f, 36 + dataBytes);
    f.write("WAVE", 4);
    f.write("fmt ", 4);
    put<uint32_t>(f, 16);
    put<uint16_t>(f, float32 ? 3 : 1);  // 3 = IEEE float, 1 = PCM
    put<uint16_t>(f, channels);
    put<uint32_t>(f, sampleRate);
    put<uint32_t>(f, sampleRate * blockAlign);
    put<uint16_t>(f, blockAlign);
    put<uint16_t>(f, bits);
    f.write("data", 4);
    put<uint32_t>(f, dataBytes);

    if (float32) {
        f.write(reinterpret_cast<const char*>(samples.data()), static_cast<std::streamsize>(samples.size() * sizeof(samples[0])));
    }
    else {
        std::vector<int16_t> pcm(samples.size() * 2);
        auto conv = [](float x) { return static_cast<int16_t>(std::lround(std::clamp(x, -1.0f, 1.0f) * 32767.0f)); };
        for (size_t i = 0; i < samples.size(); i++) {
            pcm[2 * i] = conv(samples[i].real());
            pcm[2 * i + 1] = conv(samples[i].imag());
        }
        f.write(reinterpret_cast<const char*>(pcm.data()), static_cast<std::streamsize>(pcm.size() * sizeof(int16_t)));
    }
    if (!f) throw std::runtime_error("writeIqWav: write failed");
}

std::vector<std::complex<float>> makeFmTone(uint32_t sr, double toneHz, double deviationHz, double seconds,
                                            double carrierOffsetHz) {
    std::vector<std::complex<float>> out(sampleCount(sr, seconds));
    const double beta = toneHz > 0 ? deviationHz / toneHz : 0;  // modulation index
    for (size_t n = 0; n < out.size(); n++) {
        const double t = static_cast<double>(n) / sr;
        const double phase = kTwoPi * carrierOffsetHz * t + beta * std::sin(kTwoPi * toneHz * t);
        out[n] = std::polar(0.5f, static_cast<float>(std::fmod(phase, kTwoPi)));
    }
    return out;
}

std::vector<std::complex<float>> makeFmMultiTone(uint32_t sr, const std::vector<std::pair<double, double>>& toneHzAmp,
                                                 double deviationHz, double seconds, double carrierOffsetHz) {
    std::vector<std::complex<float>> out(sampleCount(sr, seconds));
    for (size_t n = 0; n < out.size(); n++) {
        const double t = static_cast<double>(n) / sr;
        double phase = kTwoPi * carrierOffsetHz * t;
        for (const auto& [hz, amp] : toneHzAmp) {
            if (hz > 0) phase += amp * deviationHz / hz * std::sin(kTwoPi * hz * t);  // integral of the deviation
        }
        out[n] = std::polar(0.5f, static_cast<float>(std::fmod(phase, kTwoPi)));
    }
    return out;
}

std::vector<std::complex<float>> makeAmTone(uint32_t sr, double toneHz, double seconds, double carrierOffsetHz) {
    std::vector<std::complex<float>> out(sampleCount(sr, seconds));
    for (size_t n = 0; n < out.size(); n++) {
        const double t = static_cast<double>(n) / sr;
        const double env = 0.25 * (1.0 + 0.5 * std::cos(kTwoPi * toneHz * t));  // 50 % modulation, peak 0.375
        out[n] = std::polar(static_cast<float>(env), static_cast<float>(std::fmod(kTwoPi * carrierOffsetHz * t, kTwoPi)));
    }
    return out;
}

std::vector<std::complex<float>> makeUsbTone(uint32_t sr, double toneHz, double seconds, double carrierOffsetHz) {
    std::vector<std::complex<float>> out(sampleCount(sr, seconds));
    const double f = carrierOffsetHz + toneHz;
    for (size_t n = 0; n < out.size(); n++) {
        const double t = static_cast<double>(n) / sr;
        out[n] = std::polar(0.5f, static_cast<float>(std::fmod(kTwoPi * f * t, kTwoPi)));
    }
    return out;
}

}  // namespace zeesdr::test
