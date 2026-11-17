// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics.CodeAnalysis;
using System.Runtime.InteropServices;

namespace ZeeSDR.Native.Interop;

/// <summary>
/// The stuck-engine exit (plan P5). When a <c>zse_*</c> call never returns, the worker holds the engine's API mutex, so
/// neither a clean shutdown nor freeing the objects that call may still use is safe. <c>Environment.Exit</c> is not an
/// option either: it runs DLL detach, which can hang behind that mutex, and exit code 0 would hide the failure. The app
/// logs, flushes the log and calls <see cref="Terminate"/>, as the 1b demo does.
/// </summary>
public static partial class ProcessExit
{
    /// <summary>Ends this process at once with <paramref name="code"/> (no finalizers, no DLL detach). Never returns.</summary>
    [DoesNotReturn]
    public static void Terminate(uint code)
    {
        TerminateProcess(GetCurrentProcess(), code);

        // Not reached: TerminateProcess on the current process does not return. If it somehow failed, still never
        // return to a caller that relies on it.
        Environment.FailFast($"TerminateProcess({code}) failed: {Marshal.GetLastPInvokeError()}");
    }

    [LibraryImport("kernel32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static partial bool TerminateProcess(nint process, uint exitCode);

    [LibraryImport("kernel32.dll")]
    private static partial nint GetCurrentProcess();
}
