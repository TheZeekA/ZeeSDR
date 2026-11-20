// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Globalization;
using System.Text;
using System.Text.Json;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using ZeeSDR.Shell.Bookmarks;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Palette;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Signals;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Text;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>
/// The Signal Finder as the shell shows it (Phase 5a Task 10, P16): the list of found signals (nearest the tuned
/// frequency first), waterfall chips, click snapping, Next and Previous, and the palette items.
/// <list type="bullet">
/// <item>Loading it sends nothing: <see cref="RefreshAsync"/> only reads. The finder turns on only through
/// <see cref="ToggleCommand"/>.</item>
/// <item><see cref="Tune"/> moves the selected VFO to the signal's centre and never touches mode or bandwidth.</item>
/// <item><see cref="SnapHz"/> runs on the render thread (pre-flight ruling B2): it reads an immutable snapshot that is
/// swapped atomically, never <see cref="Items"/>, and does not snap when a bookmark chip, a signal chip or a band centre
/// lies within 1 Hz of the click.</item>
/// </list>
/// UI thread, except <see cref="SnapHz"/>.
/// </summary>
public sealed partial class SignalsViewModel : ObservableObject, IDisposable
{
    /// <summary>A click this close (Hz) to a bookmark chip, a signal chip or a band centre is that chip's own click and is never snapped.</summary>
    public const double ChipClickHz = 1;

    /// <summary>The snap window never gets narrower than this half-width (Hz).</summary>
    public const double MinSnapWindowHz = 1_000;

    /// <summary>Next and Previous skip signals within this many Hz of the tuned frequency.</summary>
    public const double NearbyHz = 1_000;

    /// <summary>The signal count in the section header changes at most this often.</summary>
    public static readonly TimeSpan CountInterval = TimeSpan.FromSeconds(5);

    public const string ActiveChipColor = "#F472B6";
    public const string InactiveChipColor = "#F472B680";

    private static readonly SnapState NoSnap = new(false, [], [], []);
    private static readonly TimeSpan MessageTime = TimeSpan.FromSeconds(8);

    private readonly IEngineClient engine;
    private readonly MainViewModel main;
    private readonly AppSettingsStore store;
    private readonly TimeProvider time;
    private readonly IUiDispatcher ui;
    private readonly List<DetectedSignal> current = [];
    private SnapState snap = NoSnap;
    private double[] bookmarkHz = [];
    private IReadOnlyList<Band>? centresFrom;
    private double[] bandCentres = [];
    private bool isOn;
    private bool disposed;
    private string countText = "";
    private int shownCount = -1;
    private DateTimeOffset countAt = DateTimeOffset.MinValue;
    private ITimer? countTimer;

    public SignalsViewModel(IEngineClient engine, MainViewModel main, SettingsCatalog catalog, AppSettingsStore store, IUiDispatcher ui, TimeProvider time)
    {
        this.engine = engine ?? throw new ArgumentNullException(nameof(engine));
        this.main = main ?? throw new ArgumentNullException(nameof(main));
        ArgumentNullException.ThrowIfNull(catalog);
        this.store = store ?? throw new ArgumentNullException(nameof(store));
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        Client = new SignalFinderClient(engine, ui, s => Log?.Invoke(s), time);
        Settings = new AppSignalsBackend(store, catalog);
        ToggleCommand = new AsyncRelayCommand(ToggleAsync);
        TuneCommand = new AsyncRelayCommand<SignalItemViewModel>(i => i is null ? Task.CompletedTask : TuneAsync(i.Signal));
        NextCommand = new AsyncRelayCommand(() => StepAsync(up: true));
        PreviousCommand = new AsyncRelayCommand(() => StepAsync(up: false));
        BookmarkCommand = new RelayCommand<SignalItemViewModel>(Bookmark);
        Client.Updated += OnUpdated;
        Client.EnabledChanged += OnEnabledChanged;
        Settings.Changed += OnSettingsChanged;
        main.TelemetryUpdated += OnTelemetry;
        main.PropertyChanged += OnMainPropertyChanged;
        engine.EventsReceived += OnEvents;
    }

