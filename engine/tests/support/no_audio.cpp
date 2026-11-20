// SPDX-License-Identifier: GPL-3.0-or-later
// Tests never make a sound on the owner's speakers. Linked into every engine test executable: before main (so before
// any zse_init, and inherited by child processes such as zeesdr-cli) it sets ZEESDR_TEST_NO_AUDIO=1, which keeps the
// audio sink on its null device (audio_sink doStart). A test that must open a real output device (the receivers'
// two-stream check) runs only with ZEESDR_ALLOW_AUDIO=1, and at volume 0.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {

bool allowAudio() {
    char v[4] = {};
    return GetEnvironmentVariableA("ZEESDR_ALLOW_AUDIO", v, sizeof v) == 1 && v[0] == '1';
}

const bool g_noAudio = [] {
    if (!allowAudio()) SetEnvironmentVariableA("ZEESDR_TEST_NO_AUDIO", "1");
    return true;
}();

}  // namespace
