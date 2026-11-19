// SPDX-License-Identifier: GPL-3.0-or-later
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

namespace ZeeSDR.Native.Interop;

/// <summary><c>SHELLEXECUTEINFOW</c> (shellapi.h), blittable. 112 bytes on x64 (pinned by <c>InteropLayoutTests</c>).</summary>
[StructLayout(LayoutKind.Sequential)]
internal struct ShellExecuteInfo
{
    public uint CbSize;
    public uint FMask;
    public nint Hwnd;
    public nint LpVerb;
    public nint LpFile;
    public nint LpParameters;
    public nint LpDirectory;
    public int NShow;
    public nint HInstApp;
    public nint LpIdList;
    public nint LpClass;
    public nint HkeyClass;
    public uint DwHotKey;
    public nint HIconOrMonitor;
    public nint HProcess;
}

/// <summary>
/// The one elevated launch in ZeeSDR (plan P8, Global Constraints "Elevation"): <c>ShellExecuteExW</c> with the
/// <c>runas</c> verb, so Windows shows its UAC prompt. Only <c>ElevatedDriverInstaller</c> calls it, and only after the
/// user clicked Install driver. No test calls <see cref="RunElevated"/>: tests inject a fake launch.
/// </summary>
internal static unsafe partial class Shell32
{
    public const uint SeeMaskNoCloseProcess = 0x40;
    public const uint SeeMaskNoAsync = 0x100;
    public const uint SeeMaskFlagNoUi = 0x400;
    public const int SwHide = 0;
    public const uint WaitObject0 = 0;
    public const uint WaitTimeout = 0x102;
    public const int ErrorInvalidHandle = 6;

    /// <summary>
    /// Starts <paramref name="exe"/> elevated (one UAC prompt owned by <paramref name="ownerHwnd"/>) and waits at most
    /// <paramref name="timeout"/> for it to exit. Returns the Win32 error of the launch (0 on success; 1223 when UAC was
    /// declined), the exit code (null on a timeout) and the process handle (still open after a timeout; the caller owns it).
    /// </summary>
    /// <remarks>
    /// <c>ShellExecuteExW</c> runs on its own short-lived STA thread, as .NET's <c>Process.Start</c> does, because shell
    /// execution expects a single-threaded apartment; the wait for the helper stays on the caller's thread-pool thread.
    /// </remarks>
    public static (int Win32Error, int? ExitCode, SafeHandle? Process) RunElevated(string exe, string args, nint ownerHwnd, TimeSpan timeout)
    {
        int error = 0;
        nint process = 0;
        var thread = new Thread(() =>
        {
            fixed (char* verb = "runas")
            fixed (char* file = exe)
            fixed (char* parameters = args)
            {
                var info = new ShellExecuteInfo
                {
                    CbSize = (uint)sizeof(ShellExecuteInfo),
                    FMask = SeeMaskNoCloseProcess | SeeMaskNoAsync | SeeMaskFlagNoUi,
                    Hwnd = ownerHwnd,
                    LpVerb = (nint)verb,
                    LpFile = (nint)file,
                    LpParameters = (nint)parameters,
                    NShow = SwHide,
                };
                if (ShellExecuteExW(&info))
                {
                    process = info.HProcess;
                }
                else
                {
                    error = Marshal.GetLastPInvokeError();
                }
            }
        })
        {
            IsBackground = true,
            Name = "ZeeSDR driver helper launch",
        };
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
        thread.Join();

        if (error != 0)
        {
            return (error, null, null);
        }

        if (process == 0)
        {
            return (ErrorInvalidHandle, null, null);
        }

        var handle = new SafeProcessHandle(process, ownsHandle: true);
        uint waited = WaitForSingleObject(handle, (uint)Math.Clamp(timeout.TotalMilliseconds, 0, uint.MaxValue - 1));
        if (waited == WaitTimeout)
        {
            return (0, null, handle);
        }

        if (waited == WaitObject0 && GetExitCodeProcess(handle, out uint code))
        {
            handle.Dispose();
            return (0, unchecked((int)code), null);
        }

        int waitError = Marshal.GetLastPInvokeError();
        handle.Dispose();
        return (waitError == 0 ? ErrorInvalidHandle : waitError, null, null);
    }

    /// <summary>True while the process (or any waitable handle) is not yet signalled.</summary>
    public static bool IsStillRunning(SafeHandle handle) => WaitForSingleObject(handle, 0) == WaitTimeout;

    [LibraryImport("shell32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static partial bool ShellExecuteExW(ShellExecuteInfo* info);

    [LibraryImport("kernel32.dll", SetLastError = true)]
    private static partial uint WaitForSingleObject(SafeHandle handle, uint milliseconds);

    [LibraryImport("kernel32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static partial bool GetExitCodeProcess(SafeHandle process, out uint exitCode);
}
