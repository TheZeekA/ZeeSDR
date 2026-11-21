// SPDX-License-Identifier: GPL-3.0-or-later
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using ZeeSDR.Shell.Devices;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>Where the driver page is (plan P8, R40).</summary>
public enum DriverState { Checking, Ready, NeedsDriver, NotFound, Installing, Installed, Declined, Failed, HelperMissing }

/// <summary>
/// The driver page (plan P8, P9, §6.6, §13): finds the RTL-SDR without elevation, explains what installing WinUSB does,
/// and launches the elevated helper only when the user clicks <see cref="InstallCommand"/>. Whatever goes wrong, it
/// offers the Zadig steps. It never launches by itself, never retries, and keeps the button disabled while a launched
/// helper is still running (R15). It is also the wizard's radio check (<see cref="IDriverSetup"/>).
/// UI thread only: probe and install results are applied on the UI dispatcher.
/// </summary>
public sealed class DriverSetupViewModel : ObservableObject, IDriverSetup, IDisposable
{
    /// <summary>The longest a USB probe may take before the page says "not found" with the slow-probe hint.</summary>
    public static readonly TimeSpan ProbeTimeout = TimeSpan.FromSeconds(5);

    /// <summary>How often a timed-out install checks whether the helper has exited (R15).</summary>
    public static readonly TimeSpan HelperPollInterval = TimeSpan.FromSeconds(1);

    private readonly IUsbProbe probe;
    private readonly IDriverInstaller installer;
    private readonly HelpPack help;
    private readonly IUiDispatcher ui;
    private readonly TimeProvider time;
    private readonly AsyncRelayCommand install;
    private readonly RelayCommand showGuidance;

    private DriverState state = DriverState.Checking;
    private IReadOnlyList<RtlDongle> dongles = [];
    private RtlDongle? target;
    private string? resultText;
    private bool showGuidanceFlag;
    private Task? refreshing;
    private ITimer? helperWatch;
    private bool disposed;

    public DriverSetupViewModel(IUsbProbe probe, IDriverInstaller installer, HelpPack help, IUiDispatcher ui, TimeProvider time)
    {
        this.probe = probe ?? throw new ArgumentNullException(nameof(probe));
        this.installer = installer ?? throw new ArgumentNullException(nameof(installer));
        this.help = help ?? throw new ArgumentNullException(nameof(help));
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        install = new AsyncRelayCommand(InstallAsync, CanInstall);
        showGuidance = new RelayCommand(() => ShowGuidance = true);
        GuidanceSteps = help.Lines(HelpKeys.DriverZadigSteps);
    }

    /// <summary>Diagnostics sink (the app's log). Never shown to the user.</summary>
    public Action<string>? Log { get; set; }

    /// <summary>After an install succeeds: asks the engine to list RTL-SDRs again (<c>source.RTL-SDR/refresh</c>). Set by the composition.</summary>
    public Func<Task>? RefreshEngineDevices { get; set; }

    /// <summary>The window that owns the UAC prompt.</summary>
    public nint OwnerWindow { get; set; }

    public DriverState State
    {
        get => state;
        private set
        {
            RadioFinding before = Finding;
            if (SetProperty(ref state, value))
            {
                if (Finding != before)
                {
                    OnPropertyChanged(nameof(Finding));
                }

                install.NotifyCanExecuteChanged();
            }
        }
    }

    /// <summary>The wizard's view of <see cref="State"/> (never <see cref="RadioFinding.Network"/>).</summary>
    public RadioFinding Finding => state switch
    {
        DriverState.Checking => RadioFinding.Looking,
        DriverState.Ready or DriverState.Installed => RadioFinding.Ready,
        DriverState.NotFound => RadioFinding.NotFound,
        _ => RadioFinding.NeedsDriver,
    };

    /// <summary>Every RTL-SDR interface-0 instance the last probe found.</summary>
    public IReadOnlyList<RtlDongle> Dongles
    {
        get => dongles;
        private set => SetProperty(ref dongles, value);
    }

