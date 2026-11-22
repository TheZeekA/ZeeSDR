// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Onboarding;
using ZeeSDR.Shell.Presets;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>The first-run wizard's pages (plan P7).</summary>
public enum WizardStep { Welcome, Radio, Listen, Ready }

/// <summary>What the wizard's radio page found.</summary>
public enum RadioFinding { Looking, Ready, NeedsDriver, NotFound, Network }

/// <summary>
/// The radio check behind the wizard's "Your radio" page: Task 7's <c>DriverSetupViewModel</c> implements it (the same
/// object is shown as the inline driver page).
/// </summary>
/// <remarks>
/// Seam added in Task 12 because Task 7 lands separately. The implementer maps its <c>DriverState</c> to
/// <see cref="Finding"/>: Checking → <see cref="RadioFinding.Looking"/>; Ready and Installed → <see cref="RadioFinding.Ready"/>;
/// NotFound → <see cref="RadioFinding.NotFound"/>; NeedsDriver, Installing, Declined, Failed and HelperMissing →
/// <see cref="RadioFinding.NeedsDriver"/>. It raises <see cref="INotifyPropertyChanged.PropertyChanged"/> for
/// <see cref="Finding"/> whenever that changes (for example after an install re-probes). It never returns
/// <see cref="RadioFinding.Network"/>; only the wizard's own choice sets that.
/// </remarks>
public interface IDriverSetup : INotifyPropertyChanged
{
    /// <summary>What the last probe found.</summary>
    RadioFinding Finding { get; }

    /// <summary>Probes the USB devices again (bounded by the implementer, 5 s in Task 7) and updates <see cref="Finding"/>.</summary>
    Task RefreshAsync();
}

/// <summary>
/// The first-run wizard (plan P7, §6.6): Welcome, Your radio, What are you listening to?, Ready. Nothing is sent to the
/// engine or saved before Finish, except the radio probes. Finish selects the radio (RTL-SDR, or RTL-TCP and its host
/// row), applies the chosen preset through the picker (so the picker shows it), starts a ready RTL-SDR, marks the first run complete, closes and asks for the
/// <c>tune</c> tip. Skip only marks the first run complete. UI thread only; the look-again timer posts to the UI dispatcher.
/// </summary>
public sealed class FirstRunWizardViewModel : ObservableObject, IDisposable
{
    /// <summary>How long after a probe completes the next one starts while no radio is found (R29).</summary>
    public static readonly TimeSpan LookAgainEvery = TimeSpan.FromSeconds(2);

    public const string RtlSdrSource = "RTL-SDR";
    public const string RtlTcpSource = "RTL-TCP";

    private readonly MainViewModel main;
    private readonly PresetCatalog presets;
    private readonly PresetPickerViewModel picker;
    private readonly TipScheduler tips;
    private readonly AppSettingsStore store;
    private readonly HelpPack help;
    private readonly IUiDispatcher ui;
    private readonly TimeProvider time;
    private readonly AsyncRelayCommand next;
    private readonly AsyncRelayCommand back;
    private readonly AsyncRelayCommand skip;
    private readonly AsyncRelayCommand finish;
    private readonly AsyncRelayCommand useNetwork;

    private WizardStep step;
    private RadioFinding finding;
    private PresetItem? chosen;
    private bool probeInFlight;
    private ITimer? lookAgain;
    private int lookAgainGeneration;
    private bool done;
    private bool disposed;

