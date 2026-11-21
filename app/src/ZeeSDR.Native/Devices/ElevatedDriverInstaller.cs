// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Runtime.InteropServices;
using ZeeSDR.Native.Interop;
using ZeeSDR.Shell.Devices;
using ZeeSDR.Shell.Help;

namespace ZeeSDR.Native.Devices;

/// <summary>
/// Starts <paramref name="exe"/> with <paramref name="args"/> elevated and waits at most <paramref name="timeout"/>.
/// Returns the launch's Win32 error (0 on success, 1223 when UAC was declined), the exit code (null when it didn't exit
/// in time) and the process handle when it is still running (the caller then owns it). The real one is
/// <see cref="ElevatedDriverInstaller.RunElevated"/>; tests inject a fake and never elevate.
/// </summary>
public delegate (int Win32Error, int? ExitCode, SafeHandle? Process) ElevatedLaunch(string exe, string args, nint ownerHwnd, TimeSpan timeout);

/// <summary>
/// Launches <c>zeesdr-driver-helper.exe --install-winusb "&lt;instance id&gt;"</c> elevated (plan P8) and maps its exit
/// code (Task 5: 0 installed, 1 installed + restart, 2 bad arguments, 3 not an RTL-SDR interface 0, 4 not elevated,
/// 5 device not present, 6 no inbox WinUSB node, 7 failed and restored, 8 another install running). It refuses an
/// unsafe instance id and a missing helper without launching, never launches while a previous helper still runs, and
/// keeps the handle of a helper that outlived the timeout so <see cref="IsHelperRunning"/> stays true until it exits (R15).
/// </summary>
public sealed class ElevatedDriverInstaller : IDriverInstaller, IDisposable
{
    /// <summary>The helper's file name, next to <c>ZeeSDR.exe</c>.</summary>
    public const string HelperFileName = "zeesdr-driver-helper.exe";

    /// <summary>How long an elevated helper may run before the install is reported as timed out.</summary>
    public static readonly TimeSpan DefaultTimeout = TimeSpan.FromSeconds(120);

    private const int ErrorFileNotFound = 2;
    private const int ErrorPathNotFound = 3;
    private const int ErrorCancelled = 1223;

    private readonly string helperPath;
    private readonly ElevatedLaunch launch;
    private readonly TimeSpan timeout;
    private readonly object gate = new();
    private SafeHandle? lingering;
    private bool inFlight;
    private int launchCount;

    public ElevatedDriverInstaller(string helperPath, ElevatedLaunch launch, TimeSpan timeout)
    {
        ArgumentException.ThrowIfNullOrEmpty(helperPath);
        this.helperPath = helperPath;
        this.launch = launch ?? throw new ArgumentNullException(nameof(launch));
        this.timeout = timeout;
    }

    /// <summary>The real launch: <c>ShellExecuteExW</c> with <c>runas</c> (one UAC prompt).</summary>
    public static ElevatedLaunch RunElevated { get; } = Shell32.RunElevated;

    /// <summary>The installer the app uses: the helper next to <c>ZeeSDR.exe</c>, the real elevated launch, 120 s.</summary>
    public static ElevatedDriverInstaller ForApp() =>
        new(Path.Combine(AppContext.BaseDirectory, HelperFileName), RunElevated, DefaultTimeout);

    public bool IsAvailable => File.Exists(helperPath);

    /// <summary>How many times the launch was called (tests and the App self-test, R18).</summary>
    internal int LaunchCount => Volatile.Read(ref launchCount);

    public bool IsHelperRunning
    {
        get
        {
            lock (gate)
            {
                if (inFlight)
                {
                    return true;
                }

                if (lingering is null)
                {
                    return false;
                }

                if (!lingering.IsClosed && !lingering.IsInvalid && Shell32.IsStillRunning(lingering))
                {
                    return true;
                }

                lingering.Dispose();
                lingering = null;
                return false;
            }
        }
    }