    /// <summary>The first dongle that needs a driver, or null.</summary>
    public RtlDongle? Target
    {
        get => target;
        private set
        {
            if (SetProperty(ref target, value))
            {
                OnPropertyChanged(nameof(Explanation));
                install.NotifyCanExecuteChanged();
            }
        }
    }

    /// <summary>
    /// What Install driver will do, naming the device (help pack <c>driver.explain</c>); with no device that needs a
    /// driver, the same explanation without claiming one was found (<c>driver.explainNoDevice</c>).
    /// </summary>
    public string Explanation => target is { } t
        ? help.Text(HelpKeys.DriverExplain).Replace("{device}", t.Name, StringComparison.Ordinal)
        : help.Text(HelpKeys.DriverExplainNoDevice);

    /// <summary>The guided Zadig steps (help pack <c>driver.zadigSteps</c>).</summary>
    public IReadOnlyList<string> GuidanceSteps { get; }

    /// <summary>The sentence about the last probe or install, or null.</summary>
    public string? ResultText
    {
        get => resultText;
        private set => SetProperty(ref resultText, value);
    }

    /// <summary>True when the Zadig steps are shown.</summary>
    public bool ShowGuidance
    {
        get => showGuidanceFlag;
        private set => SetProperty(ref showGuidanceFlag, value);
    }

    /// <summary>Install driver: one UAC prompt for <see cref="Target"/>. Enabled per R15 and the state table.</summary>
    public IAsyncRelayCommand InstallCommand => install;

    /// <summary>Shows the Zadig steps.</summary>
    public IRelayCommand ShowGuidanceCommand => showGuidance;

    /// <summary>
    /// Probes the USB devices (bounded at <see cref="ProbeTimeout"/>) and updates the state. A probe already running is
    /// joined, never doubled. While an install runs the probe result only updates the device list.
    /// </summary>
    public Task RefreshAsync()
    {
        if (disposed)
        {
            return Task.CompletedTask;
        }

        if (refreshing is { IsCompleted: false })
        {
            return refreshing;
        }

        refreshing = RefreshCoreAsync();
        return refreshing;
    }

    /// <summary>
    /// For <see cref="MainViewModel.RtlNeedsDriverAsync"/>: probes again and says whether an RTL-SDR is present that
    /// needs a driver.
    /// </summary>
    public async Task<bool> NeedsDriverAsync(CancellationToken ct)
    {
        await RefreshAsync().WaitAsync(ct).ConfigureAwait(false);
        bool needs = false;
        // target and state belong to the UI thread: read them there, not on the pool thread the await resumed on.
        await OnUiAsync(() => needs = target is not null &&
                                      state is DriverState.NeedsDriver or DriverState.Declined or DriverState.Failed or DriverState.HelperMissing)
            .ConfigureAwait(false);
        return needs;
    }

    public void Dispose()
    {
        disposed = true;
        helperWatch?.Dispose();
        helperWatch = null;
    }

    private bool CanInstall() =>
        !disposed && target is not null && state is DriverState.NeedsDriver or DriverState.Declined or DriverState.Failed &&
        installer.IsAvailable && !installer.IsHelperRunning;

    private async Task RefreshCoreAsync()
    {
        ProbeResult r = await ProbeAsync().ConfigureAwait(false);
        await OnUiAsync(() => ApplyProbe(r)).ConfigureAwait(false);
    }

