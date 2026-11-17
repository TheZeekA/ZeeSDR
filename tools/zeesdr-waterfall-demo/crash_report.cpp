// SPDX-License-Identifier: GPL-3.0-or-later
// Crash report for the demo: an unhandled exception prints its code, the faulting module + offset and a symbolised
// stack to stderr (so a CI log shows where it crashed), and writes a minidump when ZEESDR_DEMO_DUMP_DIR is set.
#include "crash_report.h"

#include <windows.h>

#include <dbghelp.h>

#include <cstdio>
#include <cstring>
#include <string>

namespace {

void moduleOf(DWORD64 addr, char* name, size_t cap, DWORD64& base) {
    name[0] = '\0';
    base = 0;
    HMODULE m = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(addr), &m) &&
        m) {
        char path[MAX_PATH] = {};
        GetModuleFileNameA(m, path, MAX_PATH);
        const char* slash = std::strrchr(path, '\\');
        std::snprintf(name, cap, "%s", slash ? slash + 1 : path);
        base = reinterpret_cast<DWORD64>(m);
    }
}

void writeDump(EXCEPTION_POINTERS* ep) {
    wchar_t dir[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(L"ZEESDR_DEMO_DUMP_DIR", dir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return;
    std::wstring path = std::wstring(dir) + L"\\zeesdr-waterfall-demo-" + std::to_wstring(GetCurrentProcessId()) + L".dmp";
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    MINIDUMP_EXCEPTION_INFORMATION mei{GetCurrentThreadId(), ep, FALSE};
    MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), f,
                      static_cast<MINIDUMP_TYPE>(MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory), &mei,
                      nullptr, nullptr);
    CloseHandle(f);
    std::fprintf(stderr, "zeesdr-waterfall-demo: minidump written to %ls\n", path.c_str());
}

LONG WINAPI onCrash(EXCEPTION_POINTERS* ep) {
    const DWORD64 addr = reinterpret_cast<DWORD64>(ep->ExceptionRecord->ExceptionAddress);
    char mod[MAX_PATH];
    DWORD64 base = 0;
    moduleOf(addr, mod, sizeof mod, base);
    std::fprintf(stderr, "zeesdr-waterfall-demo: CRASH: exception 0x%08lX at %s+0x%llX (thread %lu)\n",
                 ep->ExceptionRecord->ExceptionCode, mod[0] ? mod : "?", static_cast<unsigned long long>(addr - base),
                 GetCurrentThreadId());
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2)
        std::fprintf(stderr, "zeesdr-waterfall-demo: CRASH: %s address 0x%llX\n",
                     ep->ExceptionRecord->ExceptionInformation[0] == 0 ? "read" : "write",
                     static_cast<unsigned long long>(ep->ExceptionRecord->ExceptionInformation[1]));
    HANDLE proc = GetCurrentProcess();
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
    SymInitialize(proc, nullptr, TRUE);
    CONTEXT ctx = *ep->ContextRecord;
    STACKFRAME64 sf{};
    sf.AddrPC.Offset = ctx.Rip;
    sf.AddrPC.Mode = AddrModeFlat;
    sf.AddrFrame.Offset = ctx.Rbp;
    sf.AddrFrame.Mode = AddrModeFlat;
    sf.AddrStack.Offset = ctx.Rsp;
    sf.AddrStack.Mode = AddrModeFlat;
    for (int i = 0; i < 48; ++i) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, proc, GetCurrentThread(), &sf, &ctx, nullptr,
                         SymFunctionTableAccess64, SymGetModuleBase64, nullptr) ||
            sf.AddrPC.Offset == 0)
            break;
        alignas(SYMBOL_INFO) char buf[sizeof(SYMBOL_INFO) + 256] = {};
        auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 255;
        DWORD64 disp = 0;
        moduleOf(sf.AddrPC.Offset, mod, sizeof mod, base);
        IMAGEHLP_LINE64 line{};
        line.SizeOfStruct = sizeof line;
        DWORD ldisp = 0;
        const bool haveSym = SymFromAddr(proc, sf.AddrPC.Offset, &disp, sym) != FALSE;
        const bool haveLine = SymGetLineFromAddr64(proc, sf.AddrPC.Offset, &ldisp, &line) != FALSE;
        std::fprintf(stderr, "  #%02d %s+0x%llX %s%s", i, mod[0] ? mod : "?",
                     static_cast<unsigned long long>(sf.AddrPC.Offset - base), haveSym ? sym->Name : "",
                     haveSym ? "" : "");
        if (haveLine) std::fprintf(stderr, " (%s:%lu)", line.FileName, line.LineNumber);
        std::fputc('\n', stderr);
    }
    std::fflush(stderr);
    writeDump(ep);
    return EXCEPTION_EXECUTE_HANDLER;  // exit with the exception code (no WER dialog: SEM_NOGPFAULTERRORBOX)
}

}  // namespace

void installCrashReport() { SetUnhandledExceptionFilter(&onCrash); }
