// SPDX-License-Identifier: GPL-3.0-or-later
// Test seam: the engine's audio sink sees no audio endpoint at all (CI runners have none). See no_audio_seam.cpp.
#pragma once
#include <string>

// Call before zse_init. modulesDir holds the engine modules and rtaudio.dll. false (with err) if it cannot be installed.
bool installNoAudioDevicesSeam(const std::wstring& modulesDir, std::string& err);
// CoUninitialize calls rtaudio made on a thread where it had not initialised COM (0 with the engine created and
// destroyed on one thread). Only meaningful once the seam is installed.
int noAudioSeamComImbalances();