    private async Task<ProbeResult> ProbeAsync()
    {
        using var cts = new CancellationTokenSource(ProbeTimeout, time);
        try
        {
            Task<IReadOnlyList<UsbDeviceRecord>> enumerate = probe.EnumerateAsync(cts.Token);
            IReadOnlyList<UsbDeviceRecord> records = await enumerate.WaitAsync(ProbeTimeout, time).ConfigureAwait(false);
            return new ProbeResult(DriverClassifier.Classify(records), Slow: false);
        }
        catch (Exception ex) when (ex is TimeoutException or OperationCanceledException)
        {
            Log?.Invoke($"driver: USB probe took longer than {ProbeTimeout.TotalSeconds:0} s");
            return new ProbeResult([], Slow: true);
        }
#pragma warning disable CA1031 // A failed probe is "not found"; the log says why.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            Log?.Invoke($"driver: USB probe failed: {ex.Message}");
            return new ProbeResult([], Slow: false);
        }
    }

    private void ApplyProbe(ProbeResult r)
    {
        if (disposed)
        {
            return;
        }

        Dongles = r.Dongles;
        RtlDongle? needs = r.Dongles.FirstOrDefault(d => !d.Driver.IsReady());
        bool anyReady = r.Dongles.Any(d => d.Driver.IsReady());
        Target = needs;

        if (state == DriverState.Installing)
        {
            return; // the install's own result decides
        }

        if (r.Dongles.Count == 0)
        {
            SetOutcome(DriverState.NotFound, r.Slow ? help.Text(HelpKeys.DriverProbeSlow) : null, guidance: false);
            return;
        }

        if (state == DriverState.Installed)
        {
            return; // keep "installed" (and a restart request) after the re-probe
        }

        if (anyReady)
        {
            SetOutcome(DriverState.Ready, null, guidance: false);
            return;
        }

        if (!installer.IsAvailable)
        {
            SetOutcome(DriverState.HelperMissing, help.Text(HelpKeys.DriverHelperMissing), guidance: true);
            return;
        }

        if (state is DriverState.Declined or DriverState.Failed or DriverState.HelperMissing)
        {
            return; // still needs a driver: keep the last result and the guidance
        }

        SetOutcome(DriverState.NeedsDriver, null, guidance: false);
    }

    private async Task InstallAsync()
    {
        if (!CanInstall())
        {
            return;
        }

        RtlDongle dongle = target!;
        SetOutcome(DriverState.Installing, null, guidance: false);
        DriverInstallResult r;
        try
        {
            r = await installer.InstallAsync(dongle.InstanceId, OwnerWindow, CancellationToken.None).ConfigureAwait(false);
        }
#pragma warning disable CA1031 // Any launcher failure is a failed install with guidance.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            r = new DriverInstallResult(DriverInstallOutcome.Failed, -1, ex.Message);
        }

        Log?.Invoke($"driver: install for {dongle.InstanceId} ended {r.Outcome} (exit {r.ExitCode}) {r.Detail}");
        bool installed = false;
        await OnUiAsync(() => installed = ApplyInstall(r)).ConfigureAwait(false);
        if (installed)
        {
            await AfterInstalledAsync().ConfigureAwait(false);
        }
    }

    /// <summary>Applies an install result per the R40 table. True when the driver is installed.</summary>
    private bool ApplyInstall(DriverInstallResult r)
    {
        if (disposed)
        {
            return false;
        }

        (DriverState s, string key, bool guidance) = Map(r);
        if (r.Outcome == DriverInstallOutcome.TimedOut && installer.IsHelperRunning)
        {
            // Stay Installing (button disabled) until the elevated helper really exits (R15).
            ResultText = help.Text(key);
            ShowGuidance = true;
            WatchHelper();
            return false;
        }

        SetOutcome(s, help.Text(key), guidance);
        return s == DriverState.Installed;
    }

    /// <summary>The R40 table: outcome → state, help key, guidance.</summary>
    internal static (DriverState State, string Key, bool Guidance) Map(DriverInstallResult r) => r.Outcome switch
    {
        DriverInstallOutcome.Installed => (DriverState.Installed, HelpKeys.DriverInstalled, false),
        DriverInstallOutcome.InstalledRebootRequired => (DriverState.Installed, HelpKeys.DriverRebootNeeded, false),
        DriverInstallOutcome.Declined => (DriverState.Declined, HelpKeys.DriverDeclined, true),
        DriverInstallOutcome.HelperMissing => (DriverState.HelperMissing, HelpKeys.DriverHelperMissing, true),
        DriverInstallOutcome.DeviceGone => (DriverState.Failed, HelpKeys.DriverDeviceGone, true),
        DriverInstallOutcome.NotAnRtlSdr => (DriverState.Failed, HelpKeys.DriverNotAnRtlSdr, true),
        DriverInstallOutcome.NotElevated => (DriverState.Failed, HelpKeys.DriverNotElevated, true),
        DriverInstallOutcome.Refused => (DriverState.Failed, HelpKeys.DriverRefused, true),
        DriverInstallOutcome.NoInboxDriver => (DriverState.Failed, HelpKeys.DriverNoInboxDriver, true),
        DriverInstallOutcome.TimedOut => (DriverState.Failed, HelpKeys.DriverTimedOut, true),
        _ => (DriverState.Failed, r.ExitCode == 8 ? HelpKeys.DriverAlreadyRunning : HelpKeys.DriverFailed, true),
    };

    private async Task AfterInstalledAsync()
    {
        // RefreshAsync reads and writes the UI-thread-only refreshing field: start it on the UI thread.
        Task probeAgain = Task.CompletedTask;
        await OnUiAsync(() => probeAgain = RefreshAsync()).ConfigureAwait(false);
        await probeAgain.ConfigureAwait(false);
        if (RefreshEngineDevices is { } refresh && !disposed)
        {
            try
            {
                await refresh().ConfigureAwait(false);
            }
#pragma warning disable CA1031 // The driver is installed either way; the engine lists devices again on Start.
            catch (Exception ex)
#pragma warning restore CA1031
            {
                Log?.Invoke($"driver: engine device refresh failed: {ex.Message}");
            }
        }
    }

    /// <summary>After a timeout: polls <see cref="IDriverInstaller.IsHelperRunning"/> until the helper exits, then probes.</summary>
    private void WatchHelper()
    {
        helperWatch?.Dispose();
        helperWatch = time.CreateTimer(_ => ui.Post(CheckHelper), null, HelperPollInterval, HelperPollInterval);
    }

    private void CheckHelper()
    {
        if (disposed || helperWatch is null || installer.IsHelperRunning)
        {
            return;
        }

        helperWatch.Dispose();
        helperWatch = null;
        _ = FinishTimedOutAsync();
    }

    private async Task FinishTimedOutAsync()
    {
        // The helper exited after the timeout: whether it worked shows in a fresh probe.
        ProbeResult r = await ProbeAsync().ConfigureAwait(false);
        bool installed = false;
        await OnUiAsync(() =>
        {
            if (disposed)
            {
                return;
            }

            RtlDongle? was = target;
            installed = was is not null && r.Dongles.Any(d => d.Driver.IsReady() &&
                                                              string.Equals(d.InstanceId, was.InstanceId, StringComparison.OrdinalIgnoreCase));
            if (installed)
            {
                SetOutcome(DriverState.Installed, help.Text(HelpKeys.DriverInstalled), guidance: false);
            }
            else
            {
                SetOutcome(DriverState.Failed, help.Text(HelpKeys.DriverTimedOut), guidance: true);
            }

            ApplyProbe(r);
        }).ConfigureAwait(false);
        if (installed && RefreshEngineDevices is { } refresh)
        {
            try
            {
                await refresh().ConfigureAwait(false);
            }
#pragma warning disable CA1031 // As in AfterInstalledAsync.
            catch (Exception ex)
#pragma warning restore CA1031
            {
                Log?.Invoke($"driver: engine device refresh failed: {ex.Message}");
            }
        }
    }

    private void SetOutcome(DriverState s, string? text, bool guidance)
    {
        ResultText = text;
        ShowGuidance = guidance;
        State = s;
        install.NotifyCanExecuteChanged();
    }

    /// <summary>Runs <paramref name="a"/> on the UI thread (inline when already there); completes once it ran.</summary>
    private Task OnUiAsync(Action a)
    {
        if (ui.HasThreadAccess)
        {
            a();
            return Task.CompletedTask;
        }

        var done = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        bool posted = ui.Post(() =>
        {
            try
            {
                a();
                done.TrySetResult();
            }
#pragma warning disable CA1031 // Handed to the awaiting task.
            catch (Exception ex)
#pragma warning restore CA1031
            {
                done.TrySetException(ex);
            }
        });
        if (!posted)
        {
            done.TrySetResult(); // the window is closing: nothing to show
        }

        return done.Task;
    }

    private sealed record ProbeResult(IReadOnlyList<RtlDongle> Dongles, bool Slow);
}
