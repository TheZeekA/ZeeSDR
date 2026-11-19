// SPDX-License-Identifier: GPL-3.0-or-later
using System.Runtime.InteropServices;
using ZeeSDR.Native.Devices;
using ZeeSDR.Shell.Devices;
using ZeeSDR.Shell.Help;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Native.Tests;

/// <summary>
/// The installer with an injected launch: no test here elevates, shows UAC or runs the helper (Global Constraints).
/// </summary>
[TestClass]
public class ElevatedDriverInstallerTests
{
    private const string Id = @"USB\VID_0BDA&PID_2838&MI_00\6&1A2B3C4D&0&0000";

    public TestContext TestContext { get; set; } = null!;

    private static string FakeHelper()
    {
        string path = Path.Combine(TestPaths.NewTempDir("helper"), ElevatedDriverInstaller.HelperFileName);
        File.WriteAllBytes(path, []);
        return path;
    }

    private DriverInstallResult Install(ElevatedDriverInstaller installer, string id = Id) =>
        Bounded.RunAsync(() => installer.InstallAsync(id, 0, TestContext.CancellationToken), Bounded.Io, "install",
            TestContext.CancellationToken).GetAwaiter().GetResult();

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void MapsEveryExitCode()
    {
        (int? Exit, int Error, DriverInstallOutcome Outcome)[] cases =
        [
            (0, 0, DriverInstallOutcome.Installed),
            (1, 0, DriverInstallOutcome.InstalledRebootRequired),
            (2, 0, DriverInstallOutcome.Refused),
            (3, 0, DriverInstallOutcome.NotAnRtlSdr),
            (4, 0, DriverInstallOutcome.NotElevated),
            (5, 0, DriverInstallOutcome.DeviceGone),
            (6, 0, DriverInstallOutcome.NoInboxDriver),
            (7, 0, DriverInstallOutcome.Failed),
            (8, 0, DriverInstallOutcome.Failed),
            (42, 0, DriverInstallOutcome.Failed),
            (null, 1223, DriverInstallOutcome.Declined),
            (null, 2, DriverInstallOutcome.HelperMissing),
            (null, 5, DriverInstallOutcome.Failed),
            (null, 0, DriverInstallOutcome.TimedOut),
        ];
        string helper = FakeHelper();

        foreach ((int? exit, int error, DriverInstallOutcome outcome) in cases)
        {
            string? seenArgs = null;
            using var installer = new ElevatedDriverInstaller(helper, (exe, args, _, timeout) =>
            {
                Assert.AreEqual(helper, exe);
                Assert.AreEqual(TimeSpan.FromSeconds(120), timeout);
                seenArgs = args;
                return (error, exit, null);
            }, ElevatedDriverInstaller.DefaultTimeout);

            DriverInstallResult r = Install(installer);

            string what = $"exit {(exit is null ? "none" : exit.Value.ToString(System.Globalization.CultureInfo.InvariantCulture))}, error {error}";
            Assert.AreEqual(outcome, r.Outcome, what);
            Assert.AreEqual(1, installer.LaunchCount, what);
            Assert.AreEqual("--install-winusb \"" + Id + "\"", seenArgs, what);
            if (exit is { } code)
            {
                Assert.AreEqual(code, r.ExitCode, what);
            }

            if (exit == 8)
            {
                Assert.AreEqual(HelpPack.Embedded.Text(HelpKeys.DriverAlreadyRunning), r.Detail);
            }
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void RefusesUnsafeIdWithoutLaunching()
    {
        int launches = 0;
        using var installer = new ElevatedDriverInstaller(FakeHelper(), (_, _, _, _) =>
        {
            launches++;
            return (0, 0, null);
        }, ElevatedDriverInstaller.DefaultTimeout);

        foreach (string id in new[] { @"USB\VID_0BDA&PID_2838\00000001", Id + "\" --x \"", @"USB\VID_0BDA&PID_2838&MI_00\..\x", "" })
        {
            Assert.AreEqual(DriverInstallOutcome.Refused, Install(installer, id).Outcome, id);
        }

        Assert.AreEqual(0, launches);
        Assert.AreEqual(0, installer.LaunchCount);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void MissingHelperIsReported()
    {
        string missing = Path.Combine(TestPaths.NewTempDir("helper"), ElevatedDriverInstaller.HelperFileName);
        using var installer = new ElevatedDriverInstaller(missing, (_, _, _, _) => (0, 0, null), ElevatedDriverInstaller.DefaultTimeout);

        Assert.IsFalse(installer.IsAvailable);
        Assert.AreEqual(DriverInstallOutcome.HelperMissing, Install(installer).Outcome);
        Assert.AreEqual(0, installer.LaunchCount);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void TimedOutHelperKeepsRunningUntilItExits()
    {
        // A waitable stand-in for the helper's process handle: unsignalled = still running (R15).
        using var helperProcess = new ManualResetEvent(false);
        int launches = 0;
        using var installer = new ElevatedDriverInstaller(FakeHelper(), (_, _, _, _) =>
        {
            launches++;
            return (0, null, helperProcess.SafeWaitHandle);
        }, TimeSpan.FromSeconds(1));

        Assert.AreEqual(DriverInstallOutcome.TimedOut, Install(installer).Outcome);
        Assert.IsTrue(installer.IsHelperRunning, "the helper outlived the timeout");

        DriverInstallResult again = Install(installer);
        Assert.AreEqual(DriverInstallOutcome.Failed, again.Outcome, "no second launch while the helper runs");
        Assert.AreEqual(8, again.ExitCode);
        Assert.AreEqual(1, launches);

        helperProcess.Set();
        Assert.IsFalse(installer.IsHelperRunning, "the helper exited");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void RunningWhileLaunchInFlight()
    {
        using var release = new ManualResetEventSlim(false);
        using var entered = new ManualResetEventSlim(false);
        using var installer = new ElevatedDriverInstaller(FakeHelper(), (_, _, _, _) =>
        {
            entered.Set();
            release.Wait(TimeSpan.FromSeconds(20));
            return (0, 0, null);
        }, ElevatedDriverInstaller.DefaultTimeout);

        Task<DriverInstallResult> first = installer.InstallAsync(Id, 0, TestContext.CancellationToken);
        Bounded.Wait(() => entered.IsSet, Bounded.Io, "launch entered", TestContext.CancellationToken);
        Assert.IsTrue(installer.IsHelperRunning, "in flight counts as running");
        release.Set();
        Bounded.Wait(() => first.IsCompleted, Bounded.Io, "install done", TestContext.CancellationToken);
        Assert.AreEqual(DriverInstallOutcome.Installed, first.Result.Outcome);
        Assert.IsFalse(installer.IsHelperRunning);
    }
}
