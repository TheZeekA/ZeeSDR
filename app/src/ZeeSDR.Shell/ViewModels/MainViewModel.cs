// SPDX-License-Identifier: GPL-3.0-or-later
using System.Buffers;
using System.Collections.ObjectModel;
using System.Globalization;
using System.Text;
using System.Text.Encodings.Web;
using System.Text.Json;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using ZeeSDR.Shell.Bookmarks;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Palette;
using ZeeSDR.Shell.Scanning;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Signals;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Text;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>The band-plan names the display settings offer (<c>BandPlanCatalog.Names</c> in the app).</summary>
public delegate IReadOnlyList<string> BandPlanNames();

/// <summary>The selected source's run state, as the Start button shows it.</summary>
public enum RunState { Stopped, Starting, Running, Stopping }

/// <summary>What the command line asked for at startup.</summary>
public sealed record StartupOptions(string EngineConfigDir, string ModulesDir, string? Source, string? IqFile);

/// <summary>The outcome of <see cref="MainViewModel.InitializeAsync"/>; a failure is shown on the startup error page.</summary>
public sealed record StartupResult(bool Ok, string Title, string Message);

/// <summary>
/// The main window: toolbar (source, start/stop, frequency, mode, tier), the settings panel, the status bar,
/// notifications and bookmarks. It turns engine events into what the user sees. UI thread only: engine events and
/// results arrive there, and every timer posts to the UI dispatcher.
/// </summary>
/// <remarks>
/// <list type="bullet">
/// <item>Start, stop and source switches run one at a time, in order. Start/stop is ignored unless the source is
/// stopped or running and no switch is under way, so repeated clicks during a slow start do nothing.</item>
/// <item>The tier has one writer: this view-model. A toolbar change is shown at once and sent; <c>core/ui.tier</c>
/// echoes are ignored while a set is in flight and for <see cref="SettingViewModel.EditWindow"/> after the last change
/// (the P21 rule), then the tier snaps to the engine's value. The panel is told not to follow the echoes itself.</item>
/// <item>A <c>DEVICE_LOST</c> from a bare source name is a lost device (stop, warn); from <c>sink.*</c> it is an audio
/// output problem only.</item>
/// </list>
/// </remarks>
public sealed class MainViewModel : ObservableObject, IDisposable
{
    public static string BusyMessage => ShellText.Get(HelpKeys.MsgEngineBusy);
    private static string FrequencyHint => ShellText.Get(HelpKeys.MsgFrequencyHint);
    private const string FileSource = "File";
    private const string RtlSdrSource = "RTL-SDR";
    private const string SourcePrefix = "source.";
    private const string SinkPrefix = "sink.";
    private const string CoreOwner = "core";
    private const string TierKey = "ui.tier";
    private const string NoBandPlan = "None";
    private const string DeviceLostId = "device-lost";
    private const string StartFailedId = "start-failed";
    private const string AudioOutputId = "audio-output";
    private const string SettingsSaveFailedId = "settings-save-failed";
    private const string BookmarksSaveFailedId = "bookmarks-save-failed";
    private static readonly TimeSpan MessageTime = TimeSpan.FromSeconds(8);
    private static readonly JsonWriterOptions WriterOptions = new() { Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping };

    private readonly IEngineClient engine;
    private readonly SettingsCatalog catalog;
    private readonly AppSettingsStore store;
    private readonly BookmarkStore bookmarks;
    private readonly IWaterfall waterfall;
    private readonly BandPlanNames bandPlans;
    private readonly IUiDispatcher ui;
    private readonly TimeProvider time;
    private readonly VfoTracker vfos = new();
    private readonly ISettingBackend engineBackend;
    // Not disposed: a start, stop or switch still running may release it after Dispose; it never allocates a wait handle.
    private readonly SemaphoreSlim sourceGate = new(1, 1);
    private readonly AsyncRelayCommand startStop;

    private string? selectedSource;
    private RunState runState;
    private double centreHz;
    private bool centerLocked;
    private double tunedHz;
    private string tunedText = FrequencyText.Toolbar(0, UiFormat.Culture);
    private SettingViewModel? mode;
    private Tier tier;
    private bool isEngineBusy;
    private int switchesPending;
    private double? sampleRateHz;
    private double? effectiveSampleRateHz;
    private bool overloadOn;
    private bool initialized;
    /// <summary>The wheel step for a receiver without a tuning step of its own (Hz).</summary>
    private const double WheelFallbackStepHz = 1000;

    /// <summary>How long a wheel move counts as still on its way (its VFO_CHANGED not yet seen).</summary>
    private static readonly TimeSpan WheelPendingFor = TimeSpan.FromMilliseconds(600);

    /// <summary>The longest the wheel's target is shown without the engine reporting it (a lost echo can't pin the display).</summary>
    private static readonly TimeSpan OptimisticHoldFor = TimeSpan.FromSeconds(5);

    private (string Vfo, double Hz, DateTimeOffset At)? wheelPending;
    private (string Vfo, double Hz, double Step, DateTimeOffset Until)? optimistic; // the wheel's target, shown before the engine confirms it
    private double pushedWheelStep = double.NaN;
    private readonly Dictionary<string, double> wheelTargets = new(StringComparer.Ordinal);
    private readonly HashSet<string> wheelBusy = new(StringComparer.Ordinal);
    private bool disposed;
    private bool onBattery;
    private bool lightTheme;
    private HcColors? highContrast;
    private string? lastBandPlanJson;
    private bool bandPlanPushed;
    private IReadOnlyList<WaterfallBookmark>? lastChips;
    private DateTimeOffset lastChipsAt = DateTimeOffset.MinValue;
    private ITimer? chipsTimer;
    private StationMatcher matcher = new([]);
    private Bookmark? matchedBookmark;
    private string? stationLabel;
    private StationSource stationLabelSource;
    private string? stationLabelTooltip;
    private string? deviceLostMessage;
    private string? stationName;
    private string? stationText;
    private bool stationHeld;
    private string? stationMode;
    private int stationHoldGeneration;
    private ITimer? stationTimer;

    // Tier echo suppression (P21-style).
    private int tierInFlight;
    private DateTimeOffset tierEditingUntil = DateTimeOffset.MinValue;
    private bool tierEchoSinceEdit = true;
    private ITimer? tierTimer;

    public MainViewModel(IEngineClient engine, SettingsCatalog catalog, SettingsSync sync, SettingsPanelViewModel panel, AppSettingsStore store,
        BookmarkStore bookmarks, IWaterfall waterfall, BandPlanNames bandPlans, IUiDispatcher ui, TimeProvider time)
    {
        this.engine = engine ?? throw new ArgumentNullException(nameof(engine));
        this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
        Sync = sync ?? throw new ArgumentNullException(nameof(sync));
        Panel = panel ?? throw new ArgumentNullException(nameof(panel));
        this.store = store ?? throw new ArgumentNullException(nameof(store));
        this.bookmarks = bookmarks ?? throw new ArgumentNullException(nameof(bookmarks));
        this.waterfall = waterfall ?? throw new ArgumentNullException(nameof(waterfall));
        this.bandPlans = bandPlans ?? throw new ArgumentNullException(nameof(bandPlans));
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        engineBackend = new EngineSettingBackend(engine);

        Panel.FollowsEngineTier = false;
        tier = Panel.Tier;
        Status = new StatusBarViewModel(ui, time);
        Bookmarks = new BookmarksViewModel(bookmarks, this, store);
        Recorder = new RecorderViewModel(engine, catalog, this, ui);
        Connections = new ConnectionsViewModel(engine, catalog, this, time);
        Decoders = new DecodersViewModel(engine, this, catalog, store, waterfall, ui, time);
        Receivers = new ReceiversViewModel(engine, this, catalog);
        Gain = new GainToolbarViewModel(engine, catalog, this, ui, time);
        Squelch = new SquelchToolbarViewModel(engine, catalog, this, ui, time);
        Signals = new SignalsViewModel(engine, this, catalog, store, ui, time);
        SatelliteSettings = new AppSatellitesBackend(store, catalog);
        // Enabled exactly when RunState says Start or Stop (CanStartStop), not also by whether a previous click is still
        // executing: SOURCE_STARTED can make the button read "Stop" before zse_start has returned, and a disabled "Stop"
        // would contradict its label. Such a click waits on the source gate, so it is queued behind the start, not lost;
        // repeats while Starting/Stopping are still refused by CanStartStop and StartOrStopAsync.
        startStop = new AsyncRelayCommand(StartStopAsync, CanStartStop, AsyncRelayCommandOptions.AllowConcurrentExecutions);

        engine.EventsReceived += OnEvents;
        engine.BusyChanged += OnBusyChanged;
        catalog.Changed += OnCatalogChanged;
        bookmarks.Changed += OnBookmarksChanged;
        store.SaveFailed += OnSettingsSaveFailed; // UI thread
        bookmarks.SaveFailed += OnBookmarksSaveFailed; // thread pool
        matcher = new StationMatcher(bookmarks.Lists);
        UpdateTuned();
        UpdateStatusSource();
    }