    /// <summary>The found signals, nearest the tuned frequency first (UI thread; the render thread never reads it).</summary>
    public ObservableCollection<SignalItemViewModel> Items { get; } = [];

    /// <summary>The finder is on.</summary>
    public bool IsOn
    {
        get => isOn;
        private set
        {
            if (SetProperty(ref isOn, value))
            {
                OnPropertyChanged(nameof(ToggleText));
                OnPropertyChanged(nameof(ExplainText));
            }
        }
    }

    /// <summary>"Find signals" or "Stop finding signals".</summary>
    public string ToggleText => Help.Text(IsOn ? HelpKeys.SignalsTurnOff : HelpKeys.SignalsTurnOn);

    /// <summary>The sentence of the empty or off section; empty while signals are listed.</summary>
    public string ExplainText => !IsOn ? Help.Text(HelpKeys.SignalsOffExplain) : Items.Count == 0 ? Help.Text(HelpKeys.SignalsEmptyExplain) : "";

    /// <summary>"{n} signals" for the section header's polite live region; changes at most once every <see cref="CountInterval"/>.</summary>
    public string CountText
    {
        get => countText;
        private set => SetProperty(ref countText, value);
    }

    public IAsyncRelayCommand ToggleCommand { get; }

    public IAsyncRelayCommand<SignalItemViewModel> TuneCommand { get; }

    public IAsyncRelayCommand NextCommand { get; }

    public IAsyncRelayCommand PreviousCommand { get; }

    public IRelayCommand<SignalItemViewModel> BookmarkCommand { get; }

    /// <summary>The <c>app.signals</c> backend (the app registers it for the panel).</summary>
    public AppSignalsBackend Settings { get; }

    public SignalFinderClient Client { get; }

    /// <summary>Where the client and this view-model log (counts and errors only, never a frequency).</summary>
    public Action<string>? Log { get; set; }

    /// <summary>Raised with the sentence to announce (UI thread): after a Tune, Next or Previous, and when there is no next or previous signal.</summary>
    public event Action<string>? Announce;

    /// <summary>The help pack the view-model words its text from (the section words its labels from it too).</summary>
    public HelpPack Help => main.Help;

    /// <summary>Reads whether the finder is on (reads only; nothing is sent to the engine).</summary>
    public Task RefreshAsync() => Client.RefreshAsync();

    /// <summary>
    /// The frequency a double-click at <paramref name="clickedHz"/> tunes to. Render thread: it reads one immutable
    /// snapshot (swapped atomically, B2) and never <see cref="Items"/>. Within half a signal's width (at least 1 kHz) of
    /// a found signal it is that signal's centre, unless a bookmark chip, a signal chip or a band centre lies within 1 Hz
    /// of the click (that chip's own click); with <c>snapClicks</c> off, or no signal, it is the click.
    /// </summary>
    public double SnapHz(double clickedHz)
    {
        SnapState s = Volatile.Read(ref snap);
        if (!s.Enabled || s.Signals.Length == 0 || !double.IsFinite(clickedHz) || NearAny(s.BookmarkHz, clickedHz) || NearAny(s.BandCentres, clickedHz)
            || NearAny(s.SignalHz, clickedHz))
        {
            return clickedHz;
        }

        double best = clickedHz;
        double bestDistance = double.MaxValue;
        foreach (SnapEntry e in s.Signals)
        {
            double d = Math.Abs(e.Hz - clickedHz);
            if (d <= e.Window && d < bestDistance)
            {
                best = e.Hz;
                bestDistance = d;
            }
        }

        return best;
    }

