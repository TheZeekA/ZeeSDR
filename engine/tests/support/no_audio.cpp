// SPDX-License-Identifier: GPL-3.0-or-later
// Tests never make a sound on the owner's speakers and never touch the owner's RTL-SDR. Linked into every engine test
// executable: before main (so before any zse_init, and inherited by child processes such as zeesdr-cli) it sets
//  - ZEESDR_TEST_NO_AUDIO=1, which keeps the audio sink on its null device (audio_sink doStart), unless
//    ZEESDR_ALLOW_AUDIO=1 is set (the receivers' two-stream check then runs, at volume 0);
//  - ZEESDR_TEST_NO_RTLSDR=1, which makes the RTL-SDR source list no dongle (it never opens one), unless
//    ZEESDR_ALLOW_RTLSDR=1 is set (the live RTL-SDR tests need a dongle nobody else is using).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {

bool allowed(const char* name) {
    char v[4] = {};
    return GetEnvironmentVariableA(name, v, sizeof v) == 1 && v[0] == '1';
}

const bool g_quiet = [] {
    if (!allowed("ZEESDR_ALLOW_AUDIO")) SetEnvironmentVariableA("ZEESDR_TEST_NO_AUDIO", "1");
    if (!allowed("ZEESDR_ALLOW_RTLSDR")) SetEnvironmentVariableA("ZEESDR_TEST_NO_RTLSDR", "1");
    return true;
}();

}  // namespace
