// SPDX-License-Identifier: GPL-3.0-or-later
// zeesdr-cli integration tests: run the built executable and check its stdout / exit code.
#include "abi_test_util.h"
#include "support/iq_wav.h"
#include <windows.h>
#include <string>

using namespace abitest;

namespace {

struct RunResult {
    DWORD exitCode = 0xFFFFFFFF;
    std::string out;
};

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::wstring quote(const std::wstring& a) { return L"\"" + a + L"\""; }

// Runs zeesdr-cli with `args` (already quoted where needed); returns stdout (stderr discarded) and the exit code.
RunResult runCli(const std::wstring& args, DWORD timeoutMs = 60000) {
    RunResult r;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return r;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = nul;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    std::wstring exe = widen(ZEESDR_CLI_EXE);
    std::wstring cmd = quote(exe) + L" " + args;
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) {
        CloseHandle(rd);
        return r;
    }
    char buf[4096];
    DWORD got;
    while (ReadFile(rd, buf, sizeof(buf), &got, nullptr) && got > 0) r.out.append(buf, got);
    if (WaitForSingleObject(pi.hProcess, timeoutMs) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 99);
    GetExitCodeProcess(pi.hProcess, &r.exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(rd);
    return r;
}

std::wstring path(const fs::path& p) { return quote(p.wstring()); }

}  // namespace

TEST(Cli, DumpSchemaIsValidJson) {
    fs::path dir = unicodeTempDir("cli_schema");
    RunResult r = runCli(L"--dump-schema --config " + path(dir / "cfg") + L" --modules " + path(fs::path(ZEESDR_TEST_MODULES_DIR)));
    EXPECT_EQ(r.exitCode, 0u) << r.out;
    nlohmann::json j = nlohmann::json::parse(r.out, nullptr, false);
    ASSERT_FALSE(j.is_discarded()) << r.out;
    ASSERT_TRUE(j.contains("owners") && j["owners"].is_array());
    ASSERT_TRUE(j.contains("schemas") && j["schemas"].is_object());
    for (const char* owner : {"Radio", "source.File", "source.RTL-SDR"}) {
        bool listed = false;
        for (auto& o : j["owners"]) listed = listed || o == owner;
        EXPECT_TRUE(listed) << owner << " missing from owners";
        EXPECT_TRUE(j["schemas"].contains(owner)) << owner << " missing from schemas";
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST(Cli, BadArgsExit2) {
    EXPECT_EQ(runCli(L"--no-such-flag").exitCode, 2u);
    EXPECT_EQ(runCli(L"--freq").exitCode, 2u);             // missing value
    EXPECT_EQ(runCli(L"--freq abc").exitCode, 2u);         // not a number
    EXPECT_EQ(runCli(L"--set novalue").exitCode, 2u);      // no '='
    EXPECT_EQ(runCli(L"--gain loud").exitCode, 2u);
    EXPECT_EQ(runCli(L"--seconds -3").exitCode, 2u);
}

TEST(Cli, FileRunPrintsPeakAndExitsZero) {
    fs::path dir = unicodeTempDir("cli_run");
    fs::create_directories(dir);
    fs::path wav = dir / "tone_100000000Hz.wav";
    zeesdr::test::writeIqWav(wav, zeesdr::test::makeFmTone(250000, 1000, 5000, 2.0, 10000), 250000, true);
    RunResult r = runCli(L"--file " + path(wav) + L" --mode WFM --seconds 3 --config " + path(dir / "cfg") +
                         L" --modules " + path(fs::path(ZEESDR_TEST_MODULES_DIR)) +
                         L" --set core.stream.Radio.sink=\\\"None\\\"");
    EXPECT_EQ(r.exitCode, 0u) << r.out;
    EXPECT_NE(r.out.find("peak"), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("dBFS"), std::string::npos) << r.out;
    EXPECT_EQ(r.out.find("[TELEMETRY]"), std::string::npos) << "TELEMETRY is hidden without --telemetry: " << r.out;
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST(Cli, TelemetryFlagPrintsMeters) {
    fs::path dir = unicodeTempDir("cli_tele");
    fs::create_directories(dir);
    fs::path wav = dir / "tone_100000000Hz.wav";
    zeesdr::test::writeIqWav(wav, zeesdr::test::makeFmTone(250000, 1000, 5000, 2.0, 0), 250000, true);
    RunResult r = runCli(L"--file " + path(wav) + L" --mode WFM --telemetry --seconds 2 --config " + path(dir / "cfg") +
                         L" --modules " + path(fs::path(ZEESDR_TEST_MODULES_DIR)) +
                         L" --set core.stream.Radio.sink=\\\"None\\\"");
    EXPECT_EQ(r.exitCode, 0u) << r.out;
    EXPECT_NE(r.out.find("[TELEMETRY] Radio {\"key\":\"signalDbfs\""), std::string::npos) << r.out;
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST(Cli, PrintsNewEventNames) {
    RunResult r = runCli(L"--list-event-names");
    EXPECT_EQ(r.exitCode, 0u) << r.out;
    for (const char* n : {"TELEMETRY", "VISIBILITY_CHANGED", "FREQUENCY_CHANGED", "VIEW_CHANGED", "MODULES_CHANGED"}) {
        std::string line = std::string(n) + "\n";
        bool found = r.out.find("\n" + line) != std::string::npos || r.out.rfind(line, 0) == 0 ||
                     r.out.find("\n" + std::string(n) + "\r\n") != std::string::npos;
        EXPECT_TRUE(found) << n << " missing from: " << r.out;
    }
}