    /// <summary>
    /// The waterfall chips of the found signals (P16), to follow the bookmark chips: one per signal unless a shown
    /// bookmark is within that bookmark's station-matcher tolerance; named by its frequency, magenta (faded while it is
    /// not heard), priority 2 (1 while faded), with the guess and width as the hint. Empty with <c>showOnWaterfall</c> off.
    /// Also hands the bookmark chips' frequencies to the click snapping.
    /// </summary>
    public IReadOnlyList<WaterfallBookmark> Chips(IReadOnlyList<WaterfallBookmark> shownBookmarks)
    {
        ArgumentNullException.ThrowIfNull(shownBookmarks);
        bookmarkHz = [.. shownBookmarks.Where(b => double.IsFinite(b.FrequencyHz)).Select(b => b.FrequencyHz).Order()];
        RebuildSnap();
        if (!store.Current.SignalsShowOnWaterfall || current.Count == 0)
        {
            return [];
        }

        (double Hz, double Tolerance)[] shown = ShownTolerances(shownBookmarks);
        var chips = new List<WaterfallBookmark>(current.Count);
        foreach (DetectedSignal s in current)
        {
            if (IsBookmarked(shown, s.Hz))
            {
                continue;
            }

            string width = SignalText.Width(s.BandwidthHz);
            string? guess = GuessOf(s);
            string hint = guess is null
                ? Fill(Help.Text(HelpKeys.SignalsChipHintPlain), ("width", width))
                : Fill(Help.Text(HelpKeys.SignalsChipHint), ("guess", guess), ("width", width));
            chips.Add(new WaterfallBookmark(FrequencyText.Short(s.Hz), s.Hz, s.Active ? ActiveChipColor : InactiveChipColor, s.Active ? 2 : 1, hint));
        }

        return chips;
    }

    /// <summary>The palette's four items (P16): Find signals or Stop finding signals, Next signal, Previous signal.</summary>
    public IEnumerable<PaletteAction> PaletteActions()
    {
        yield return new PaletteAction(Help.Text(IsOn ? HelpKeys.SignalsPaletteOff : HelpKeys.SignalsPaletteOn),
            "signals find scan detect spectrum stations activity stop finder", () => ToggleCommand.ExecuteAsync(null));
        yield return new PaletteAction(Help.Text(HelpKeys.SignalsPaletteNext), "signals next up higher find signal", () => NextCommand.ExecuteAsync(null));
        yield return new PaletteAction(Help.Text(HelpKeys.SignalsPalettePrevious), "signals previous down lower find signal", () => PreviousCommand.ExecuteAsync(null));
    }

    /// <summary>Rebuilds the snap data and the rows' names (after a band plan or bookmark change). UI thread.</summary>
    public void RefreshSnap()
    {
        if (disposed)
        {
            return;
        }

        RebuildItems();
        RebuildSnap();
    }

    public void Dispose()
    {
        if (disposed)
        {
            return;
        }

        disposed = true;
        main.TelemetryUpdated -= OnTelemetry;
        main.PropertyChanged -= OnMainPropertyChanged;
        engine.EventsReceived -= OnEvents;
        Client.Updated -= OnUpdated;
        Client.EnabledChanged -= OnEnabledChanged;
        Settings.Changed -= OnSettingsChanged;
        countTimer?.Dispose();
        Client.Dispose();
        Volatile.Write(ref snap, NoSnap);
    }

    private async Task ToggleAsync()
    {
        EngineResult r = await Client.SetEnabledAsync(!IsOn).ConfigureAwait(true);
        if (!r.Ok)
        {
            main.Status.PostMessage(Help.Text(HelpKeys.SignalsCouldNotTurnOn), StatusPriority.Warning, MessageTime);
        }
    }

    /// <summary>Moves the selected VFO to the signal (never mode or bandwidth) and announces it.</summary>
    private async Task<bool> TuneAsync(DetectedSignal s)
    {
        EngineResult r = await main.TuneAsync(s.Hz).ConfigureAwait(true);
        if (!r.Ok)
        {
            main.Status.PostMessage(Help.Text(HelpKeys.SignalsCouldNotTune) + " " + main.TuneFailureText(r), StatusPriority.Warning, MessageTime);
            return false;
        }

        Announce?.Invoke(Describe(s).Announcement);
        return true;
    }

