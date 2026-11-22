// SPDX-License-Identifier: GPL-3.0-or-later
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using ZeeSDR.Shell.Decoders;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Text;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Satellites;

/// <summary>One downlink the user can pick for the selected pass.</summary>
public sealed record DownlinkChoice(SatelliteDownlink Downlink, string Label);

/// <summary>What "Tune and start" will do for a downlink: decided from the catalog only, so it is testable without a radio.</summary>
/// <param name="Hz">The nominal downlink frequency.</param>
/// <param name="Mode">The radio mode from the catalog.</param>
/// <param name="PresetId">The preset to apply, only for a downlink ZeeSDR can decode; otherwise null.</param>
/// <param name="DecoderModule">The decoder to offer (never turn on), only for a downlink ZeeSDR can decode and whose decoder exists; otherwise null.</param>
/// <param name="DopplerByDefault">True when the catalog says Doppler following is on by default (never for Meteor).</param>
/// <param name="DopplerAvailable">True when the user may switch Doppler following on or off for this downlink.</param>
public sealed record TunePlan(long Hz, string Mode, string? PresetId, string? DecoderModule, bool DopplerByDefault, bool DopplerAvailable);

/// <summary>How a press of "Tune and start" ended.</summary>
public enum TuneOutcome
{
    /// <summary>Nothing was selected, or the satellite cannot be tuned.</summary>
    Refused,

    /// <summary>Before AOS: nothing was tuned; "Tune now" is offered.</summary>
    ReadyWaiting,

    /// <summary>The radio is tuned.</summary>
    Tuned,

    /// <summary>The radio could not be tuned; the status says why.</summary>
    Failed,
}

/// <summary>
/// "Tune and start" for the selected pass, and the Doppler follower's controls (Phase 4c Task 9). It changes only what the user
/// pressed: the radio's mode and frequency (and the downlink's preset, which only <i>offers</i> a decoder). It never turns a
/// decoder on, never offers a retired or undecodable one, and says in one sentence why when it does nothing. UI thread only;
/// the follower's own thread reports through <see cref="DopplerFollower.Changed"/>, which is marshalled to the UI thread here.
/// </summary>
public sealed class PassActions : ObservableObject, IDisposable
{
    private readonly ISatelliteRadio radio;
    private readonly DopplerFollower follower;
    private readonly SatelliteCatalog catalog;
    private readonly TimeProvider time;
    private readonly IUiDispatcher ui;
    private readonly Func<string, string> text;
    private PassRowViewModel? pass;
    private DownlinkChoice? downlink;
    private bool followDoppler;
    private string status = "";
    private bool earlyOffered;
    private bool busy;
    private bool disposed;

    public PassActions(ISatelliteRadio radio, DopplerFollower follower, SatelliteCatalog catalog, TimeProvider time, IUiDispatcher ui, Func<string, string> text)
    {
        this.radio = radio ?? throw new ArgumentNullException(nameof(radio));
        this.follower = follower ?? throw new ArgumentNullException(nameof(follower));
        this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        this.text = text ?? throw new ArgumentNullException(nameof(text));
        follower.Changed += OnFollowerChanged;
        TuneAndStartCommand = new AsyncRelayCommand(() => TuneAndStartAsync(false), () => CanTune);
        TuneNowCommand = new AsyncRelayCommand(() => TuneAndStartAsync(true), () => EarlyOffered && CanTune);
        StopDopplerCommand = new RelayCommand(follower.Stop, () => follower.IsActive);
        ResumeDopplerCommand = new RelayCommand(follower.Resume, () => follower.State == DopplerState.Paused);
    }

    public IAsyncRelayCommand TuneAndStartCommand { get; }

    public IAsyncRelayCommand TuneNowCommand { get; }

    public IRelayCommand StopDopplerCommand { get; }

    public IRelayCommand ResumeDopplerCommand { get; }

    /// <summary>The selected pass, or null.</summary>
    public PassRowViewModel? Pass => pass;

    /// <summary>The downlinks of the selected pass's satellite (empty without a pass).</summary>
    public IReadOnlyList<DownlinkChoice> Downlinks { get; private set; } = [];

    public DownlinkChoice? SelectedDownlink
    {
        get => downlink;
        set
        {
            if (SetProperty(ref downlink, value))
            {
                ResetFollowChoice();
                EarlyOffered = false;
                Refresh();
            }
        }
    }