    /// <summary>The selected source started (1d coach hook).</summary>
    public event Action? SourceStarted;

    /// <summary>The selected source stopped, with the engine's reason (<c>"lost"</c>, or empty) (1d coach hook).</summary>
    public event Action<string>? SourceStopped;

    /// <summary>The selected source's overload state changed (1d coach hook).</summary>
    public event Action<bool>? OverloadChanged;

    /// <summary>Any readout changed (1d coach hook).</summary>
    public event Action<SettingId, JsonElement>? TelemetryUpdated;

    /// <summary>Receives a line for anything worth logging.</summary>
    public Action<string>? Log { get; set; }

    /// <summary>The band-plan JSON for a name (<c>BandPlanCatalog.RawJson</c> in the app). Unset: no band plan is drawn.</summary>
    public Func<string, string?>? BandPlanJson { get; set; }

    /// <summary>How long a failed RTL-SDR start waits for <see cref="RtlNeedsDriverAsync"/> before showing the plain failure.</summary>
    public static readonly TimeSpan DriverCheckTimeout = TimeSpan.FromSeconds(3);

    /// <summary>
    /// After an RTL-SDR start fails: is an RTL-SDR present that needs a driver? (<c>DriverSetupViewModel.NeedsDriverAsync</c>
    /// in the app.) Bounded by <see cref="DriverCheckTimeout"/>. Unset: the 1c failure notification only.
    /// </summary>
    public Func<CancellationToken, Task<bool>>? RtlNeedsDriverAsync { get; set; }

    /// <summary>Opens the driver page (the start-failure notification's "Install driver…"). Set by the composition.</summary>
    public Func<Task>? ShowDriverSetup { get; set; }

    /// <summary>The shell copy (the driver offer's message). The embedded pack unless a test replaces it.</summary>
    public HelpPack Help { get; set; } = HelpPack.Current;

    public SettingsSync Sync { get; }

    public ObservableCollection<string> Sources { get; } = [];

    /// <summary>The selected source's bare name. Change it with <see cref="SelectSourceAsync"/>.</summary>
    public string? SelectedSource
    {
        get => selectedSource;
        private set => SetProperty(ref selectedSource, value);
    }

    public RunState RunState
    {
        get => runState;
        private set
        {
            if (SetProperty(ref runState, value))
            {
                startStop.NotifyCanExecuteChanged();
                UpdateStatusSource();
                RefreshStation();
            }
        }
    }

    /// <summary>
    /// The RDS station name (<c>rdsPS</c>) the toolbar shows beside the frequency, or null: shown only while the source
    /// runs and the selected radio is in WFM with RDS on and the station sends a name. It clears when you tune, change
    /// the mode or stop, and stays hidden after a tune or mode change until a new name arrives or
    /// <see cref="StationNameHold"/> has passed, so the previous station's name never lingers.
    /// </summary>
    public string? StationName
    {
        get => stationName;
        private set => SetProperty(ref stationName, value);
    }

    /// <summary>The RDS radio text (<c>rdsRT</c>, such as the song title) while <see cref="StationName"/> shows, or null.</summary>
    public string? StationText
    {
        get => stationText;
        private set => SetProperty(ref stationText, value);
    }

    /// <summary>
    /// How long a station name stays hidden after a tune or mode change unless a new one arrives. Longer than the RDS
    /// decoder's 5 s validity: a name still there afterwards was refreshed by the station you are on now.
    /// </summary>
    public static readonly TimeSpan StationNameHold = TimeSpan.FromSeconds(6);

    /// <summary>
    /// What the toolbar shows beside the frequency (P3): the RDS name (<see cref="StationName"/>) when there is one,
    /// else the name of the bookmark that matches the tuned frequency (while <c>app.display/stationNames</c> is on, at
    /// once and also while stopped), else null.
    /// </summary>
    public string? StationLabel
    {
        get => stationLabel;
        private set => SetProperty(ref stationLabel, value);
    }

    /// <summary>Where <see cref="StationLabel"/> comes from.</summary>
    public StationSource StationLabelSource
    {
        get => stationLabelSource;
        private set => SetProperty(ref stationLabelSource, value);
    }

    /// <summary>
    /// The label's tooltip, or null: for RDS the radio text and the matching bookmark ("In your list ‘FM’: Hauraki");
    /// for a bookmark its notes, else which list it is in.
    /// </summary>
    public string? StationLabelTooltip
    {
        get => stationLabelTooltip;
        private set => SetProperty(ref stationLabelTooltip, value);
    }

    /// <summary>The shortest time between two bookmark payloads sent to the waterfall (at most 4 per second, ruling B3).</summary>
    public static readonly TimeSpan BookmarkPushInterval = TimeSpan.FromMilliseconds(250);

    /// <summary>The chip colour of a list without one (Signal cyan).</summary>
    public const string DefaultChipColor = "#22D3EE";

    /// <summary>The bookmark chips last sent to the waterfall (the self-test checks they arrive).</summary>
    public IReadOnlyList<WaterfallBookmark> WaterfallChips => lastChips ?? [];

    /// <summary>The selected VFO's frequency: the centre plus its offset (the centre alone without a VFO).</summary>
    public double TunedHz
    {
        get => tunedHz;
        private set => SetProperty(ref tunedHz, value);
    }

    /// <summary><see cref="TunedHz"/> as the toolbar shows it (<c>100.300 000 MHz</c>).</summary>
    public string TunedText
    {
        get => tunedText;
        private set => SetProperty(ref tunedText, value);
    }

    /// <summary>The centre frequency (Hz).</summary>
    public double CentreHz => centreHz;

    /// <summary>The width of the band the source delivers (its sample rate, Hz), or 0 while unknown.</summary>
    public double BandHz => effectiveSampleRateHz ?? sampleRateHz ?? CatalogSampleRate() ?? 0; // after decimation (review I-3)

    /// <summary>Every VFO by name (decoder VFOs too).</summary>
    public IReadOnlyDictionary<string, VfoState> AllVfos => vfos.All;

    /// <summary>A <c>VFO_CHANGED</c> was applied: the VFO's name and its state now (null once removed). UI thread.</summary>
    public event Action<string, VfoState?>? VfoUpdated;

    /// <summary>True while the source has a fixed centre (a recording): tuning only moves the VFO inside it.</summary>
    public bool CenterLocked
    {
        get => centerLocked;
        private set => SetProperty(ref centerLocked, value);
    }

    /// <summary>The selected VFO owner's <c>mode</c> setting (the toolbar's mode picker), or null without a VFO.</summary>
    public SettingViewModel? Mode
    {
        get => mode;
        private set => SetProperty(ref mode, value);
    }

    /// <summary>Where <see cref="Mode"/>'s changes go: the engine unless set (the self-test observes them).</summary>
    public ISettingBackend ModeBackend
    {
        get => engineBackend;
        init => engineBackend = value ?? throw new ArgumentNullException(nameof(value));
    }

    /// <summary>The selected VFO, or null.</summary>
    public VfoState? SelectedVfo => vfos.Selected;

    public Tier Tier
    {
        get => tier;
        private set => SetProperty(ref tier, value);
    }

    /// <summary>True while an engine job has run longer than 15 s.</summary>
    public bool IsEngineBusy
    {
        get => isEngineBusy;
        private set => SetProperty(ref isEngineBusy, value);
    }

    /// <summary>True while a source switch runs or waits; the source picker and Start are disabled meanwhile.</summary>
    public bool IsSourceSwitching => switchesPending > 0;

    /// <summary>Set by the app while on battery: bloom is cleared (1b P17).</summary>
    public bool OnBattery
    {
        get => onBattery;
        set
        {
            if (SetProperty(ref onBattery, value) && initialized)
            {
                ApplyDisplay();
            }
        }
    }

    /// <summary>Set by the app from the window's actual theme; "Same as Windows" follows it.</summary>
    public bool IsLightTheme
    {
        get => lightTheme;
        set
        {
            if (SetProperty(ref lightTheme, value) && initialized)
            {
                ApplyDisplay();
            }
        }
    }

    /// <summary>
    /// Set by the app while Windows high contrast is on (or <c>--high-contrast-test</c>): the display settings go through
    /// <see cref="HighContrastDisplay"/> and the chips take the system colours. Null otherwise.
    /// </summary>
    public HcColors? HighContrast
    {
        get => highContrast;
        set
        {
            if (!Equals(highContrast, value))
            {
                highContrast = value;
                OnPropertyChanged();
                if (initialized)
                {
                    ApplyDisplay();
                    PushBookmarks(force: true);
                }
            }
        }
    }