    public FirstRunWizardViewModel(MainViewModel main, IDriverSetup driver, PresetCatalog presets, PresetPickerViewModel picker, TipScheduler tips,
        AppSettingsStore store, HelpPack help, IUiDispatcher ui, TimeProvider time)
    {
        this.main = main ?? throw new ArgumentNullException(nameof(main));
        Driver = driver ?? throw new ArgumentNullException(nameof(driver));
        this.presets = presets ?? throw new ArgumentNullException(nameof(presets));
        this.picker = picker ?? throw new ArgumentNullException(nameof(picker));
        this.tips = tips ?? throw new ArgumentNullException(nameof(tips));
        this.store = store ?? throw new ArgumentNullException(nameof(store));
        this.help = help ?? throw new ArgumentNullException(nameof(help));
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        this.time = time ?? throw new ArgumentNullException(nameof(time));

        Choices =
        [
            .. presets.All.Where(p => !p.InfoOnly && p.InWizard).Select(p => new PresetItem(p.Id, p.Label, p.Description, IsCustom: false)),
            new PresetItem(PresetItem.CustomId, help.Text(HelpKeys.PresetJustExplore), "", IsCustom: true),
        ];
        chosen = Choices.FirstOrDefault(c => c.Id == "fm-broadcast") ?? Choices[0];

        next = new AsyncRelayCommand(NextAsync, CanNext);
        back = new AsyncRelayCommand(BackAsync, () => !done && step != WizardStep.Welcome);
        skip = new AsyncRelayCommand(SkipAsync, () => !done);
        finish = new AsyncRelayCommand(FinishAsync, () => !done && step == WizardStep.Ready);
        useNetwork = new AsyncRelayCommand(UseNetworkAsync, () => !done && step == WizardStep.Radio);
        driver.PropertyChanged += OnDriverChanged;
    }

    /// <summary>The wizard closed (finished or skipped).</summary>
    public event Action? Closed;

    /// <summary>Receives a line for anything worth logging.</summary>
    public Action<string>? Log { get; set; }

    /// <summary>True when the wizard opens at startup: the first run isn't complete and onboarding isn't skipped.</summary>
    public static bool ShouldShowAtStartup(AppSettings s, bool skipOnboarding)
    {
        ArgumentNullException.ThrowIfNull(s);
        return !s.FirstRunCompleted && !skipOnboarding;
    }

    public WizardStep Step
    {
        get => step;
        private set
        {
            if (SetProperty(ref step, value))
            {
                Refresh();
            }
        }
    }

    public RadioFinding Finding
    {
        get => finding;
        private set
        {
            if (SetProperty(ref finding, value))
            {
                Refresh();
            }
        }
    }

    /// <summary>The radio page's sentence for <see cref="Finding"/>.</summary>
    public string FindingText => help.Text(finding switch
    {
        RadioFinding.Ready => HelpKeys.WizardRadioReady,
        RadioFinding.NeedsDriver => HelpKeys.WizardRadioNeedsDriver,
        RadioFinding.NotFound => HelpKeys.WizardRadioNotFound,
        RadioFinding.Network => HelpKeys.WizardRadioNetworkChosen,
        _ => HelpKeys.WizardRadioLooking,
    });

    /// <summary>The radio check, also shown as the inline driver page while a driver is needed.</summary>
    public IDriverSetup Driver { get; }

    /// <summary>The presets a beginner can pick (no info-only ones), then "Just explore" (id <c>custom</c>).</summary>
    public IReadOnlyList<PresetItem> Choices { get; }

    /// <summary>The chosen preset (FM broadcast at first). Choosing sends nothing; Finish applies it.</summary>
    public PresetItem? Chosen
    {
        get => chosen;
        set
        {
            if (value is not null && !Choices.Contains(value))
            {
                throw new ArgumentException("Not one of the choices.", nameof(value));
            }

            if (SetProperty(ref chosen, value))
            {
                OnPropertyChanged(nameof(Summary));
            }
        }
    }

    /// <summary>The Ready page's summary: what Finish will do with the radio, then with the preset.</summary>
    public string Summary
    {
        get
        {
            string radio = help.Text(finding switch
            {
                RadioFinding.Ready => HelpKeys.WizardSummaryReady,
                RadioFinding.Network => HelpKeys.WizardSummaryNetwork,
                _ => HelpKeys.WizardSummaryNoRadio,
            });
            string preset = chosen is { IsCustom: false } c
                ? help.Text(HelpKeys.WizardSummaryPreset).Replace("{preset}", c.Label, StringComparison.Ordinal)
                : help.Text(HelpKeys.WizardSummaryExplore);
            return radio + " " + preset;
        }
    }