    /// <summary>The user's choice to follow the Doppler shift for the next "Tune and start" (its default comes from the catalog).</summary>
    public bool FollowDoppler
    {
        get => followDoppler;
        set => SetProperty(ref followDoppler, value);
    }

    /// <summary>True when the switch for following Doppler is shown for the chosen downlink.</summary>
    public bool DopplerSwitchVisible => downlink is not null && PlanFor(downlink.Downlink).DopplerAvailable;

    public bool HasPass => pass is not null;

    public bool CanTune => !disposed && !busy && pass is { Satellite: { Retired: false } } && downlink is not null;

    /// <summary>The last plain sentence from a press ("Tuned to 145.800 MHz.", "Press Start first ...").</summary>
    public string Status
    {
        get => status;
        private set
        {
            if (SetProperty(ref status, value))
            {
                OnPropertyChanged(nameof(HasStatus));
            }
        }
    }

    public bool HasStatus => status.Length > 0;

    /// <summary>True after a press before AOS: "Tune now" tunes early.</summary>
    public bool EarlyOffered
    {
        get => earlyOffered;
        private set
        {
            if (SetProperty(ref earlyOffered, value))
            {
                TuneNowCommand.NotifyCanExecuteChanged();
            }
        }
    }

    /// <summary>The follower's state (for the status chip and the Stop and Resume buttons).</summary>
    public DopplerState DopplerState => follower.State;

    /// <summary>"Doppler -2.3 kHz", the pause or stop sentence, or empty.</summary>
    public string DopplerStatus => follower.Status;

    public bool HasDopplerStatus => follower.Status.Length > 0;

    public bool DopplerActive => follower.IsActive;

    public bool DopplerPaused => follower.State == DopplerState.Paused;

    /// <summary>Follows the selected pass (set by the section's view-model when the selection changes).</summary>
    public void SetPass(PassRowViewModel? selected)
    {
        if (pass is not null && selected is not null && pass.Pass.Norad == selected.Pass.Norad && pass.Pass.AosUtc == selected.Pass.AosUtc)
        {
            // The once-a-minute recompute rebuilt the same pass: keep the downlink choice and the last sentence.
            pass = selected;
            Refresh();
            return;
        }

        pass = selected;
        SatelliteInfo? info = selected?.Satellite;
        Downlinks = info is null
            ? []
            : info.Downlinks.Select(d => new DownlinkChoice(d, TextTemplate.Fill(text(HelpKeys.SatellitesDownlinkChoice),
                ("label", d.Label), ("freq", UiNumber.Format(d.Hz / 1e6, 3, UiFormat.Culture))))).ToArray();
        downlink = Downlinks.Count > 0 ? Downlinks[0] : null;
        EarlyOffered = false;
        Status = "";
        ResetFollowChoice();
        OnPropertyChanged(nameof(Downlinks));
        OnPropertyChanged(nameof(SelectedDownlink));
        Refresh();
    }

    /// <summary>What a press would do for <paramref name="d"/> (catalog only).</summary>
    public TunePlan PlanFor(SatelliteDownlink d)
    {
        ArgumentNullException.ThrowIfNull(d);
        bool decodable = d.Decode is DecodeKind.Pictures or DecodeKind.Decoder;
        bool retired = pass?.Satellite?.Retired ?? false;
        string? decoder = decodable && !retired && d.Decoder is not null && DecoderCatalog.ByModule(d.Decoder) is not null ? d.Decoder : null;
        string? preset = decodable && !retired ? d.Preset : null;
        return new TunePlan(d.Hz, d.Mode, preset, decoder, d.Doppler == DopplerDefault.Default, DopplerAvailable: true);
    }

