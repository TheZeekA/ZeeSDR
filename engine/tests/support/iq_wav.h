// SPDX-License-Identifier: GPL-3.0-or-later
// Synthetic IQ recordings for module tests. Files use the 44-byte WAV header SDR++'s file_source reads
// (RIFF/WAVE, "fmt " chunk of 16 bytes, then "data"), 2 channels (I, Q).
// file_source takes the centre frequency from the file name: put "<centerHz>Hz" in it, e.g. "test_100000000Hz.wav".
#pragma once
#include <complex>
#include <cstdint>
#include <filesystem>
#include <utility>
#include <vector>

namespace zeesdr::test {

// Throws std::runtime_error if the data would exceed the 4 GB RIFF limit (checked before the file is created).
// float32 = false: 16-bit PCM (format 1), samples scaled by 32767 and clamped to [-1, 1].
// float32 = true:  32-bit IEEE float (format 3), what file_source's "float32" setting expects.
// Throws std::runtime_error if the file cannot be written.
void writeIqWav(const std::filesystem::path& path, const std::vector<std::complex<float>>& samples, uint32_t sampleRate,
                bool float32);

// Baseband IQ of a carrier at carrierOffsetHz from the centre (amplitude 0.5), modulated by a sine tone.
std::vector<std::complex<float>> makeFmTone(uint32_t sr, double toneHz, double deviationHz, double seconds,
                                            double carrierOffsetHz);
// FM carrier (amplitude 0.5) modulated by the sum of tones {Hz, amplitude}: the instantaneous deviation is
// deviationHz * sum(amp * cos(2 pi f t)), so a tone of amplitude a deviates by a * deviationHz.
std::vector<std::complex<float>> makeFmMultiTone(uint32_t sr, const std::vector<std::pair<double, double>>& toneHzAmp,
                                                 double deviationHz, double seconds, double carrierOffsetHz);
std::vector<std::complex<float>> makeAmTone(uint32_t sr, double toneHz, double seconds, double carrierOffsetHz);
// Upper sideband of a suppressed carrier: a single tone at carrierOffsetHz + toneHz.
std::vector<std::complex<float>> makeUsbTone(uint32_t sr, double toneHz, double seconds, double carrierOffsetHz);

}  // namespace zeesdr::test