    /// <summary>Set by the app from Windows "Animation effects": off makes the view changes the shell asks for jump instead of glide.</summary>
    public void SetAnimationsEnabled(bool enabled) => waterfall.SetAnimateViews(enabled);

    /// <summary>Zooms the waterfall out to the whole band (glides unless animations are off).</summary>
    public void ZoomToBand() => waterfall.ResetView();

    public SettingsPanelViewModel Panel { get; }

    public StatusBarViewModel Status { get; }

    public NotificationCenter Notifications { get; } = new();

    public BookmarksViewModel Bookmarks { get; }

    /// <summary>The recorder: the toolbar's Record toggle, the status bar indicator and the Recordings list (P8).</summary>
    public RecorderViewModel Recorder { get; }

    /// <summary>The Connections section (P13): a card per network tool.</summary>
    public ConnectionsViewModel Connections { get; }

    /// <summary>The Decoders section and the decoder output pane (Phase 4a P7, P8).</summary>
    public DecodersViewModel Decoders { get; }

    /// <summary>The <c>app.satellites</c> settings (location, lowest pass, window, UTC): Phase 4c.</summary>
    public AppSatellitesBackend SatelliteSettings { get; }

    /// <summary>The Signal Finder: the found-signals list, waterfall chips, click snapping, next and previous (Phase 5a P16).</summary>
    public SignalsViewModel Signals { get; }

    /// <summary>The bands of a band plan by name (<c>BandPlanCatalog.Get</c> in the app); unset: no band names.</summary>
    public Func<string, BandPlan?>? BandPlanLookup { get; set; }

    /// <summary>The bands of the band plan chosen in the display settings, or none.</summary>
    public IReadOnlyList<Band> CurrentBands()
    {
        string plan = store.Current.Display.BandPlan;
        return plan == NoBandPlan || BandPlanLookup?.Invoke(plan) is not { } p ? [] : p.Bands;
    }

    /// <summary>The bookmark that names <paramref name="hz"/> (any list, shown or not), by the station matcher's tolerance, or null.</summary>
    public StationMatch? MatchStation(double hz) => matcher.Match(hz, SelectedRadioMode());

    /// <summary>The selected receiver's mode value (for example <c>"WFM"</c>), or null.</summary>
    public string? SelectedRadioMode() =>
        vfos.Selected is { } v && catalog.ValueOf(new SettingId(v.Name, "mode")) is { ValueKind: JsonValueKind.String } m ? m.GetString() : null;

    /// <summary>The receivers (3c): at most four radios; the Radio section follows the selected one.</summary>
    public ReceiversViewModel Receivers { get; }

    /// <summary>The toolbar's gain control (Auto switch and slider), over the selected source's gain settings.</summary>
    public GainToolbarViewModel Gain { get; }

    /// <summary>The toolbar squelch control (switch and slider), over the selected radio squelch settings.</summary>
    public SquelchToolbarViewModel Squelch { get; }

    /// <summary>Starts the stopped source or stops the running one. Ignored while starting, stopping or switching.</summary>
    public IAsyncRelayCommand StartStopCommand => startStop;

    /// <summary>
    /// Starts the engine and loads everything the window shows: settings, sources, the command-line source or recording,
    /// VFOs, the centre, readouts, then the <c>app.display</c> settings, which it pushes to the waterfall with the
    /// bookmarks and band plan. It does not start the source.
    /// </summary>
    public async Task<StartupResult> InitializeAsync(StartupOptions o)
    {
        ArgumentNullException.ThrowIfNull(o);
        EngineResult init = await engine.InitAsync(o.EngineConfigDir, o.ModulesDir).ConfigureAwait(true);
        if (!init.Ok)
        {
            return new StartupResult(false, ShellText.Get(HelpKeys.MsgEngineDidntStart), string.IsNullOrEmpty(init.Message) ? init.Status.ToString() : init.Message);
        }

        try
        {
            await Sync.LoadAllAsync().ConfigureAwait(true);
        }
#pragma warning disable CA1031 // A failed settings load is a startup failure shown on the error page, never a crash.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            return new StartupResult(false, ShellText.Get(HelpKeys.MsgSettingsUnreadable), ex.Message);
        }

        // Push the saved (or default) display now, so the renderer does not show its dark defaults while the source loads.
        ApplyDisplay();

        await LoadSourcesAsync().ConfigureAwait(true);

        if (o.IqFile is { Length: > 0 } iq)
        {
            await OpenRecordingAsync(iq).ConfigureAwait(true);
        }
        else if (o.Source is { Length: > 0 } wanted && wanted != SelectedSource)
        {
            if (Sources.Contains(wanted))
            {
                await SelectCoreAsync(wanted).ConfigureAwait(true);
            }
            else
            {
                Status.PostMessage(ShellText.Fill(HelpKeys.MsgNoSuchSource, ("source", wanted)), StatusPriority.Warning, MessageTime);
            }
        }

        await LoadRadioStateAsync().ConfigureAwait(true);
        FollowTier();