    /// <summary>Tunes the radio to the selected downlink and offers its preset and decoder. <paramref name="early"/> confirms a tune before AOS.</summary>
    public async Task<TuneOutcome> TuneAndStartAsync(bool early)
    {
        if (disposed || pass is not { } row || downlink is not { } choice || row.Satellite is not { } sat)
        {
            return TuneOutcome.Refused;
        }

        if (sat.Retired)
        {
            Status = text(HelpKeys.SatellitesTuneRetired);
            return TuneOutcome.Refused;
        }

        if (!radio.IsRunning)
        {
            Status = text(HelpKeys.SatellitesTuneNotRunning);
            return TuneOutcome.Refused;
        }

        if (radio.IsFileSource)
        {
            Status = text(HelpKeys.SatellitesTuneFileSource);
            return TuneOutcome.Refused;
        }

        DateTime now = time.GetUtcNow().UtcDateTime;
        if (!early && !row.Pass.InProgress && row.Pass.AosUtc > now)
        {
            // Before AOS nothing is tuned: the radio would only play silence.
            Status = TextTemplate.Fill(text(HelpKeys.SatellitesTuneReady), ("countdown", row.Countdown));
            EarlyOffered = true;
            return TuneOutcome.ReadyWaiting;
        }

        TunePlan plan = PlanFor(choice.Downlink);
        busy = true;
        TuneAndStartCommand.NotifyCanExecuteChanged();
        try
        {
            follower.Stop(); // a new tune replaces any earlier session
            bool presetApplied = false;
            double presetTuned = 0;
            if (plan.PresetId is { } presetId)
            {
                string? problem = await radio.ApplyPresetAsync(presetId).ConfigureAwait(true);
                if (disposed)
                {
                    return TuneOutcome.Refused;
                }

                presetApplied = problem is null;
                presetTuned = radio.TunedHz; // a late VFO event of the preset's own tune is not a manual retune
                // a missing preset is not fatal: the mode is set from the catalog instead
            }

            if (!presetApplied)
            {
                EngineResult mode = await radio.SetModeAsync(plan.Mode).ConfigureAwait(true);
                if (disposed)
                {
                    return TuneOutcome.Refused;
                }

                if (!mode.Ok)
                {
                    Status = TextTemplate.Fill(text(HelpKeys.SatellitesTuneFailed), ("reason", mode.Message));
                    return TuneOutcome.Failed;
                }
            }

            EngineResult tuned = await radio.TuneExactAsync(plan.Hz).ConfigureAwait(true);
            if (disposed)
            {
                return TuneOutcome.Refused;
            }

            if (!tuned.Ok)
            {
                Status = TextTemplate.Fill(text(HelpKeys.SatellitesTuneFailed), ("reason", tuned.Message));
                return TuneOutcome.Failed;
            }

            EarlyOffered = false;
            if (plan.DecoderModule is { } decoder)
            {
                radio.OfferDecoder(decoder); // offered only: the user presses Turn on
            }

            string freq = FrequencyText.Toolbar(plan.Hz, UiFormat.Culture);
            if (followDoppler)
            {
                follower.Start(row.Pass.Norad, plan.Hz, row.Pass.LosUtc, presetTuned > 0 ? [presetTuned] : null);
                Status = TextTemplate.Fill(text(HelpKeys.SatellitesTuneDoneDoppler), ("freq", freq));
            }
            else
            {
                Status = TextTemplate.Fill(text(HelpKeys.SatellitesTuneDone), ("freq", freq));
            }

            return TuneOutcome.Tuned;
        }
        finally
        {
            busy = false;
            Refresh();
        }
    }

    public void Dispose()
    {
        if (disposed)
        {
            return;
        }

        disposed = true;
        follower.Changed -= OnFollowerChanged;
        follower.Dispose();
    }

    private void ResetFollowChoice() => FollowDoppler = downlink is not null && PlanFor(downlink.Downlink).DopplerByDefault;

    private void Refresh()
    {
        OnPropertyChanged(nameof(HasPass));
        OnPropertyChanged(nameof(CanTune));
        OnPropertyChanged(nameof(DopplerSwitchVisible));
        TuneAndStartCommand.NotifyCanExecuteChanged();
        TuneNowCommand.NotifyCanExecuteChanged();
        RaiseDoppler();
    }

    private void OnFollowerChanged()
    {
        if (disposed)
        {
            return;
        }

        if (ui.HasThreadAccess)
        {
            RaiseDoppler();
        }
        else
        {
            ui.Post(() =>
            {
                if (!disposed)
                {
                    RaiseDoppler();
                }
            });
        }
    }

    private void RaiseDoppler()
    {
        OnPropertyChanged(nameof(DopplerState));
        OnPropertyChanged(nameof(DopplerStatus));
        OnPropertyChanged(nameof(HasDopplerStatus));
        OnPropertyChanged(nameof(DopplerActive));
        OnPropertyChanged(nameof(DopplerPaused));
        StopDopplerCommand.NotifyCanExecuteChanged();
        ResumeDopplerCommand.NotifyCanExecuteChanged();
    }
}
