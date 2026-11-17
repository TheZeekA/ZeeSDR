// SPDX-License-Identifier: GPL-3.0-or-later
// Copy of engine/tests/support/no_crash_dialogs.cpp, linked into every render test executable (zsr_add_gtest).
// A Debug test that hits abort(), std::terminate, an assert or a crash would otherwise open a modal
// "Abort / Retry / Ignore" (CRT) or "stopped working" (WER) dialog. That dialog blocks ninja (gtest discovery) or
// ctest until someone clicks it. Report to stderr and exit instead, so the failure shows up in the test output.
// SetErrorMode is inherited by child processes.
#ifdef _WIN32
#include <windows.h>
#include <crtdbg.h>
#include <cstdlib>
#include <initializer_list>

namespace {
struct NoCrashDialogs {
    NoCrashDialogs() {
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
        _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
        for (int type : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) {
            _CrtSetReportMode(type, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
            _CrtSetReportFile(type, _CRTDBG_FILE_STDERR);
            static_cast<void>(type);  // the _Crt* report calls are empty macros in Release (C4189 under /W4 /WX)
        }
    }
};
const NoCrashDialogs noCrashDialogs;
}  // namespace
#endif
