// SPDX-License-Identifier: GPL-3.0-or-later
// "Capture" audio sink provider for module tests: a stream routed to it (core setting stream.<name>.sink =
// "Capture") is recorded in memory instead of being played. Audio is 48 kHz stereo, interleaved L, R.
// The sink consumes as fast as the DSP produces, so a file source plays faster than real time.
#pragma once
#include <string>
#include <vector>

namespace zeesdr::test {

inline constexpr const char* kCaptureProvider = "Capture";
inline constexpr double kCaptureSampleRate = 48000.0;

// Registers the provider with sigpath::sinkManager (once per process; later calls do nothing). Call after zse_init.
void registerCaptureSink();

// Returns and clears the audio captured so far for `stream` (interleaved L, R). At most the last 120 s are kept.
std::vector<float> takeCapturedAudio(const std::string& stream);

}  // namespace zeesdr::test