    /// <summary>Next or Previous: the nearest signal more than 1 kHz above or below the tuned frequency; at the end, an announcement and nothing else.</summary>
    private async Task StepAsync(bool up)
    {
        double tuned = main.TunedHz;
        DetectedSignal? target = null;
        foreach (DetectedSignal s in current)
        {
            if (up ? s.Hz > tuned + NearbyHz && (target is null || s.Hz < target.Hz) : s.Hz < tuned - NearbyHz && (target is null || s.Hz > target.Hz))
            {
                target = s;
            }
        }

        if (target is null)
        {
            Announce?.Invoke(Help.Text(up ? HelpKeys.SignalsNoneAbove : HelpKeys.SignalsNoneBelow));
            return;
        }

        await TuneAsync(target).ConfigureAwait(true);
    }

    private void Bookmark(SignalItemViewModel? item)
    {
        if (item is null)
        {
            return;
        }

        string? key = ModeGuess.Key(item.Hz, item.Signal.BandwidthHz);
        string mode = ModeGuess.ModeOf(key, item.Hz);
        string name = item.Name ?? FrequencyText.Short(item.Hz) + (mode.Length == 0 ? "" : " " + mode);
        main.Bookmarks.RequestAdd(new Waterfall.Bookmark(name, item.Hz, null, mode.Length == 0 ? null : mode, ""));
    }

    private void OnUpdated(SignalSnapshot s)
    {
        if (disposed)
        {
            return;
        }

        current.Clear();
        current.AddRange(s.Signals);
        RebuildItems();
        RebuildSnap();
        UpdateCount();
        main.RefreshWaterfallChips();
    }

    private void OnEnabledChanged(bool on)
    {
        if (!disposed)
        {
            IsOn = on;
        }
    }

    private void OnSettingsChanged()
    {
        RebuildSnap();
        main.RefreshWaterfallChips();
    }

    private void OnTelemetry(SettingId id, JsonElement value)
    {
        if (!disposed && id.Owner == SignalProtocol.Owner)
        {
            Client.OnTelemetry(id.Key, value);
        }
    }

    private void OnEvents(IReadOnlyList<EngineEvent> batch)
    {
        if (disposed)
        {
            return;
        }

        foreach (EngineEvent e in batch)
        {
            if (e.Type is EngineEventType.SourceStopped or EngineEventType.SourceStarted or EngineEventType.ModulesChanged)
            {
                Client.OnEngineEvent(e.Type);
            }
        }
    }