    public async Task<DriverInstallResult> InstallAsync(string instanceId, nint ownerHwnd, CancellationToken ct)
    {
        if (!DriverInstanceId.IsSafe(instanceId))
        {
            return new DriverInstallResult(DriverInstallOutcome.Refused, -1, "the device id isn't an RTL-SDR interface-0 instance id");
        }

        if (!IsAvailable)
        {
            return new DriverInstallResult(DriverInstallOutcome.HelperMissing, -1, $"{HelperFileName} not found");
        }

        ct.ThrowIfCancellationRequested();
        if (IsHelperRunning)
        {
            return new DriverInstallResult(DriverInstallOutcome.Failed, 8, HelpPack.Embedded.Text(HelpKeys.DriverAlreadyRunning));
        }

        lock (gate)
        {
            if (inFlight)
            {
                return new DriverInstallResult(DriverInstallOutcome.Failed, 8, HelpPack.Embedded.Text(HelpKeys.DriverAlreadyRunning));
            }

            inFlight = true;
        }

        try
        {
            string args = "--install-winusb \"" + instanceId + "\"";
            Interlocked.Increment(ref launchCount);
            (int error, int? exit, SafeHandle? process) = await Task.Run(() => launch(helperPath, args, ownerHwnd, timeout), CancellationToken.None)
                .ConfigureAwait(false);
            if (exit is null && error == 0)
            {
                lock (gate)
                {
                    lingering?.Dispose();
                    lingering = process;
                }

                return new DriverInstallResult(DriverInstallOutcome.TimedOut, -1,
                    string.Create(CultureInfo.InvariantCulture, $"the helper didn't exit within {timeout.TotalSeconds:0} s"));
            }

            process?.Dispose();
            return error != 0 ? MapLaunchError(error) : MapExitCode(exit!.Value);
        }
        finally
        {
            lock (gate)
            {
                inFlight = false;
            }
        }
    }

    /// <summary>The helper's exit code → outcome (Task 7 mapping).</summary>
    public static DriverInstallResult MapExitCode(int exitCode) => exitCode switch
    {
        0 => new(DriverInstallOutcome.Installed, 0, "installed"),
        1 => new(DriverInstallOutcome.InstalledRebootRequired, 1, "installed; restart needed"),
        2 => new(DriverInstallOutcome.Refused, 2, "the helper refused its arguments"),
        3 => new(DriverInstallOutcome.NotAnRtlSdr, 3, "not an RTL-SDR interface 0"),
        4 => new(DriverInstallOutcome.NotElevated, 4, "the helper wasn't elevated"),
        5 => new(DriverInstallOutcome.DeviceGone, 5, "the device isn't present"),
        6 => new(DriverInstallOutcome.NoInboxDriver, 6, "Windows' inbox WinUSB driver wasn't found"),
        8 => new(DriverInstallOutcome.Failed, 8, HelpPack.Embedded.Text(HelpKeys.DriverAlreadyRunning)),
        _ => new(DriverInstallOutcome.Failed, exitCode, string.Create(CultureInfo.InvariantCulture, $"the helper failed (exit {exitCode})")),
    };

    /// <summary>A Win32 error from the launch itself → outcome.</summary>
    public static DriverInstallResult MapLaunchError(int win32Error) => win32Error switch
    {
        ErrorCancelled => new(DriverInstallOutcome.Declined, -1, "UAC declined"),
        ErrorFileNotFound or ErrorPathNotFound => new(DriverInstallOutcome.HelperMissing, -1, $"{HelperFileName} not found"),
        _ => new(DriverInstallOutcome.Failed, -1, string.Create(CultureInfo.InvariantCulture, $"the launch failed (Windows error {win32Error})")),
    };

    public void Dispose()
    {
        lock (gate)
        {
            lingering?.Dispose();
            lingering = null;
        }
    }
}
