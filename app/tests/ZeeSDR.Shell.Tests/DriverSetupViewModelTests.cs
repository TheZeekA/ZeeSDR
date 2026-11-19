// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using Microsoft.Extensions.Time.Testing;
using ZeeSDR.Shell.Devices;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class DriverSetupViewModelTests
{
    public TestContext TestContext { get; set; } = null!;

    private sealed class Rig : IDisposable
    {
        private readonly CancellationToken ct;

        public Rig(TestContext tc)
        {
            ct = tc.CancellationToken;
            Vm = new DriverSetupViewModel(Probe, Installer, Help, Ui, Time);
            Vm.PropertyChanged += (_, e) => Changed.Add(e.PropertyName ?? "");
        }

        public FakeTimeProvider Time { get; } = new(new DateTimeOffset(2026, 11, 20, 8, 0, 0, TimeSpan.Zero));

        public QueueDispatcher Ui { get; } = new();

        public FakeUsbProbe Probe { get; } = new();

        public FakeDriverInstaller Installer { get; } = new();

        public HelpPack Help { get; } = HelpPack.Embedded;

        public DriverSetupViewModel Vm { get; }

        public List<string> Changed { get; } = [];

        public void Complete(Task t)
        {
            Bounded.Wait(() =>
            {
                Ui.RunAll();
                return t.IsCompleted;
            }, Bounded.Io, "view-model task", ct);
            t.GetAwaiter().GetResult();
            Ui.RunAll();
        }

        public void Refresh() => Complete(Vm.RefreshAsync());

        public void Install() => Complete(Vm.InstallCommand.ExecuteAsync(null));

        public void Dispose() => Vm.Dispose();
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ReadyWhenWinUsb()
    {
        using var rig = new Rig(TestContext);
        Assert.AreEqual(DriverState.Checking, rig.Vm.State);
        Assert.AreEqual(RadioFinding.Looking, rig.Vm.Finding);
        rig.Probe.Devices.Add(FakeUsbProbe.Parent());
        rig.Probe.Devices.Add(FakeUsbProbe.Dongle("WinUSB"));

        rig.Refresh();

        Assert.AreEqual(DriverState.Ready, rig.Vm.State);
        Assert.AreEqual(RadioFinding.Ready, rig.Vm.Finding);
        Assert.HasCount(1, rig.Vm.Dongles);
        Assert.IsNull(rig.Vm.Target);
        Assert.IsFalse(rig.Vm.InstallCommand.CanExecute(null));
        CollectionAssert.Contains(rig.Changed, nameof(IDriverSetup.Finding), "the wizard hears the finding change");
    }

    /// <summary>A dongle already on Zadig's libusbK or libusb0 is ready: the page never offers to replace a working driver.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ReadyWhenZadigLibUsb()
    {
        foreach (string service in new[] { "libusbK", "libusb0" })
        {
            using var rig = new Rig(TestContext);
            rig.Probe.Devices.Add(FakeUsbProbe.Dongle(service));

            rig.Refresh();

            Assert.AreEqual(DriverState.Ready, rig.Vm.State, service);
            Assert.AreEqual(RadioFinding.Ready, rig.Vm.Finding, service);
            Assert.IsNull(rig.Vm.Target, service);
            Assert.IsFalse(rig.Vm.InstallCommand.CanExecute(null), service);
            Task<bool> needs = rig.Vm.NeedsDriverAsync(TestContext.CancellationToken);
            rig.Complete(needs);
            Assert.IsFalse(needs.Result, service);
        }
    }

    /// <summary>
    /// After an install that finishes off the UI thread, the re-probe still starts on the UI thread (RefreshAsync owns
    /// UI-thread state).
    /// </summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ReprobeAfterInstallRunsOnUiThread()
    {
        using var rig = new Rig(TestContext);
        rig.Probe.Devices.Add(FakeUsbProbe.Dongle(null));
        rig.Refresh();
        rig.Installer.Gate = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        rig.Installer.OnInstall = () =>
        {
            rig.Probe.Devices.Clear();
            rig.Probe.Devices.Add(FakeUsbProbe.Dongle("WinUSB"));
        };
        int uiThread = Environment.CurrentManagedThreadId;

        Task install = rig.Vm.InstallCommand.ExecuteAsync(null);
        rig.Installer.Gate.SetResult(); // the install's continuation now runs on the thread pool
        rig.Complete(install);

        Assert.AreEqual(DriverState.Installed, rig.Vm.State);
        Assert.AreEqual(2, rig.Probe.Calls, "re-probed after the install");
        CollectionAssert.AreEqual(new[] { uiThread, uiThread }, rig.Probe.CallThreads, "every probe starts on the UI thread");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NotFoundWhenNoDongle()
    {
        using var rig = new Rig(TestContext);
        rig.Probe.Devices.Add(FakeUsbProbe.Parent());
        rig.Refresh();
        Assert.AreEqual(DriverState.NotFound, rig.Vm.State);
        Assert.AreEqual(RadioFinding.NotFound, rig.Vm.Finding);
        Assert.IsNull(rig.Vm.ResultText);
    }

    /// <summary>With no dongle the page still explains Install driver (Windows will ask) without claiming one was found.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NotFoundExplainsWithoutClaimingADevice()
    {
        using var rig = new Rig(TestContext);
        rig.Refresh();

        Assert.AreEqual(DriverState.NotFound, rig.Vm.State);
        StringAssert.Contains(rig.Vm.Explanation, "Windows will ask");
        Assert.IsFalse(rig.Vm.Explanation.Contains("found your", StringComparison.Ordinal), rig.Vm.Explanation);
        Assert.IsFalse(rig.Vm.InstallCommand.CanExecute(null));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NeedsDriverExplainsDevice()
    {
        using var rig = new Rig(TestContext);
        rig.Probe.Devices.Add(FakeUsbProbe.Dongle(null, name: "Blog V4 dongle"));

        rig.Refresh();

        Assert.AreEqual(DriverState.NeedsDriver, rig.Vm.State);
        Assert.AreEqual(RadioFinding.NeedsDriver, rig.Vm.Finding);
        Assert.AreEqual(FakeUsbProbe.Interface0, rig.Vm.Target?.InstanceId);
        StringAssert.Contains(rig.Vm.Explanation, "Blog V4 dongle");
        StringAssert.Contains(rig.Vm.Explanation, "Windows will ask");
        Assert.IsFalse(rig.Vm.Explanation.Contains("{device}", StringComparison.Ordinal));
        Assert.IsTrue(rig.Vm.InstallCommand.CanExecute(null));
        Assert.IsFalse(rig.Vm.ShowGuidance);
        Assert.IsNotEmpty(rig.Vm.GuidanceSteps);
        Assert.AreEqual(0, rig.Installer.Launches, "nothing launches before a click");
        rig.Time.Advance(TimeSpan.FromMinutes(10));
        rig.Ui.RunAll();
        Assert.AreEqual(0, rig.Installer.Launches, "nothing launches from a timer");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void InstallSuccessReprobesAndRefreshesEngine()
    {
        using var rig = new Rig(TestContext);
        rig.Probe.Devices.Add(FakeUsbProbe.Dongle("RTL2832UBDA"));
        rig.Refresh();
        int engineRefreshes = 0;
        rig.Vm.RefreshEngineDevices = () =>
        {
            engineRefreshes++;
            return Task.CompletedTask;
        };
        rig.Vm.OwnerWindow = 1234;
        rig.Installer.OnInstall = () =>
        {
            rig.Probe.Devices.Clear();
            rig.Probe.Devices.Add(FakeUsbProbe.Dongle("WinUSB"));
        };
        int probesBefore = rig.Probe.Calls;

        rig.Install();

        Assert.AreEqual(1, rig.Installer.Launches);
        CollectionAssert.AreEqual(new[] { FakeUsbProbe.Interface0 }, rig.Installer.InstanceIds);
        Assert.AreEqual(DriverState.Installed, rig.Vm.State);
        Assert.AreEqual(RadioFinding.Ready, rig.Vm.Finding);
        Assert.AreEqual(rig.Help.Text(HelpKeys.DriverInstalled), rig.Vm.ResultText);
        Assert.IsFalse(rig.Vm.ShowGuidance);
        Assert.AreEqual(probesBefore + 1, rig.Probe.Calls, "re-probed after the install");
        Assert.AreEqual(DongleDriver.WinUsb, rig.Vm.Dongles.Single().Driver);
        Assert.AreEqual(1, engineRefreshes, "the engine lists RTL-SDRs again");
        Assert.IsFalse(rig.Vm.InstallCommand.CanExecute(null));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void DeclinedOffersGuidanceAndNoRetry()
    {
        using var rig = new Rig(TestContext);
        rig.Probe.Devices.Add(FakeUsbProbe.Dongle(null));
        rig.Refresh();
        rig.Installer.Result = new DriverInstallResult(DriverInstallOutcome.Declined, -1, "UAC declined");

        rig.Install();

        Assert.AreEqual(DriverState.Declined, rig.Vm.State);
        Assert.AreEqual(rig.Help.Text(HelpKeys.DriverDeclined), rig.Vm.ResultText);
        StringAssert.Contains(rig.Vm.ResultText, "Nothing changed");
        Assert.IsTrue(rig.Vm.ShowGuidance);
        rig.Time.Advance(TimeSpan.FromMinutes(10));
        rig.Ui.RunAll();
        rig.Refresh(); // the wizard coming back to the radio page
        Assert.AreEqual(1, rig.Installer.Launches, "never a second UAC prompt without a new click");
        Assert.AreEqual(DriverState.Declined, rig.Vm.State, "a probe that still needs a driver keeps the result");
        Assert.IsTrue(rig.Vm.ShowGuidance);
        Assert.IsTrue(rig.Vm.InstallCommand.CanExecute(null), "the user may click again");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void InstallIsNotReentrant()
    {
        using var rig = new Rig(TestContext);
        rig.Probe.Devices.Add(FakeUsbProbe.Dongle(null));
        rig.Refresh();
        rig.Installer.Gate = new TaskCompletionSource();

        Task first = rig.Vm.InstallCommand.ExecuteAsync(null);
        Assert.AreEqual(DriverState.Installing, rig.Vm.State);
        Assert.IsFalse(rig.Vm.InstallCommand.CanExecute(null), "disabled while installing");
        rig.Vm.InstallCommand.Execute(null);
        Task second = rig.Vm.InstallCommand.ExecuteAsync(null);
        rig.Refresh();
        Assert.AreEqual(DriverState.Installing, rig.Vm.State, "a probe during the install doesn't change the state");
        Assert.AreEqual(1, rig.Installer.Launches);

        rig.Installer.Result = new DriverInstallResult(DriverInstallOutcome.Failed, 7, "failed");
        rig.Installer.Gate.SetResult();
        rig.Complete(first);
        rig.Complete(second);

        Assert.AreEqual(1, rig.Installer.Launches, "still one launch");
        Assert.AreEqual(DriverState.Failed, rig.Vm.State);
        Assert.AreEqual(rig.Help.Text(HelpKeys.DriverFailed), rig.Vm.ResultText);
        Assert.IsFalse(rig.Vm.ResultText!.Contains("Nothing changed", StringComparison.Ordinal));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void DeviceGoneSaysPlugBackIn()
    {
        using var rig = new Rig(TestContext);
        rig.Probe.Devices.Add(FakeUsbProbe.Dongle(null));
        rig.Refresh();
        rig.Installer.Result = new DriverInstallResult(DriverInstallOutcome.DeviceGone, 5, "gone");

        rig.Install();

        Assert.AreEqual(DriverState.Failed, rig.Vm.State);
        StringAssert.Contains(rig.Vm.ResultText, "Plug it back in");
        StringAssert.Contains(rig.Vm.ResultText, "Nothing changed");
        Assert.IsTrue(rig.Vm.ShowGuidance);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void HelperMissingShowsGuidanceWithoutLaunch()
    {
        using var rig = new Rig(TestContext);
        rig.Installer.IsAvailable = false;
        rig.Probe.Devices.Add(FakeUsbProbe.Dongle(null));

        rig.Refresh();

        Assert.AreEqual(DriverState.HelperMissing, rig.Vm.State);
        Assert.AreEqual(RadioFinding.NeedsDriver, rig.Vm.Finding);
        Assert.AreEqual(rig.Help.Text(HelpKeys.DriverHelperMissing), rig.Vm.ResultText);
        Assert.IsTrue(rig.Vm.ShowGuidance);
        Assert.IsFalse(rig.Vm.InstallCommand.CanExecute(null));
        rig.Install();
        Assert.AreEqual(0, rig.Installer.Launches);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ProbeTimeoutIsNotFound()
    {
        using var rig = new Rig(TestContext);
        rig.Probe.Hang = true;

        Task refresh = rig.Vm.RefreshAsync();
        Assert.AreSame(refresh, rig.Vm.RefreshAsync(), "a probe in flight is joined, not doubled");
        Assert.AreEqual(1, rig.Probe.Calls);
        rig.Time.Advance(TimeSpan.FromSeconds(4.9));
        rig.Ui.RunAll();
        Assert.IsFalse(refresh.IsCompleted, "still waiting before 5 s");
        rig.Time.Advance(TimeSpan.FromSeconds(0.2));
        rig.Complete(refresh);

        Assert.AreEqual(DriverState.NotFound, rig.Vm.State);
        Assert.AreEqual(rig.Help.Text(HelpKeys.DriverProbeSlow), rig.Vm.ResultText);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void TimedOutKeepsButtonDisabledWhileHelperRuns()
    {
        using var rig = new Rig(TestContext);
        rig.Probe.Devices.Add(FakeUsbProbe.Dongle(null));
        rig.Refresh();
        rig.Installer.Result = new DriverInstallResult(DriverInstallOutcome.TimedOut, -1, "timed out");
        rig.Installer.OnInstall = () => rig.Installer.IsHelperRunning = true;

        rig.Install();

        Assert.AreEqual(DriverState.Installing, rig.Vm.State, "installing while the helper lives");
        Assert.AreEqual(rig.Help.Text(HelpKeys.DriverTimedOut), rig.Vm.ResultText);
        Assert.IsFalse(rig.Vm.InstallCommand.CanExecute(null));
        for (int i = 0; i < 30; i++)
        {
            rig.Time.Advance(DriverSetupViewModel.HelperPollInterval);
            rig.Ui.RunAll();
        }

        Assert.AreEqual(DriverState.Installing, rig.Vm.State);
        Assert.IsFalse(rig.Vm.InstallCommand.CanExecute(null), "still disabled after 30 s of a running helper");

        rig.Installer.IsHelperRunning = false;
        rig.Time.Advance(DriverSetupViewModel.HelperPollInterval);
        rig.Ui.RunAll();

        Assert.AreEqual(DriverState.Failed, rig.Vm.State);
        Assert.IsTrue(rig.Vm.ShowGuidance, "the guidance shows once the helper has gone");
        Assert.IsTrue(rig.Vm.InstallCommand.CanExecute(null));
        Assert.AreEqual(1, rig.Installer.Launches, "never relaunched");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void TimedOutHelperThatFinishesIsInstalled()
    {
        using var rig = new Rig(TestContext);
        rig.Probe.Devices.Add(FakeUsbProbe.Dongle(null));
        rig.Refresh();
        rig.Installer.Result = new DriverInstallResult(DriverInstallOutcome.TimedOut, -1, "timed out");
        rig.Installer.OnInstall = () => rig.Installer.IsHelperRunning = true;
        rig.Install();

        rig.Probe.Devices.Clear();
        rig.Probe.Devices.Add(FakeUsbProbe.Dongle("WinUSB"));
        rig.Installer.IsHelperRunning = false;
        rig.Time.Advance(DriverSetupViewModel.HelperPollInterval);
        rig.Ui.RunAll();

        Assert.AreEqual(DriverState.Installed, rig.Vm.State);
        Assert.IsFalse(rig.Vm.ShowGuidance);
    }

    public static IEnumerable<object[]> OutcomeTable =>
    [
        [DriverInstallOutcome.Installed, 0, DriverState.Installed, HelpKeys.DriverInstalled, false],
        [DriverInstallOutcome.InstalledRebootRequired, 1, DriverState.Installed, HelpKeys.DriverRebootNeeded, false],
        [DriverInstallOutcome.Declined, -1, DriverState.Declined, HelpKeys.DriverDeclined, true],
        [DriverInstallOutcome.HelperMissing, -1, DriverState.HelperMissing, HelpKeys.DriverHelperMissing, true],
        [DriverInstallOutcome.DeviceGone, 5, DriverState.Failed, HelpKeys.DriverDeviceGone, true],
        [DriverInstallOutcome.NotAnRtlSdr, 3, DriverState.Failed, HelpKeys.DriverNotAnRtlSdr, true],
        [DriverInstallOutcome.NotElevated, 4, DriverState.Failed, HelpKeys.DriverNotElevated, true],
        [DriverInstallOutcome.Refused, 2, DriverState.Failed, HelpKeys.DriverRefused, true],
        [DriverInstallOutcome.NoInboxDriver, 6, DriverState.Failed, HelpKeys.DriverNoInboxDriver, true],
        [DriverInstallOutcome.TimedOut, -1, DriverState.Failed, HelpKeys.DriverTimedOut, true],
        [DriverInstallOutcome.Failed, 7, DriverState.Failed, HelpKeys.DriverFailed, true],
        [DriverInstallOutcome.Failed, 8, DriverState.Failed, HelpKeys.DriverAlreadyRunning, true],
        [DriverInstallOutcome.Failed, 42, DriverState.Failed, HelpKeys.DriverFailed, true],
    ];

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    [DynamicData(nameof(OutcomeTable))]
    public void EveryOutcomeMapsPerTable(DriverInstallOutcome outcome, int exit, DriverState expected, string key, bool guidance)
    {
        using var rig = new Rig(TestContext);
        rig.Probe.Devices.Add(FakeUsbProbe.Dongle(null));
        rig.Refresh();
        rig.Installer.Result = new DriverInstallResult(outcome, exit, "detail");

        rig.Install();

        Assert.AreEqual(expected, rig.Vm.State, outcome.ToString());
        // An install re-probes; the fake still says "no driver", which keeps "installed" (a restart may be needed).
        Assert.AreEqual(rig.Help.Text(key), rig.Vm.ResultText, outcome.ToString());
        Assert.AreEqual(guidance, rig.Vm.ShowGuidance, outcome.ToString());
        Assert.AreEqual(1, rig.Installer.Launches);
        bool maySayNothingChanged = outcome is DriverInstallOutcome.Declined or DriverInstallOutcome.HelperMissing or
            DriverInstallOutcome.NotElevated or DriverInstallOutcome.Refused or DriverInstallOutcome.NotAnRtlSdr or DriverInstallOutcome.DeviceGone;
        if (!maySayNothingChanged)
        {
            Assert.IsFalse(rig.Vm.ResultText!.Contains("Nothing changed", StringComparison.Ordinal), $"R4: {outcome} must not say it");
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NeedsDriverAsyncReportsProbe()
    {
        using var rig = new Rig(TestContext);
        rig.Probe.Devices.Add(FakeUsbProbe.Dongle("RTL2832UBDA"));
        Task<bool> needs = rig.Vm.NeedsDriverAsync(TestContext.CancellationToken);
        rig.Complete(needs);
        Assert.IsTrue(needs.Result);

        rig.Probe.Devices.Clear();
        rig.Probe.Devices.Add(FakeUsbProbe.Dongle("WinUSB"));
        needs = rig.Vm.NeedsDriverAsync(TestContext.CancellationToken);
        rig.Complete(needs);
        Assert.IsFalse(needs.Result);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FindingRaisesPropertyChangedOnlyWhenItChanges()
    {
        using var rig = new Rig(TestContext);
        var findings = new List<RadioFinding>();
        ((INotifyPropertyChanged)rig.Vm).PropertyChanged += (_, e) =>
        {
            if (e.PropertyName == nameof(IDriverSetup.Finding))
            {
                findings.Add(rig.Vm.Finding);
            }
        };
        rig.Probe.Devices.Add(FakeUsbProbe.Dongle(null));
        rig.Refresh();
        rig.Installer.Result = new DriverInstallResult(DriverInstallOutcome.Declined, -1, "x");
        rig.Install(); // NeedsDriver -> Installing -> Declined: all "needs driver"

        CollectionAssert.AreEqual(new[] { RadioFinding.NeedsDriver }, findings);
        Assert.IsFalse(findings.Contains(RadioFinding.Network));
    }
}