    private void OnMainPropertyChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (!disposed && e.PropertyName == nameof(MainViewModel.TunedHz) && current.Count > 1)
        {
            RebuildItems(); // the order is nearest the tuned frequency first
        }
    }

    /// <summary>Rebuilds <see cref="Items"/> from the last list; nothing changes (no flicker) when every row reads the same.</summary>
    private void RebuildItems()
    {
        double tuned = main.TunedHz;
        var rows = current.OrderBy(s => Math.Abs(s.Hz - tuned)).ThenBy(s => s.Hz).Select(Describe).ToList();
        if (rows.Count == Items.Count && rows.Select((r, i) => r.Signal == Items[i].Signal && r.Text == Items[i].Text && r.Name == Items[i].Name).All(same => same))
        {
            return;
        }

        Items.Clear();
        foreach (SignalItemViewModel r in rows)
        {
            Items.Add(r);
        }

        OnPropertyChanged(nameof(ExplainText));
    }

    private SignalItemViewModel Describe(DetectedSignal s)
    {
        string freq = FrequencyText.Short(s.Hz);
        string strength = Help.Text(SignalProtocol.StrengthOf(s.SnrDb) switch
        {
            SignalStrength.Strong => HelpKeys.SignalsStrengthStrong,
            SignalStrength.Medium => HelpKeys.SignalsStrengthMedium,
            _ => HelpKeys.SignalsStrengthWeak,
        });
        string width = SignalText.Width(s.BandwidthHz);
        string? guess = GuessOf(s);
        string? name = main.MatchStation(s.Hz)?.Bookmark.Name is { Length: > 0 } b ? b : BandNameAt(s.Hz);
        string text = Tidy(Fill(Help.Text(HelpKeys.SignalsRow), ("freq", freq), ("strength", strength), ("width", width), ("guess", guess ?? "")));
        string announcement = Tidy(name is null
            ? Fill(Help.Text(HelpKeys.SignalsAnnounce), ("freq", freq), ("strength", strength), ("width", width), ("guess", guess ?? ""))
            : Fill(Help.Text(HelpKeys.SignalsAnnounceNamed), ("freq", freq), ("strength", strength), ("width", width), ("guess", guess ?? ""), ("name", name)));
        return new SignalItemViewModel(s, freq, strength, width, guess, name, text, announcement);
    }

    private string? GuessOf(DetectedSignal s) => ModeGuess.Key(s.Hz, s.BandwidthHz) is { } key ? Help.Text(key) : null;

    private string? BandNameAt(double hz)
    {
        Band? best = null;
        foreach (Band b in main.CurrentBands())
        {
            if (hz >= b.StartHz && hz <= b.EndHz && (best is null || b.EndHz - b.StartHz < best.EndHz - best.StartHz))
            {
                best = b;
            }
        }

        return string.IsNullOrWhiteSpace(best?.Name) ? null : best!.Name;
    }

    /// <summary>The count text, at most once every <see cref="CountInterval"/>; a change inside the interval shows when it ends.</summary>
    private void UpdateCount()
    {
        DateTimeOffset now = time.GetUtcNow();
        TimeSpan wait = CountInterval - (now - countAt);
        if (current.Count == shownCount && countTimer is null)
        {
            return;
        }

        if (wait > TimeSpan.Zero && shownCount >= 0)
        {
            countTimer ??= time.CreateTimer(_ => ui.Post(() =>
            {
                countTimer?.Dispose();
                countTimer = null;
                if (!disposed)
                {
                    ShowCount();
                }
            }), null, wait, Timeout.InfiniteTimeSpan);
            return;
        }

        ShowCount();
    }

    private void ShowCount()
    {
        shownCount = current.Count;
        countAt = time.GetUtcNow();
        CountText = shownCount == 0 ? "" : shownCount == 1 ? Help.Text(HelpKeys.SignalsCountOne)
            : Fill(Help.Text(HelpKeys.SignalsCount), ("n", shownCount.ToString(CultureInfo.InvariantCulture)));
    }

    /// <summary>Builds the render thread's snapshot: one immutable object, swapped in one write.</summary>
    private void RebuildSnap()
    {
        if (disposed)
        {
            return;
        }

        IReadOnlyList<Band> bands = main.CurrentBands();
        if (!ReferenceEquals(bands, centresFrom))
        {
            centresFrom = bands;
            bandCentres = [.. bands.Select(b => (b.StartHz + b.EndHz) / 2).Where(double.IsFinite).Order()];
        }

        var signals = current.Select(s => new SnapEntry(s.Hz, Math.Max(s.BandwidthHz / 2, MinSnapWindowHz))).ToArray();
        Volatile.Write(ref snap, new SnapState(store.Current.SignalsSnapClicks, signals, [.. signals.Select(s => s.Hz).Order()], bookmarkHz)
        {
            BandCentres = bandCentres,
        });
    }

    private (double Hz, double Tolerance)[] ShownTolerances(IReadOnlyList<WaterfallBookmark> shownBookmarks)
    {
        if (shownBookmarks.Count == 0)
        {
            return [];
        }

        var byKey = new Dictionary<(string, double), Waterfall.Bookmark>();
        foreach (Waterfall.Bookmark b in main.Bookmarks.All)
        {
            byKey.TryAdd((b.Name, b.FrequencyHz), b);
        }

        string? mode = main.SelectedRadioMode();
        return [.. shownBookmarks.Where(b => double.IsFinite(b.FrequencyHz)).Select(b =>
        {
            Waterfall.Bookmark known = byKey.TryGetValue((b.Name, b.FrequencyHz), out Waterfall.Bookmark? f) ? f : new Waterfall.Bookmark(b.Name, b.FrequencyHz, null, null, "");
            return (b.FrequencyHz, Math.Max(StationMatcher.ToleranceHz(known, mode), 1));
        }).OrderBy(t => t.FrequencyHz)];
    }

    private static bool IsBookmarked((double Hz, double Tolerance)[] shown, double hz)
    {
        foreach ((double bHz, double tol) in shown)
        {
            if (Math.Abs(bHz - hz) <= tol)
            {
                return true;
            }

            if (bHz > hz + StationMatcher.MaxToleranceHz)
            {
                break;
            }
        }

        return false;
    }

    private static bool NearAny(double[] sorted, double hz)
    {
        int lo = 0, hi = sorted.Length;
        while (lo < hi)
        {
            int mid = (lo + hi) >>> 1;
            if (sorted[mid] < hz - ChipClickHz)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }

        return lo < sorted.Length && sorted[lo] <= hz + ChipClickHz;
    }

    /// <summary>Substitutes <c>{name}</c> tokens in one pass (a value that holds a token is not substituted again); an unknown token stays.</summary>
    internal static string Fill(string template, params (string Name, string Value)[] args)
    {
        var sb = new StringBuilder(template.Length + 32);
        int i = 0;
        while (i < template.Length)
        {
            int open = template.IndexOf('{', i);
            int close = open < 0 ? -1 : template.IndexOf('}', open + 1);
            if (open < 0 || close < 0)
            {
                sb.Append(template, i, template.Length - i);
                break;
            }

            sb.Append(template, i, open - i);
            string token = template.Substring(open + 1, close - open - 1);
            string? value = null;
            foreach ((string n, string v) in args)
            {
                if (n == token)
                {
                    value = v;
                    break;
                }
            }

            sb.Append(value ?? template.Substring(open, close - open + 1));
            i = close + 1;
        }

        return sb.ToString();
    }

    /// <summary>Drops the separator an empty guess leaves at the end ("100.2 MHz · strong · about 175 kHz wide · ").</summary>
    private static string Tidy(string s) => s.TrimEnd().TrimEnd('·', ',').TrimEnd();

    private sealed record SnapEntry(double Hz, double Window);

    private sealed record SnapState(bool Enabled, SnapEntry[] Signals, double[] SignalHz, double[] BookmarkHz)
    {
        public double[] BandCentres { get; init; } = [];
    }
}

/// <summary>Number words of the signal list.</summary>
internal static class SignalText
{
    /// <summary>A width as people say it: <c>300 Hz</c>, <c>2.7 kHz</c>, <c>175 kHz</c>, <c>1.2 MHz</c> (invariant digits).</summary>
    public static string Width(double hz)
    {
        if (!double.IsFinite(hz) || hz < 0)
        {
            return "0 Hz";
        }

        if (hz < 1_000)
        {
            return Math.Round(hz).ToString("0", CultureInfo.InvariantCulture) + " Hz";
        }

        if (hz < 1_000_000)
        {
            double k = hz / 1_000;
            return (k < 100 ? Math.Round(k, 1) : Math.Round(k)).ToString("0.#", CultureInfo.InvariantCulture) + " kHz";
        }

        return Math.Round(hz / 1_000_000, 1).ToString("0.#", CultureInfo.InvariantCulture) + " MHz";
    }
}