        initialized = true;
        RefreshDisplayOwner();
        RefreshHelpOwner();
        RefreshDecodersOwner();
        RefreshSignalsOwner();
        RefreshSatellitesOwner();
        ApplyDisplay();
        PushBookmarks(force: true);
        _ = Decoders.RefreshAsync(); // the cards (a read only: loading sends nothing)
        _ = Signals.RefreshAsync(); // whether the finder is on (a read only)
        return new StartupResult(true, "", "");
    }

    /// <summary>Selects a source: stops the running one first. Calls made meanwhile wait their turn.</summary>
    public async Task SelectSourceAsync(string name)
    {
        ArgumentNullException.ThrowIfNull(name);
        SetSwitching(+1);
        try
        {
            await sourceGate.WaitAsync().ConfigureAwait(true);
            try
            {
                if (name == SelectedSource)
                {
                    return;
                }

                // Opening a device can take seconds; the picker is disabled meanwhile, so say what is happening.
                string progress = ShellText.Fill(HelpKeys.MsgSwitchingTo, ("name", name));
                Status.PostMessage(progress, StatusPriority.Info, null);
                try
                {
                    if (RunState == RunState.Running)
                    {
                        await StopCoreAsync().ConfigureAwait(true);
                        if (RunState != RunState.Stopped)
                        {
                            return; // the stop failed and was reported; stay on this source
                        }
                    }

                    await SelectCoreAsync(name).ConfigureAwait(true);
                }
                finally
                {
                    Status.ClearMessage(progress);
                }
            }
            finally
            {
                sourceGate.Release();
            }
        }
        finally
        {
            SetSwitching(-1);
        }
    }

    /// <summary>Tunes to the typed frequency. Null on success; otherwise the message for the frequency box.</summary>
    public async Task<string?> SubmitFrequencyAsync(string text)
    {
        if (!FrequencyText.TryParse(text, out double hz))
        {
            return FrequencyHint;
        }

        EngineResult r = await TuneAsync(hz).ConfigureAwait(true);
        return r.Ok ? null : TuneFailureText(r);
    }

    /// <summary>Tunes the selected VFO (the centre without one) to <paramref name="hz"/>.</summary>
    public Task<EngineResult> TuneAsync(double hz) => engine.TuneVfoAsync(vfos.Selected?.Name, hz);

    /// <summary>
    /// The wheel over the waterfall (renderer ABI 3): moves receiver <paramref name="vfo"/> (null or empty: the selected
    /// one) by <paramref name="notches"/> of its tuning step, from its frequency put on the step's grid, so a notch
    /// always lands on a channel. Notches that come before the last move has been seen count from where it is going. A
    /// decoder's VFO is never moved this way. Refusals come back in the result.
    /// </summary>
    public Task<EngineResult> TuneByStepsAsync(string? vfo, int notches)
    {
        VfoState? v = string.IsNullOrEmpty(vfo) ? vfos.Selected : vfos.All.GetValueOrDefault(vfo);
        if (notches == 0 || v is not { Selectable: true })
        {
            return Task.FromResult(new EngineResult(EngineStatus.Rejected, notches == 0 ? "no notches" : "no such receiver"));
        }

        double step = WheelStepOf(v);
        DateTimeOffset now = time.GetUtcNow();
        // From the target on screen while the engine hasn't confirmed it (a slow engine and a pause must never make a notch up
        // count from an older, lower value), else from where the receiver is.
        double from = optimistic is { } o && o.Vfo == v.Name ? o.Hz
            : wheelPending is { } p && p.Vfo == v.Name && (wheelBusy.Contains(v.Name) || now - p.At < WheelPendingFor) ? p.Hz
            : CentreHz + v.OffsetHz;
        double hz = (Math.Round(from / step, MidpointRounding.AwayFromZero) + notches) * step; // the renderer's grid (std::round)
        wheelPending = (v.Name, hz, now);
        if (v.Name == vfos.Selected?.Name)
        {
            // Owner bug (0.2.0-beta.5, "there is a delay"): the toolbar shows the new frequency at once; the engine catches up.
            optimistic = (v.Name, hz, step, now + OptimisticHoldFor);
            UpdateTuned();
        }

        wheelTargets[v.Name] = hz;
        return wheelBusy.Contains(v.Name) ? Task.FromResult(EngineResult.Success) : TuneWheelAsync(v.Name);
    }

    /// <summary>
    /// One tune in flight per receiver: notches that come meanwhile only move its target, and when the tune answers the
    /// latest target is sent (the latest wins; no per-notch round trip). A refusal resets the target and the display.
    /// </summary>
    /// <summary>A receiver's wheel step: its tuning step (snap interval), or 1 kHz when it has none.</summary>
    public static double WheelStepOf(VfoState v)
    {
        ArgumentNullException.ThrowIfNull(v);
        return v.SnapInterval > 1 ? v.SnapInterval : WheelFallbackStepHz;
    }

    /// <summary>The selected receiver's wheel step to the renderer (beta.6), whenever it changes: the renderer shows the VFO at once on the same grid.</summary>
    private void PushWheelStep()
    {
        double step = vfos.Selected is { Selectable: true } s ? WheelStepOf(s) : 0;
        if (step != pushedWheelStep)
        {
            pushedWheelStep = step;
            waterfall.SetWheelStep(step);
        }
    }

    private async Task<EngineResult> TuneWheelAsync(string vfo)
    {
        wheelBusy.Add(vfo);
        EngineResult r;
        try
        {
            double sent;
            do
            {
                sent = wheelTargets[vfo];
                r = await engine.TuneVfoAsync(vfo, sent).ConfigureAwait(true);
            }
            while (r.Ok && !disposed && wheelTargets[vfo] != sent);
        }
        finally
        {
            wheelBusy.Remove(vfo);
        }

        if (!r.Ok)
        {
            wheelPending = null; // refused: the next notch counts from where the receiver really is
            if (optimistic is { } o && o.Vfo == vfo)
            {
                optimistic = null;
                UpdateTuned();
            }
        }

        return r;
    }

    /// <summary>The toolbar's tier toggle: shown at once, then written to <c>core/ui.tier</c>.</summary>
    public async Task SetTierAsync(Tier t)
    {
        ApplyTier(t);
        tierEditingUntil = time.GetUtcNow() + SettingViewModel.EditWindow;
        tierEchoSinceEdit = false;
        ArmTierTimer();
        tierInFlight++;
        EngineResult r;
        try
        {
            r = await engine.SetValueAsync(CoreOwner, TierKey, t == Tier.Advanced ? "\"advanced\"" : "\"simple\"").ConfigureAwait(true);
        }
        finally
        {
            tierInFlight--;
        }

        if (disposed)
        {
            return;
        }

        if (!r.Ok)
        {
            tierEditingUntil = DateTimeOffset.MinValue;
            FollowTier();
            Status.PostMessage(ShellText.Fill(HelpKeys.MsgViewChangeFailed, ("reason", r.Message)), StatusPriority.Warning, MessageTime);
            return;
        }

        if (!TierEditing && tierEchoSinceEdit)
        {
            FollowTier();
        }
    }

    /// <summary>
    /// Saves the shell's files, then shuts the engine down, and returns the engine's shutdown result (a
    /// <see cref="EngineStatus.Timeout"/> means a call is stuck: the app must terminate rather than free anything).
    /// The settings flush runs on the calling (UI) thread and can take up to 10 s on a stalled disk, so the app hides
    /// the window before calling this.
    /// </summary>
    public async Task<EngineResult> ShutdownAsync(TimeSpan timeout)
    {
        Flush("settings", store.Flush);
        try
        {
            // BookmarkStore.Flush is lock-protected, so it can wait for its writes off the UI thread.
            await Task.Run(bookmarks.Flush).ConfigureAwait(true);
        }
#pragma warning disable CA1031 // Shutdown goes on whatever a save does; the store reports its own failures.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            Log?.Invoke($"main: saving bookmarks at shutdown failed: {ex.Message}");
        }

        EngineResult r = await engine.ShutdownAsync(timeout).ConfigureAwait(true);
        if (!r.Ok)
        {
            Log?.Invoke($"main: engine shutdown: {r.Status} {r.Message}");
        }

        return r;
    }

    /// <summary>
    /// Pushes the stored display settings to the waterfall, and the band plan when its JSON changed (another plan, or the
    /// same name with new content after a re-import).
    /// </summary>
    public void ApplyDisplay()
    {
        DisplayPrefs prefs = store.Current.Display;
        DisplaySettings display = AppDisplaySchema.ToDisplaySettings(prefs, waterfall.PaletteNames, onBattery, lightTheme);
        if (highContrast is { } hc)
        {
            int gray = -1;
            IReadOnlyList<string> names = waterfall.PaletteNames;
            for (int i = 0; i < names.Count && gray < 0; i++)
            {
                if (string.Equals(names[i], "Grayscale", StringComparison.Ordinal))
                {
                    gray = i;
                }
            }

            display = HighContrastDisplay.Apply(display, hc, gray);
        }

        waterfall.ApplyDisplay(display);
        bool wheelZoom = prefs.Clamped().WheelMode == "zoom";
        waterfall.SetWheelZoom(wheelZoom);
        Status.SetWheelZoom(wheelZoom);
        string plan = prefs.BandPlan;
        string? json = plan == NoBandPlan ? null : BandPlanJson?.Invoke(plan);
        if (!bandPlanPushed || !string.Equals(json, lastBandPlanJson, StringComparison.Ordinal))
        {
            bandPlanPushed = true;
            lastBandPlanJson = json;
            waterfall.SetBandPlan(json);
        }

        RefreshStationLabel(); // app.display/stationNames may have changed
        Signals.RefreshSnap(); // the band plan may have changed (band names, band centres)
    }

    /// <summary>Rebuilds the <c>app.display</c> owner from the current palette and band-plan names (after an import). Nothing happens when they are unchanged.</summary>
    public void RefreshDisplayOwner()
    {
        (IReadOnlyList<SettingDescriptor> s, IReadOnlyDictionary<string, JsonElement> v) =
            AppDisplaySchema.Build(waterfall.PaletteNames, bandPlans(), store.Current.Display);
        catalog.ReplaceOwner(AppDisplaySchema.Owner, s, v);
    }

    /// <summary>Adds (or refreshes) the <c>app.decoders</c> owner (Phase 4a P12).</summary>
    public void RefreshDecodersOwner()
    {
        (IReadOnlyList<SettingDescriptor> s, IReadOnlyDictionary<string, JsonElement> v) = AppDecodersSchema.Build(store.Current);
        catalog.ReplaceOwner(AppDecodersSchema.Owner, s, v);
    }

    /// <summary>Adds (or refreshes) the <c>app.satellites</c> owner (Phase 4c).</summary>
    public void RefreshSatellitesOwner()
    {
        (IReadOnlyList<SettingDescriptor> s, IReadOnlyDictionary<string, JsonElement> v) = AppSatellitesSchema.Build(store.Current);
        catalog.ReplaceOwner(AppSatellitesSchema.Owner, s, v);
    }

    /// <summary>Adds (or refreshes) the <c>app.signals</c> owner (Phase 5a P16).</summary>
    public void RefreshSignalsOwner()
    {
        (IReadOnlyList<SettingDescriptor> s, IReadOnlyDictionary<string, JsonElement> v) = AppSignalsSchema.Build(store.Current);
        catalog.ReplaceOwner(AppSignalsSchema.Owner, s, v);
    }

    /// <summary>Adds (or refreshes) the <c>app.help</c> owner beside <c>app.display</c>. Nothing happens when it is unchanged.</summary>
    public void RefreshHelpOwner()
    {
        (IReadOnlyList<SettingDescriptor> s, IReadOnlyDictionary<string, JsonElement> v) = AppHelpSchema.Build(store.Current);
        catalog.ReplaceOwner(AppHelpSchema.Owner, s, v);
    }

    /// <summary>
    /// After an SDR++ import (<c>ImportApplier.AfterApply</c>): the display settings list the new palettes and band plans and
    /// show the imported values, the waterfall gets them, and the source, run state, VFOs and centre are read again (the
    /// import may have stopped the radio and switched the source behind this view-model's back).
    /// </summary>
    public async Task RefreshAfterImportAsync()
    {
        if (disposed)
        {
            return;
        }

        if (initialized)
        {
            RefreshDisplayOwner();
            ApplyDisplay();
        }

        await ResyncLoggedAsync().ConfigureAwait(true);
    }

    public void Dispose()
    {
        if (disposed)
        {
            return;
        }

        disposed = true;
        engine.EventsReceived -= OnEvents;
        engine.BusyChanged -= OnBusyChanged;
        catalog.Changed -= OnCatalogChanged;
        bookmarks.Changed -= OnBookmarksChanged;
        store.SaveFailed -= OnSettingsSaveFailed;
        bookmarks.SaveFailed -= OnBookmarksSaveFailed;
        tierTimer?.Dispose();
        tierTimer = null;
        stationTimer?.Dispose();
        stationTimer = null;
        chipsTimer?.Dispose();
        chipsTimer = null;
        Mode?.Dispose();
        Bookmarks.Dispose();
        Recorder.Dispose();
        Connections.Dispose();
        Decoders.Dispose();
        Signals.Dispose();
        Receivers.Dispose();
        Gain.Dispose();
        Squelch.Dispose();
        Status.Dispose();
    }

    internal static string JsonString(string s) => Write(w => w.WriteStringValue(s));

    internal static string JsonNumber(double x) => Write(w => w.WriteNumberValue(x));

    /// <summary>Sets a setting of the selected VFO's owner (for example a bookmark's mode). NotFound without a VFO.</summary>
    internal Task<EngineResult> SetVfoSettingAsync(string key, string json) =>
        vfos.Selected is { } v
            ? engine.SetValueAsync(v.Name, key, json)
            : Task.FromResult(new EngineResult(EngineStatus.NotFound, ShellText.Get(HelpKeys.MsgNoRadioToTune)));

    /// <summary>What to tell the user when a tune failed.</summary>
    internal string TuneFailureText(EngineResult r)
    {
        if (r.Status == EngineStatus.Rejected && CenterLocked)
        {
            if (effectiveSampleRateHz is { } band)
            {
                return ShellText.Fill(HelpKeys.MsgRecordingCovers, ("low", FrequencyText.Short(centreHz - band / 2, UiFormat.Culture)), ("high", FrequencyText.Short(centreHz + band / 2, UiFormat.Culture)));
            }

            return ShellText.Fill(HelpKeys.MsgRecordingCoversAround, ("freq", FrequencyText.Short(centreHz, UiFormat.Culture)));
        }

        return string.IsNullOrEmpty(r.Message) ? ShellText.Get(HelpKeys.MsgTuneFailed) : r.Message;
    }

    private static string Write(Action<Utf8JsonWriter> write)
    {
        var buf = new ArrayBufferWriter<byte>();
        using (var w = new Utf8JsonWriter(buf, WriterOptions))
        {
            write(w);
        }

        return Encoding.UTF8.GetString(buf.WrittenSpan);
    }

    private static bool TryPayload(string json, out JsonElement root)
    {
        root = default;
        if (json is null || json.Length > SchemaParser.MaxBytes)
        {
            return false;
        }

        try
        {
            using var doc = JsonDocument.Parse(json, new JsonDocumentOptions { MaxDepth = SchemaParser.MaxDepth });
            if (doc.RootElement.ValueKind != JsonValueKind.Object)
            {
                return false;
            }

            root = doc.RootElement.Clone();
            return true;
        }
        catch (JsonException)
        {
            return false;
        }
    }

    private static double? Number(JsonElement root, string key) =>
        root.ValueKind == JsonValueKind.Object && root.TryGetProperty(key, out JsonElement v) && v.ValueKind == JsonValueKind.Number &&
        v.TryGetDouble(out double x) && double.IsFinite(x) ? x : null;

    private static string? Str(JsonElement root, string key) =>
        root.ValueKind == JsonValueKind.Object && root.TryGetProperty(key, out JsonElement v) && v.ValueKind == JsonValueKind.String ? v.GetString() : null;

    private static Tier? ParseTier(JsonElement v) =>
        v.ValueKind != JsonValueKind.String ? null
        : v.GetString() switch
        {
            "simple" => Tier.Simple,
            "advanced" => Tier.Advanced,
            _ => null,
        };

    private static bool SameJson(JsonElement a, JsonElement b) =>
        a.ValueKind == b.ValueKind && (a.ValueKind == JsonValueKind.Undefined || JsonElement.DeepEquals(a, b));

    private bool TierEditing => tierInFlight > 0 || time.GetUtcNow() < tierEditingUntil;

    private bool CanStartStop() => !IsSourceSwitching && RunState is RunState.Stopped or RunState.Running;

    private void Flush(string what, Action flush)
    {
        try
        {
            flush();
        }
#pragma warning disable CA1031 // Shutdown goes on whatever a save does; the stores report their own failures.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            Log?.Invoke($"main: saving {what} at shutdown failed: {ex.Message}");
        }
    }

    private void SetSwitching(int delta)
    {
        bool before = IsSourceSwitching;
        switchesPending += delta;
        if (before != IsSourceSwitching)
        {
            OnPropertyChanged(nameof(IsSourceSwitching));
            startStop.NotifyCanExecuteChanged();
        }
    }

    private Task StartStopAsync() => StartOrStopAsync(startOnly: false);

    /// <summary>The notifications' "Start again" / "Try again": starts a stopped source, never stops a running one.</summary>
    private Task StartOnlyAsync() => StartOrStopAsync(startOnly: true);

    private async Task StartOrStopAsync(bool startOnly)
    {
        if (IsSourceSwitching || RunState is not (RunState.Stopped or RunState.Running) || (startOnly && RunState != RunState.Stopped))
        {
            return;
        }

        // The click meant "the opposite of what the button showed". A click queued behind a start or stop acts only if
        // the state is still the one it saw: a second "Stop" queued behind the first must not start the radio again.
        RunState clickedOn = RunState;
        await sourceGate.WaitAsync().ConfigureAwait(true);
        try
        {
            if (RunState != clickedOn)
            {
                return;
            }

            if (RunState == RunState.Stopped)
            {
                await StartCoreAsync().ConfigureAwait(true);
            }
            else if (RunState == RunState.Running && !startOnly)
            {
                await StopCoreAsync().ConfigureAwait(true);
            }
        }
        finally
        {
            sourceGate.Release();
        }
    }

    private async Task StartCoreAsync()
    {
        string source = SelectedSource ?? ShellText.Get(HelpKeys.MsgTheRadio);
        RunState = RunState.Starting;
        EngineResult r = await engine.StartAsync().ConfigureAwait(true);
        if (r.Ok)
        {
            if (RunState == RunState.Starting)
            {
                RunState = RunState.Running;
            }

            OnStartSucceeded();
            return;
        }

        if (RunState == RunState.Starting)
        {
            RunState = RunState.Stopped;
        }

        string startFailedTitle = ShellText.Fill(HelpKeys.MsgStartFailedTitle, ("source", source));
        if (source == RtlSdrSource && ShowDriverSetup is { } showDriver && await RtlNeedsDriverWithinAsync().ConfigureAwait(true))
        {
            Notifications.Show(new ShellNotification(StartFailedId, NotificationSeverity.Error, startFailedTitle,
                Help.Text(HelpKeys.DriverStartFailedNeedsDriver),
                [new NotificationAction(ShellText.Get(HelpKeys.MsgInstallDriver), showDriver), new NotificationAction(ShellText.Get(HelpKeys.MsgTryAgain), StartOnlyAsync)]));
            return;
        }

        Notifications.Show(new ShellNotification(StartFailedId, NotificationSeverity.Error, startFailedTitle,
            string.IsNullOrEmpty(r.Message) ? ShellText.Get(HelpKeys.MsgEngineRefusedStart) : r.Message,
            [new NotificationAction(ShellText.Get(HelpKeys.MsgTryAgain), StartOnlyAsync)]));
    }

    /// <summary>
    /// Asks <see cref="RtlNeedsDriverAsync"/> whether the RTL-SDR needs a driver, waiting at most
    /// <see cref="DriverCheckTimeout"/>. A check that is slow, throws or is unset counts as "no".
    /// </summary>
    private async Task<bool> RtlNeedsDriverWithinAsync()
    {
        if (RtlNeedsDriverAsync is not { } check)
        {
            return false;
        }

        using var cts = new CancellationTokenSource(DriverCheckTimeout, time);
        try
        {
            return await check(cts.Token).WaitAsync(DriverCheckTimeout, time).ConfigureAwait(true);
        }
        catch (Exception ex) when (ex is TimeoutException or OperationCanceledException)
        {
            Log?.Invoke("main: the RTL-SDR driver check took too long; showing the plain start failure");
            return false;
        }
#pragma warning disable CA1031 // The check is advice only; the plain failure still shows.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            Log?.Invoke($"main: the RTL-SDR driver check failed: {ex.Message}");
            return false;
        }
    }

    /// <summary>The selected source runs: the lost-device and start-failure notes are out of date.</summary>
    private void OnStartSucceeded()
    {
        Notifications.Dismiss(DeviceLostId);
        Notifications.Dismiss(StartFailedId);
        if (deviceLostMessage is not null)
        {
            deviceLostMessage = null;
            Status.SetSticky(null, StatusPriority.Warning);
        }
    }

    private async Task StopCoreAsync()
    {
        RunState = RunState.Stopping;
        EngineResult r = await engine.StopAsync().ConfigureAwait(true);
        if (r.Ok)
        {
            RunState = RunState.Stopped;
            return;
        }

        if (RunState == RunState.Stopping)
        {
            RunState = RunState.Running;
        }

        Status.PostMessage(ShellText.Fill(HelpKeys.MsgStopFailed, ("reason", r.Message)), StatusPriority.Warning, MessageTime);
    }

    /// <summary>Selects <paramref name="name"/> in the engine (the source is not running) and follows the new centre.</summary>
    private async Task SelectCoreAsync(string name)
    {
        EngineResult r = await engine.SelectSourceAsync(name).ConfigureAwait(true);
        if (!r.Ok)
        {
            Status.PostMessage(ShellText.Fill(HelpKeys.MsgSwitchFailed, ("name", name), ("reason", r.Message)), StatusPriority.Warning, MessageTime);
            return;
        }

        SetSelectedSource(name);
        sampleRateHz = null;
        effectiveSampleRateHz = null; // the new source's band is unknown until its SAMPLE_RATE_CHANGED
        await LoadCentreAsync().ConfigureAwait(true);
        UpdateStatusSource();
    }

    /// <summary>Opens a recording: File, then float32 off, then the path (so a stored float32 can't misread a 16-bit WAV).</summary>
    private async Task OpenRecordingAsync(string path)
    {
        await SelectCoreAsync(FileSource).ConfigureAwait(true);
        if (SelectedSource != FileSource)
        {
            return;
        }

        string owner = SourcePrefix + FileSource;
        EngineResult f = await engine.SetValueAsync(owner, "float32", "false").ConfigureAwait(true);
        if (!f.Ok)
        {
            Status.PostMessage(ShellText.Fill(HelpKeys.MsgOpenRecordingFailed, ("reason", f.Message)), StatusPriority.Warning, MessageTime);
            return;
        }

        EngineResult p = await engine.SetValueAsync(owner, "path", JsonString(path)).ConfigureAwait(true);
        if (!p.Ok)
        {
            Status.PostMessage(ShellText.Fill(HelpKeys.MsgOpenRecordingFailed, ("reason", p.Message)), StatusPriority.Warning, MessageTime);
        }
    }

    private async Task LoadSourcesAsync()
    {
        EngineResult<IReadOnlyList<string>> list = await engine.ListSourcesAsync().ConfigureAwait(true);
        if (list.Ok && list.Value is not null)
        {
            if (!Sources.SequenceEqual(list.Value))
            {
                Sources.Clear();
                foreach (string s in list.Value)
                {
                    Sources.Add(s);
                }
            }
        }
        else
        {
            Log?.Invoke($"main: could not list sources ({list.Status}): {list.Message}");
        }

        EngineResult<string?> selected = await engine.GetSelectedSourceAsync().ConfigureAwait(true);
        if (selected.Ok)
        {
            SetSelectedSource(selected.Value);
        }
    }

    /// <summary>Run state, VFOs, centre and readouts.</summary>
    private async Task LoadRadioStateAsync()
    {
        EngineResult<bool> running = await engine.IsRunningAsync().ConfigureAwait(true);
        if (running.Ok && RunState is RunState.Stopped or RunState.Running)
        {
            RunState = running.Value ? RunState.Running : RunState.Stopped;
        }

        EngineResult<string> list = await engine.ListVfosJsonAsync().ConfigureAwait(true);
        if (list.Ok && list.Value is not null)
        {
            vfos.Replace(list.Value);
        }

        await LoadCentreAsync().ConfigureAwait(true);
        OnVfosChanged();

        if (vfos.Selected is { } v)
        {
            EngineResult<string> tel = await engine.GetTelemetryJsonAsync(v.Name).ConfigureAwait(true);
            if (tel.Ok && tel.Value is not null && TryPayload(tel.Value, out JsonElement root))
            {
                foreach (JsonProperty p in root.EnumerateObject())
                {
                    Status.OnTelemetry(v.Name, p.Name, p.Value);
                }
            }
        }

        if (SelectedSource is { } src)
        {
            var overload = new SettingId(SourcePrefix + src, "overloadFraction");
            Status.OnTelemetry(overload.Owner, overload.Key, catalog.TelemetryOf(overload));
        }

        UpdateStatusSource();
    }

    private async Task LoadCentreAsync()
    {
        EngineResult<(double Hz, bool Locked)> c = await engine.GetCenterFrequencyAsync().ConfigureAwait(true);
        if (c.Ok)
        {
            centreHz = c.Value.Hz;
            CenterLocked = c.Value.Locked;
            UpdateTuned();
        }
    }

    /// <summary>After <c>EVENTS_DROPPED</c> or <c>MODULES_CHANGED</c>: re-read what this view-model mirrors from events.</summary>
    private async Task ResyncAsync()
    {
        await LoadSourcesAsync().ConfigureAwait(true);
        await LoadRadioStateAsync().ConfigureAwait(true);
    }

    /// <summary>Runs <see cref="ResyncAsync"/> and logs a failure. The catch runs where the awaits resumed: the UI thread.</summary>
    private async Task ResyncLoggedAsync()
    {
        try
        {
            await ResyncAsync().ConfigureAwait(true);
        }
#pragma warning disable CA1031 // A failed resync is logged; the next event or resync tries again.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            Log?.Invoke("main: resync failed: " + ex.Message);
        }
    }

    private void SetSelectedSource(string? name)
    {
        SelectedSource = name;
        Panel.SelectedSource = name;
        UpdateStatusSource();
    }

    private void UpdateTuned()
    {
        PushWheelStep();
        double hz = centreHz + (vfos.Selected?.OffsetHz ?? 0);
        if (optimistic is { } o)
        {
            // The wheel's target until the engine reports it (or a moment passes, or another receiver is selected).
            if (o.Vfo != vfos.Selected?.Name || time.GetUtcNow() > o.Until || Math.Abs(hz - o.Hz) < o.Step / 2)
            {
                optimistic = null;
            }
            else
            {
                hz = o.Hz;
            }
        }

        if (hz != tunedHz)
        {
            HoldStation(); // a new frequency: the previous station's name must not linger
        }

        TunedHz = hz;
        TunedText = FrequencyText.Toolbar(hz, UiFormat.Culture);
        RefreshStationLabel();
    }

    private void UpdateStatusSource() =>
        Status.SetSource(SelectedSource, sampleRateHz ?? CatalogSampleRate(), RunState == RunState.Running);

    /// <summary>The selected source's configured rate (for example RTL-SDR's <c>"2400000"</c>) until the engine reports one.</summary>
    private double? CatalogSampleRate()
    {
        if (SelectedSource is null)
        {
            return null;
        }

        JsonElement v = catalog.ValueOf(new SettingId(SourcePrefix + SelectedSource, "sampleRate"));
        return v.ValueKind switch
        {
            JsonValueKind.Number when v.TryGetDouble(out double x) && x > 0 && double.IsFinite(x) => x,
            JsonValueKind.String when double.TryParse(v.GetString(), NumberStyles.Float, CultureInfo.InvariantCulture, out double y) && y > 0 && double.IsFinite(y) => y,
            _ => null,
        };
    }

    private void OnVfosChanged()
    {
        UpdateTuned();
        Status.SelectedVfo = vfos.Selected?.Name;
        Panel.SelectedRadio = vfos.Selected?.Name; // 3c: the Radio section shows the selected receiver's settings
        OnPropertyChanged(nameof(SelectedVfo));
        RefreshMode();
        RefreshStation();
    }

    /// <summary>Hides the station name until a new <c>rdsPS</c> arrives or <see cref="StationNameHold"/> passes.</summary>
    private void HoldStation()
    {
        if (disposed)
        {
            return;
        }

        stationHeld = true;
        int generation = ++stationHoldGeneration;
        stationTimer?.Dispose();
        stationTimer = time.CreateTimer(_ => ui.Post(() =>
        {
            if (!disposed && generation == stationHoldGeneration)
            {
                stationHeld = false;
                RefreshStation();
            }
        }), null, StationNameHold, Timeout.InfiniteTimeSpan);
        RefreshStation();
    }

    /// <summary>Shows the selected radio's RDS station name and text, or clears them (see <see cref="StationName"/>).</summary>
    private void RefreshStation()
    {
        string? name = null;
        string? text = null;
        if (!disposed && !stationHeld && runState == RunState.Running && vfos.Selected is { } v &&
            catalog.ValueOf(new SettingId(v.Name, "mode")) is { ValueKind: JsonValueKind.String } m && m.GetString() == "WFM" &&
            catalog.ValueOf(new SettingId(v.Name, "rds")).ValueKind == JsonValueKind.True)
        {
            name = catalog.TelemetryOf(new SettingId(v.Name, "rdsPS")) is { ValueKind: JsonValueKind.String } ps ? RdsStationName.Clean(ps.GetString()) : null;
            text = name is null ? null : RdsText(catalog.TelemetryOf(new SettingId(v.Name, "rdsRT")));
        }

        StationName = name;
        StationText = text;
        RefreshStationLabel();
    }

    /// <summary>
    /// Recomputes <see cref="StationLabel"/> and its source and tooltip (P3), and resends the waterfall's bookmarks when
    /// the matched bookmark changed (its chip is placed first, at priority 9).
    /// </summary>
    private void RefreshStationLabel()
    {
        if (disposed)
        {
            return;
        }

        StationMatch? match = matcher.Match(TunedHz, SelectedRadioMode());
        Bookmark? named = store.Current.Display.StationNames && match?.Bookmark is { } mb && !string.IsNullOrWhiteSpace(mb.Name) ? mb : null;
        if (StationName is { } rds)
        {
            string? inList = named is null ? null : Help.Text(HelpKeys.StationListsInYourList)
                .Replace("{list}", named.List, StringComparison.Ordinal).Replace("{name}", named.Name, StringComparison.Ordinal);
            string tip = string.Join("\n", new[] { StationText, inList }.Where(s => !string.IsNullOrEmpty(s)));
            StationLabel = rds;
            StationLabelSource = StationSource.Rds;
            StationLabelTooltip = tip.Length == 0 ? null : tip;
        }
        else if (named is not null)
        {
            StationLabel = named.Name;
            StationLabelSource = StationSource.Bookmark;
            StationLabelTooltip = named.Notes ?? ChipHint(named.List);
        }
        else
        {
            StationLabel = null;
            StationLabelSource = StationSource.None;
            StationLabelTooltip = null;
        }

        if (!Equals(match?.Bookmark, matchedBookmark))
        {
            matchedBookmark = match?.Bookmark;
            if (initialized)
            {
                PushBookmarks(force: false);
            }
        }
    }

    private string ChipHint(string list) => Help.Text(HelpKeys.StationListsChipHint).Replace("{list}", list, StringComparison.Ordinal);

    /// <summary>A trimmed, non-blank RDS string readout, or null.</summary>
    private static string? RdsText(JsonElement v) =>
        v.ValueKind == JsonValueKind.String && v.GetString()!.Trim() is { Length: > 0 } s ? s : null;

    /// <summary>Points <see cref="Mode"/> at the selected VFO owner's <c>mode</c> setting, reusing the row when it is the same setting.</summary>
    private void RefreshMode()
    {
        if (disposed)
        {
            return;
        }

        if (vfos.Selected is not { } v || !catalog.TryGet(new SettingId(v.Name, "mode"), out SettingDescriptor d))
        {
            if (Mode is { } old)
            {
                Mode = null;
                old.Dispose();
            }

            return;
        }

        JsonElement value = catalog.ValueOf(d.Id);
        if (Mode is { } current && current.Id == d.Id)
        {
            current.UpdateDescriptor(d);
            if (!SameJson(current.EngineValue, value))
            {
                current.OnEngineValue(value); // an unchanged value is no echo: it must not end an edit early
            }

            return;
        }

        SettingViewModel? previous = Mode;
        Mode = new SettingViewModel(d, value, engineBackend, NoFilePicker.Instance, ui, time);
        previous?.Dispose();
    }

    private void OnCatalogChanged(SettingsCatalogChange change)
    {
        if (disposed)
        {
            return;
        }

        if (change.Owner == CoreOwner &&
            (change.Kind == SettingsChangeKind.OwnerReplaced || (change.Kind == SettingsChangeKind.Values && change.Keys.Contains(TierKey))))
        {
            tierEchoSinceEdit = true;
            if (!TierEditing)
            {
                FollowTier();
            }
        }

        if (vfos.Selected is not { } v || change.Owner != v.Name)
        {
            return;
        }

        switch (change.Kind)
        {
            case SettingsChangeKind.Values when change.Keys.Contains("mode") && Mode is { } m && m.Id.Owner == v.Name:
                m.OnEngineValue(catalog.ValueOf(m.Id));
                break;
            case SettingsChangeKind.Visibility when change.Keys.Contains("mode"):
            case SettingsChangeKind.OwnerReplaced:
            case SettingsChangeKind.OwnerRemoved:
                RefreshMode();
                break;
        }

        // The catalog raises a value change even when the value is the same; only a different mode clears the name.
        string? modeNow = change.Kind == SettingsChangeKind.Values && change.Keys.Contains("mode") &&
            catalog.ValueOf(new SettingId(v.Name, "mode")) is { ValueKind: JsonValueKind.String } mv ? mv.GetString() : stationMode;
        if (!string.Equals(modeNow, stationMode, StringComparison.Ordinal))
        {
            stationMode = modeNow;
            HoldStation(); // a new mode: a new demodulator, so the old name must not linger
        }
        else if (change.Kind != SettingsChangeKind.Telemetry || change.Keys.Contains("rdsPS") || change.Keys.Contains("rdsRT"))
        {
            RefreshStation();
        }
    }

    /// <summary>Shows the engine's <c>core/ui.tier</c>, if it has a valid one.</summary>
    private void FollowTier()
    {
        if (ParseTier(catalog.ValueOf(new SettingId(CoreOwner, TierKey))) is { } t)
        {
            ApplyTier(t);
        }
    }

    private void ApplyTier(Tier t)
    {
        Tier = t;
        Panel.Tier = t;
    }

    private void ArmTierTimer()
    {
        if (disposed)
        {
            return;
        }

        if (tierTimer is null)
        {
            tierTimer = time.CreateTimer(_ => ui.Post(OnTierWindowEnded), null, SettingViewModel.EditWindow, Timeout.InfiniteTimeSpan);
        }
        else
        {
            tierTimer.Change(SettingViewModel.EditWindow, Timeout.InfiniteTimeSpan);
        }
    }

    /// <summary>UI thread (posted by the timer).</summary>
    private void OnTierWindowEnded()
    {
        if (!disposed && !TierEditing && tierEchoSinceEdit)
        {
            FollowTier();
        }
    }

    private void OnSettingsSaveFailed(string message) => ShowSaveFailed(SettingsSaveFailedId, ShellText.Get(HelpKeys.MsgSettingsNotSaved), message);

    private void OnBookmarksSaveFailed(string message) => ShowSaveFailed(BookmarksSaveFailedId, ShellText.Get(HelpKeys.MsgBookmarksNotSaved), message);

    /// <summary>
    /// A store couldn't write its file (full disk, a locked or read-only folder). The stores raise this once per failure
    /// streak, the bookmark store on a thread-pool thread, so it is always marshalled to the UI thread. The notification
    /// stays until dismissed (a status message would be gone in 8 s), and its fixed id keeps it to one per store.
    /// </summary>
    private void ShowSaveFailed(string id, string title, string message) =>
        ui.Post(() =>
        {
            if (disposed)
            {
                return;
            }

            Notifications.Show(new ShellNotification(id, NotificationSeverity.Warning, title,
                ShellText.Fill(HelpKeys.MsgSaveFailedAdvice, ("reason", message)), []));
            Status.PostMessage(title + ": " + message, StatusPriority.Warning, MessageTime);
        });

    private void OnBusyChanged(bool busy)
    {
        if (disposed)
        {
            return;
        }

        IsEngineBusy = busy;
        if (busy)
        {
            Status.PostMessage(BusyMessage, StatusPriority.Warning, null);
        }
        else
        {
            Status.ClearMessage(BusyMessage);
        }
    }

    private void OnBookmarksChanged()
    {
        if (disposed)
        {
            return;
        }

        matcher = new StationMatcher(bookmarks.Lists);
        RefreshStationLabel();
        if (initialized)
        {
            PushBookmarks(force: false);
        }
    }

    /// <summary>
    /// Sends the bookmark chips to the waterfall when they changed (ruling B3): at most one payload per
    /// <see cref="BookmarkPushInterval"/>; a change inside the interval is sent, as it then is, when the interval ends.
    /// </summary>
    private void PushBookmarks(bool force)
    {
        if (disposed)
        {
            return;
        }

        List<WaterfallBookmark> chips = BuildChips();
        if (!force && lastChips is not null && lastChips.SequenceEqual(chips))
        {
            return;
        }

        DateTimeOffset now = time.GetUtcNow();
        TimeSpan wait = BookmarkPushInterval - (now - lastChipsAt);
        if (!force && wait > TimeSpan.Zero)
        {
            chipsTimer ??= time.CreateTimer(_ => ui.Post(() =>
            {
                chipsTimer?.Dispose();
                chipsTimer = null;
                PushBookmarks(force: false);
            }), null, wait, Timeout.InfiniteTimeSpan);
            return;
        }

        chipsTimer?.Dispose();
        chipsTimer = null;
        lastChipsAt = now;
        lastChips = chips;
        waterfall.SetBookmarks(chips);
    }

    /// <summary>
    /// The chips of the shown lists, in list order, at most <see cref="WaterfallBookmarkJson.MaxCount"/>: the matched
    /// bookmark first at priority 9, the rest at 5 minus the list's place among the shown lists (never below 0), in the
    /// list's colour, with the notes (or the list's name) as the hint.
    /// </summary>
    private List<WaterfallBookmark> BuildChips()
    {
        var chips = new List<WaterfallBookmark>();
        WaterfallBookmark? first = null;
        int shownIndex = 0;
        foreach (BookmarkList l in bookmarks.Lists)
        {
            if (!l.Shown)
            {
                continue;
            }

            string color = highContrast?.BookmarkChipColor ?? l.Color ?? DefaultChipColor;
            int priority = Math.Max(0, 5 - shownIndex++);
            string? listHint = null;
            foreach (Bookmark b in l.Bookmarks)
            {
                bool isMatch = first is null && b == matchedBookmark;
                if (!isMatch && chips.Count >= WaterfallBookmarkJson.MaxCount)
                {
                    continue;
                }

                listHint ??= ChipHint(l.Name);
                var chip = new WaterfallBookmark(b.Name, b.FrequencyHz, color, isMatch ? 9 : priority, b.Notes ?? listHint);
                if (isMatch)
                {
                    first = chip;
                }
                else
                {
                    chips.Add(chip);
                }
            }

            if (first is not null && chips.Count >= WaterfallBookmarkJson.MaxCount)
            {
                break;
            }
        }

        if (first is not null)
        {
            chips.Insert(0, first);
            if (chips.Count > WaterfallBookmarkJson.MaxCount)
            {
                chips.RemoveAt(chips.Count - 1);
            }
        }

        // The found signals' chips follow the bookmark chips (Phase 5a P16); the bookmarks keep the room first.
        foreach (WaterfallBookmark s in Signals.Chips(chips))
        {
            if (chips.Count >= WaterfallBookmarkJson.MaxCount)
            {
                break;
            }

            chips.Add(s);
        }

        return chips;
    }

    /// <summary>Resends the waterfall's chips when they changed (the found signals changed); at most 4 a second like every push.</summary>
    public void RefreshWaterfallChips()
    {
        if (initialized)
        {
            PushBookmarks(force: false);
        }
    }

    private void OnEvents(IReadOnlyList<EngineEvent> batch)
    {
        if (disposed)
        {
            return;
        }

        bool resync = false;
        foreach (EngineEvent e in batch)
        {
            switch (e.Type)
            {
                case EngineEventType.SourceStarted:
                    OnSourceStarted(e.Owner);
                    break;
                case EngineEventType.SourceStopped:
                    OnSourceStopped(e);
                    break;
                case EngineEventType.DeviceLost:
                    OnDeviceLost(e);
                    break;
                case EngineEventType.Overload:
                    OnOverload(e);
                    break;
                case EngineEventType.SampleRateChanged:
                    if (TryPayload(e.PayloadJson, out JsonElement rates))
                    {
                        if (Number(rates, "sampleRate") is { } sr && sr > 0)
                        {
                            sampleRateHz = sr;
                        }

                        if (Number(rates, "effectiveSampleRate") is { } er && er > 0)
                        {
                            effectiveSampleRateHz = er;
                        }

                        UpdateStatusSource();
                    }

                    break;
                case EngineEventType.VfoChanged:
                    if (vfos.Apply(e.PayloadJson))
                    {
                        OnVfosChanged();
                    }

                    VfoUpdated?.Invoke(e.Owner, vfos.All.TryGetValue(e.Owner, out VfoState? now) ? now : null);
                    break;
                case EngineEventType.FrequencyChanged:
                    if (TryPayload(e.PayloadJson, out JsonElement f))
                    {
                        if (Number(f, "hz") is { } hz)
                        {
                            centreHz = hz;
                        }

                        if (f.TryGetProperty("locked", out JsonElement locked) && locked.ValueKind is JsonValueKind.True or JsonValueKind.False)
                        {
                            CenterLocked = locked.GetBoolean();
                        }

                        UpdateTuned();
                    }

                    break;
                case EngineEventType.Log:
                    if (TryPayload(e.PayloadJson, out JsonElement log) && Str(log, "message") is { Length: > 0 } text)
                    {
                        Log?.Invoke($"engine {Str(log, "level")}: {text}");
                        if (Str(log, "level") == "error")
                        {
                            Status.PostMessage(text, StatusPriority.Warning, MessageTime);
                        }
                    }

                    break;
                case EngineEventType.Telemetry:
                    OnTelemetry(e);
                    break;
                case EngineEventType.EventsDropped:
                case EngineEventType.ModulesChanged:
                    resync = true;
                    break;
            }

        }

        if (resync)
        {
            _ = ResyncLoggedAsync();
        }
    }

    private void OnSourceStarted(string owner)
    {
        if (owner != SelectedSource)
        {
            return;
        }

        if (RunState != RunState.Stopping)
        {
            RunState = RunState.Running;
        }

        OnStartSucceeded();
        SourceStarted?.Invoke();
    }

    private void OnSourceStopped(EngineEvent e)
    {
        string reason = TryPayload(e.PayloadJson, out JsonElement p) ? Str(p, "reason") ?? "" : "";
        Status.OnOverload(e.Owner, false);
        if (e.Owner != SelectedSource)
        {
            return;
        }

        if (RunState is RunState.Running or RunState.Stopping)
        {
            RunState = RunState.Stopped;
        }

        Status.ClearSignal();
        SetOverload(false);
        SourceStopped?.Invoke(reason);
    }

    private void OnDeviceLost(EngineEvent e)
    {
        string message = TryPayload(e.PayloadJson, out JsonElement p) && Str(p, "message") is { Length: > 0 } m ? m : ShellText.Get(HelpKeys.MsgDeviceStopped);
        if (e.Owner.StartsWith(SinkPrefix, StringComparison.Ordinal))
        {
            var device = new SettingId(e.Owner, "device");
            Notifications.Show(new ShellNotification(AudioOutputId, NotificationSeverity.Informational, ShellText.Get(HelpKeys.MsgNoSoundOutput), message,
                [new NotificationAction(ShellText.Get(HelpKeys.MsgAudioSettings), () =>
                {
                    Panel.Reveal(device);
                    return Task.CompletedTask;
                })]));
            return;
        }

        if (e.Owner == SelectedSource && RunState != RunState.Stopped)
        {
            RunState = RunState.Stopped;
        }

        Notifications.Show(new ShellNotification(DeviceLostId, NotificationSeverity.Warning, ShellText.Fill(HelpKeys.MsgDeviceDisconnected, ("device", e.Owner)), message,
            [new NotificationAction(ShellText.Get(HelpKeys.MsgStartAgain), StartOnlyAsync)]));
        deviceLostMessage = ShellText.Fill(HelpKeys.MsgDeviceDisconnectedPlugBack, ("device", e.Owner));
        Status.SetSticky(deviceLostMessage, StatusPriority.Warning); // comes back after later messages until a start succeeds
    }

    private void OnOverload(EngineEvent e)
    {
        if (!TryPayload(e.PayloadJson, out JsonElement p) || !p.TryGetProperty("overloaded", out JsonElement o) ||
            o.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
        {
            return;
        }

        bool on = o.GetBoolean();
        Status.OnOverload(e.Owner, on);
        if (e.Owner == SelectedSource)
        {
            SetOverload(on);
        }
    }

    private void SetOverload(bool on)
    {
        if (overloadOn != on)
        {
            overloadOn = on;
            OverloadChanged?.Invoke(on);
        }
    }

    private void OnTelemetry(EngineEvent e)
    {
        if (!TryPayload(e.PayloadJson, out JsonElement p) || Str(p, "key") is not { Length: > 0 } key || !p.TryGetProperty("value", out JsonElement value))
        {
            return;
        }

        Status.OnTelemetry(e.Owner, key, value);
        if (key == "rdsPS" && stationHeld && e.Owner == vfos.Selected?.Name)
        {
            // The engine sends a readout only when it changes, so this one came after the tune (events arrive in order).
            stationHeld = false;
            RefreshStation();
        }

        TelemetryUpdated?.Invoke(new SettingId(e.Owner, key), value);
    }

    /// <summary>The mode picker never browses for files.</summary>
    private sealed class NoFilePicker : IFilePicker
    {
        public static readonly NoFilePicker Instance = new();

        public Task<string?> PickFileAsync(IReadOnlyList<string> extensions) => Task.FromResult<string?>(null);

        public Task<string?> PickFolderAsync() => Task.FromResult<string?>(null);
    }
}
