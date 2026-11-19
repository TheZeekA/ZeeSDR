// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Devices;

/// <summary>How a driver install ended (plan P8, Task 7 mapping of the helper's exit codes 0–8).</summary>
public enum DriverInstallOutcome
{
    /// <summary>Exit 0: WinUSB is installed.</summary>
    Installed,

    /// <summary>Exit 1: WinUSB is installed and Windows wants a restart.</summary>
    InstalledRebootRequired,

    /// <summary>The UAC prompt was answered No (Win32 error 1223). Nothing changed.</summary>
    Declined,

    /// <summary>Exit 2, or an unsafe instance id refused before any launch. Nothing changed.</summary>
    Refused,

    /// <summary>Exit 3: the helper found the device isn't an RTL-SDR interface 0. Nothing changed.</summary>
    NotAnRtlSdr,

    /// <summary>Exit 4: the helper ran without elevation. Nothing changed.</summary>
    NotElevated,

    /// <summary>Exit 5: the device was unplugged. Nothing changed.</summary>
    DeviceGone,

    /// <summary>Exit 6: Windows' inbox WinUSB driver node wasn't found.</summary>
    NoInboxDriver,

    /// <summary>Exit 7, 8 (another install running) or any other code, or a launch error.</summary>
    Failed,

    /// <summary>The helper didn't exit within the timeout (120 s); it may still be running.</summary>
    TimedOut,

    /// <summary>The helper exe isn't next to ZeeSDR. Nothing was launched.</summary>
    HelperMissing,
}

/// <summary>The result of one install attempt. <see cref="ExitCode"/> is the helper's exit code, or -1 when it didn't run or exit.</summary>
public sealed record DriverInstallResult(DriverInstallOutcome Outcome, int ExitCode, string Detail);

/// <summary>Installs WinUSB on one RTL-SDR interface-0 instance through the elevated helper (plan P8).</summary>
public interface IDriverInstaller
{
    /// <summary>The helper exe exists.</summary>
    bool IsAvailable { get; }

    /// <summary>A launched helper is still running: in flight, or alive after a timeout (R15).</summary>
    bool IsHelperRunning { get; }

    /// <summary>
    /// Launches the helper for <paramref name="instanceId"/> (one UAC prompt, owned by <paramref name="ownerHwnd"/>).
    /// Called only from a user's click on Install driver; never retried.
    /// </summary>
    Task<DriverInstallResult> InstallAsync(string instanceId, nint ownerHwnd, CancellationToken ct);
}