    /// <summary>The Next button's label: "Continue without a radio" or "Set it up later" on the radio page when it isn't ready.</summary>
    public string NextText => help.Text(step != WizardStep.Radio ? HelpKeys.WizardNext : finding switch
    {
        RadioFinding.NotFound => HelpKeys.WizardContinueWithoutRadio,
        RadioFinding.NeedsDriver => HelpKeys.WizardSetUpLater,
        _ => HelpKeys.WizardNext,
    });

    /// <summary>The Finish button's label: "Start listening" when a ready RTL-SDR will start.</summary>
    public string FinishText => help.Text(finding == RadioFinding.Ready ? HelpKeys.WizardStartListening : HelpKeys.WizardFinish);

    public IAsyncRelayCommand NextCommand => next;

    public IAsyncRelayCommand BackCommand => back;

    public IAsyncRelayCommand SkipCommand => skip;

    public IAsyncRelayCommand FinishCommand => finish;

    /// <summary>"My RTL-SDR is on another computer (rtl_tcp)".</summary>
    public IAsyncRelayCommand UseNetworkCommand => useNetwork;

    public void Dispose()
    {
        if (disposed)
        {
            return;
        }

        disposed = true;
        Driver.PropertyChanged -= OnDriverChanged;
        StopLooking();
    }

    private bool CanNext() => !done && step != WizardStep.Ready && !(step == WizardStep.Radio && finding == RadioFinding.Looking);

    private void Refresh()
    {
        OnPropertyChanged(nameof(FindingText));
        OnPropertyChanged(nameof(Summary));
        OnPropertyChanged(nameof(NextText));
        OnPropertyChanged(nameof(FinishText));
        next.NotifyCanExecuteChanged();
        back.NotifyCanExecuteChanged();
        skip.NotifyCanExecuteChanged();
        finish.NotifyCanExecuteChanged();
        useNetwork.NotifyCanExecuteChanged();
    }

    private Task NextAsync()
    {
        if (CanNext())
        {
            GoTo(step + 1);
        }

        return Task.CompletedTask;
    }

    private Task BackAsync()
    {
        if (!done && step != WizardStep.Welcome)
        {
            GoTo(step - 1);
        }

        return Task.CompletedTask;
    }

    private void GoTo(WizardStep to)
    {
        if (step == WizardStep.Radio)
        {
            StopLooking();
        }

        if (to == WizardStep.Radio && finding == RadioFinding.Network)
        {
            // Coming back to the page looks for a USB dongle again; "on another computer" can be chosen again.
            Finding = RadioFinding.Looking;
        }

        Step = to;
        if (to == WizardStep.Radio)
        {
            EnsureProbing();
        }
    }

    private Task UseNetworkAsync()
    {
        if (!done && step == WizardStep.Radio)
        {
            StopLooking();
            Finding = RadioFinding.Network;
        }

        return Task.CompletedTask;
    }

    private Task SkipAsync()
    {
        if (!done && !disposed)
        {
            Complete(finished: false);
        }

        return Task.CompletedTask;
    }

    private async Task FinishAsync()
    {
        if (done || disposed || step != WizardStep.Ready)
        {
            return;
        }

        done = true; // Back, Skip and a second Finish do nothing while it runs
        StopLooking();
        Refresh();
        RadioFinding found = finding;
        PresetItem? pick = chosen;
        try
        {
            if (found == RadioFinding.Network)
            {
                await main.SelectSourceAsync(RtlTcpSource).ConfigureAwait(true);
                if (disposed)
                {
                    return; // closed with the window mid-Finish: nothing more is sent
                }

                main.Panel.Reveal(new SettingId("source." + RtlTcpSource, "host"));
            }
            else if (found == RadioFinding.Ready && main.SelectedSource != RtlSdrSource)
            {
                await main.SelectSourceAsync(RtlSdrSource).ConfigureAwait(true);
            }

            if (disposed)
            {
                return;
            }

            if (pick is { IsCustom: false } && presets.Get(pick.Id) is { } preset)
            {
                // Through the picker, so LastPreset is saved and the picker shows the preset (R9 included) as after a pick.
                PresetResult r = await picker.ApplyAsync(preset).ConfigureAwait(true);
                if (r.Outcome is not (PresetOutcome.Applied or PresetOutcome.AppliedNotTuned))
                {
                    Log?.Invoke($"wizard: preset {preset.Id}: {r.Outcome} {r.Message}");
                }
            }

            // Closed with the window while the source or the preset was applied: never start the engine during shutdown.
            if (!disposed && found == RadioFinding.Ready && main.SelectedSource == RtlSdrSource && main.RunState == RunState.Stopped)
            {
                // A failed start still completes the wizard: the start-failed notification takes over.
                await main.StartStopCommand.ExecuteAsync(null).ConfigureAwait(true);
            }
        }
#pragma warning disable CA1031 // Whatever goes wrong, the wizard must close; the main view-model reports engine failures itself.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            Log?.Invoke("wizard: finish failed: " + ex.Message);
        }
        finally
        {
            if (!disposed)
            {
                Complete(finished: true);
            }
        }
    }

    /// <summary>Marks the first run complete, closes, and (after Finish) asks for the tune tip.</summary>
    private void Complete(bool finished)
    {
        if (disposed)
        {
            return; // closed with the window: nothing more is raised
        }

        done = true;
        StopLooking();
        store.Update(a => a.FirstRunCompleted = true);
        Refresh();
        Closed?.Invoke();
        if (finished)
        {
            tips.Request(TipIds.Tune);
        }
    }

    /// <summary>Starts a probe unless one is running or waiting, the page isn't shown, or the user chose the network.</summary>
    private void EnsureProbing()
    {
        if (disposed || done || step != WizardStep.Radio || finding == RadioFinding.Network || probeInFlight || lookAgain is not null)
        {
            return;
        }

        _ = ProbeAsync();
    }

    private async Task ProbeAsync()
    {
        probeInFlight = true;
        try
        {
            await Driver.RefreshAsync().ConfigureAwait(true);
        }
#pragma warning disable CA1031 // A failed probe counts as "not found"; the page keeps looking.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            Log?.Invoke("wizard: radio check failed: " + ex.Message);
        }
        finally
        {
            probeInFlight = false;
        }

        if (disposed || done || step != WizardStep.Radio || finding == RadioFinding.Network)
        {
            return; // left the page: it probes again on the next visit
        }

        RadioFinding f = Driver.Finding is RadioFinding.Looking or RadioFinding.Network ? RadioFinding.NotFound : Driver.Finding;
        Finding = f;
        if (f == RadioFinding.NotFound)
        {
            ArmLookAgain();
        }
    }

    private void ArmLookAgain()
    {
        int generation = ++lookAgainGeneration;
        lookAgain = time.CreateTimer(_ => ui.Post(() =>
        {
            if (disposed || generation != lookAgainGeneration)
            {
                return;
            }

            lookAgain?.Dispose();
            lookAgain = null;
            EnsureProbing();
        }), null, LookAgainEvery, Timeout.InfiniteTimeSpan);
    }

    private void StopLooking()
    {
        ++lookAgainGeneration;
        lookAgain?.Dispose();
        lookAgain = null;
    }

    /// <summary>The driver page changed what it knows (an install finished and re-probed): follow it while the radio page shows.</summary>
    private void OnDriverChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (disposed || done || probeInFlight || step != WizardStep.Radio || finding == RadioFinding.Network ||
            e.PropertyName is not (nameof(IDriverSetup.Finding) or null) || Driver.Finding is RadioFinding.Looking or RadioFinding.Network)
        {
            return;
        }

        Finding = Driver.Finding;
        if (finding == RadioFinding.NotFound)
        {
            EnsureProbing();
        }
        else
        {
            StopLooking();
        }
    }
}
