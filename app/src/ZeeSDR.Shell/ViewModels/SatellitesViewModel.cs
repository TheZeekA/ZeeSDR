// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.ObjectModel;
using System.Globalization;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using ZeeSDR.Shell.Decoders;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Satellites;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Text;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>Where the satellite data files are: the bundled folder (<c>&lt;exe&gt;\satellites</c>) and the user's cache file.</summary>
public sealed record SatellitePaths(string BundledDir, string CacheFile)
{
    public string Snapshot => Path.Combine(BundledDir, "tle-snapshot.txt");
}

/// <summary>One satellite in the list: name, what it sends and the honest "can ZeeSDR decode this?" flag with its reason.</summary>
public sealed class SatelliteRowViewModel
{
    internal SatelliteRowViewModel(SatelliteInfo info, string name, string flag, IReadOnlyList<string> downlinkLines)
    {
        Info = info;
        Name = name;
        Flag = flag;
        DownlinkLines = downlinkLines;
    }

    public SatelliteInfo Info { get; }

    public string Name { get; }

    /// <summary>"Pictures (experimental)", "Decoder", "Listen only" or "Can't decode".</summary>
    public string Flag { get; }

    /// <summary>The plain reason for the flag (shown on hover and in the list).</summary>
    public string Why => Info.Why;

    public IReadOnlyList<string> DownlinkLines { get; }

    /// <summary>One sentence for a screen reader.</summary>
    public string Description => $"{Name}. {Flag}. {Why}";
}

/// <summary>One upcoming pass: times, highest point, countdown, chips. The countdown changes once a second while the section is shown.</summary>
public sealed class PassRowViewModel : ObservableObject
{
    private string countdown = "";
    private bool inProgress;

    internal PassRowViewModel(SatellitePass pass, SatelliteInfo? satellite, string name, string times, string maxElevation, string duration,
        IReadOnlyList<string> chips, bool daylight)
    {
        Pass = pass;
        Satellite = satellite;
        Name = name;
        Times = times;
        MaxElevationText = maxElevation;
        DurationText = duration;
        Chips = chips;
        IsDaylight = daylight;
    }

    public SatellitePass Pass { get; }

    public SatelliteInfo? Satellite { get; }

    public string Name { get; }

    public string Times { get; internal set; }

    public string MaxElevationText { get; }

    public string DurationText { get; }

    /// <summary>"Low pass: may be weak", "Good pass" and "Daylight" (for a weather-picture satellite), in that order of meaning.</summary>
    public IReadOnlyList<string> Chips { get; }

    public bool IsDaylight { get; }

    public bool IsLow => Pass.MaxElevation < SatellitesViewModel.LowPassDegrees;

    public bool IsGood => Pass.MaxElevation >= SatellitesViewModel.GoodPassDegrees;

    /// <summary>"Rises in 4 min", "Overhead now: ends in 6 min" or "Ended".</summary>
    public string Countdown
    {
        get => countdown;
        internal set
        {
            if (SetProperty(ref countdown, value))
            {
                OnPropertyChanged(nameof(Summary));
            }
        }
    }

    public bool InProgress
    {
        get => inProgress;
        internal set => SetProperty(ref inProgress, value);
    }

    /// <summary>One sentence for a screen reader: name, times, highest point, countdown and the chips.</summary>
    public string Summary => string.Join(". ", new[] { Name, Times, MaxElevationText, Countdown }.Concat(Chips).Where(s => s.Length > 0));
}

/// <summary>A city in the location picker.</summary>
public sealed record CityChoice(City City, string Label);

/// <summary>
/// The Satellites section (Phase 4c Task 7): the location, the data banner with the opt-in update, the satellite list with honest
/// decode flags, and the next passes with a countdown. Nothing runs while the section is hidden (no timer, no engine call), and
/// nothing touches the network except the confirmed update button. UI thread only.
/// </summary>
public sealed class SatellitesViewModel : ObservableObject, IDisposable
{
    /// <summary>Below this height a pass gets the "Low pass: may be weak" chip (D6).</summary>
    public const double LowPassDegrees = 15;

    /// <summary>At or above this height a pass gets the "Good pass" chip (D6).</summary>
    public const double GoodPassDegrees = 30;

    private static readonly TimeSpan CountdownTick = TimeSpan.FromSeconds(1);
    private static readonly TimeSpan RecomputeEvery = TimeSpan.FromMinutes(1);

    private readonly ISatellitePredictor predictor;
    private readonly AppSatellitesBackend settings;
    private readonly AppSettingsStore store;
    private readonly TleUpdater updater;
    private readonly SatelliteCatalog catalog;
    private readonly CityCatalog cities;
    private readonly SatellitePaths paths;
    private readonly IUiDispatcher ui;
    private readonly TimeProvider time;
    private readonly Action<string> log;
    private readonly HelpPack? helpOverride;
    private TleData data = TleData.Empty;
    private bool dataLoaded;
    private bool ready;
    private bool trialRan;
    private bool visible;
    private bool disposed;
    private bool updating;
    private bool computing;
    private CancellationTokenSource? updateCts;
    private ITimer? timer;
    private int generation;
    private DateTimeOffset lastCompute;
    private string latitudeText = "";
    private string longitudeText = "";
    private string? locationError;
    private string emptyText = "";
    private string dataBanner = "";
    private string notice = "";
    private string updateStatus = "";
    private PassRowViewModel? selected;

    public SatellitesViewModel(ISatellitePredictor predictor, AppSatellitesBackend settings, AppSettingsStore store, TleUpdater updater, SatelliteCatalog catalog,
        CityCatalog cities, SatellitePaths paths, IUiDispatcher ui, TimeProvider time, Action<string>? log = null, HelpPack? help = null)
    {
        this.predictor = predictor ?? throw new ArgumentNullException(nameof(predictor));
        this.settings = settings ?? throw new ArgumentNullException(nameof(settings));
        this.store = store ?? throw new ArgumentNullException(nameof(store));
        this.updater = updater ?? throw new ArgumentNullException(nameof(updater));
        this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
        this.cities = cities ?? throw new ArgumentNullException(nameof(cities));
        this.paths = paths ?? throw new ArgumentNullException(nameof(paths));
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        this.log = log ?? (_ => { });
        helpOverride = help;
        Sky = new SkyTrackViewModel(predictor, Text, d => ClockText(d, time.GetUtcNow()), time);
        SelectedPassChanged += p => _ = Sky.LoadAsync(p);
        updater.TrialLoad ??= TrialAsync;
        settings.Changed += OnSettingsChanged;
        SetLocationCommand = new RelayCommand(SetLocationFromText);
        ClearLocationCommand = new RelayCommand(settings.ClearLocation);
        UpdateCommand = new AsyncRelayCommand(UpdateDataAsync, () => !updating && !disposed);
        SelectCityCommand = new RelayCommand<CityChoice>(c =>
        {
            if (c is not null)
            {
                settings.SetLocation(new ObserverLocation(c.City.Lat, c.City.Lon));
            }
        });
        BuildSatelliteRows();
        ReadLocationTexts();
        Cities = BuildCities();
        EmptyText = Text(HelpKeys.SatellitesEmptyNoLocation);
        UpdateBanner();
    }

    private HelpPack Help => helpOverride ?? HelpPack.Current;

    /// <summary>Set by the app: shows the exact network note and answers true for "Update". Null means no dialog is available, so no update runs.</summary>
    public Func<string, Task<bool>>? ConfirmUpdate { get; set; }

    public ObservableCollection<SatelliteRowViewModel> Satellites { get; } = [];

    public ObservableCollection<PassRowViewModel> Passes { get; } = [];

    /// <summary>The sky view of the selected pass (Phase 4c Task 8).</summary>
    public SkyTrackViewModel Sky { get; }

    /// <summary>The nearest cities (nearest first) once a location is typed, else the whole list, New Zealand first.</summary>
    public IReadOnlyList<CityChoice> Cities { get; private set; } = [];

    public IRelayCommand SetLocationCommand { get; }

    public IRelayCommand ClearLocationCommand { get; }

    public IRelayCommand<CityChoice> SelectCityCommand { get; }

    public IAsyncRelayCommand UpdateCommand { get; }

    public string Title => Text(HelpKeys.SatellitesTitle);

    public string Intro => Text(HelpKeys.SatellitesIntro);

    /// <summary>What AOS, LOS, TLE and Doppler mean (plain words, where they first appear).</summary>
    public string Glossary => Text(HelpKeys.SatellitesGlossary);

    public string Privacy => Text(HelpKeys.SatellitesLocationPrivacy);

    /// <summary>The weather-picture satellites that NOAA has switched off, so the user is not left wondering.</summary>
    public string RetiredNote => catalog.Retired.Count == 0 ? "" : catalog.Retired[0].Why;

    public string LatitudeText
    {
        get => latitudeText;
        set => SetProperty(ref latitudeText, value ?? "");
    }

    public string LongitudeText
    {
        get => longitudeText;
        set => SetProperty(ref longitudeText, value ?? "");
    }

    /// <summary>The sentence for a typed location that was refused, or null.</summary>
    public string? LocationError
    {
        get => locationError;
        private set => SetProperty(ref locationError, value);
    }

    public bool HasLocation => settings.Location.HasValue;

    /// <summary>The friendly sentence shown instead of an empty list (no location, no passes, no data), or "".</summary>
    public string EmptyText
    {
        get => emptyText;
        private set
        {
            if (SetProperty(ref emptyText, value))
            {
                OnPropertyChanged(nameof(HasEmptyText));
            }
        }
    }

    public bool HasEmptyText => emptyText.Length > 0;

    /// <summary>"Satellite data from 20 Nov 2026 (2 days old)".</summary>
    public string DataBanner
    {
        get => dataBanner;
        private set => SetProperty(ref dataBanner, value);
    }

    /// <summary>The notice or warning for old data and the clock warning, joined; "" when there is none.</summary>
    public string Notice
    {
        get => notice;
        private set
        {
            if (SetProperty(ref notice, value))
            {
                OnPropertyChanged(nameof(HasNotice));
            }
        }
    }

    public bool HasNotice => notice.Length > 0;

    public StalenessInfo Staleness { get; private set; } = new(StalenessLevel.VeryOld, int.MaxValue, false, null);

    /// <summary>The result of the last update, in one plain sentence.</summary>
    public string UpdateStatus
    {
        get => updateStatus;
        private set => SetProperty(ref updateStatus, value);
    }

    public bool IsUpdating
    {
        get => updating;
        private set
        {
            if (SetProperty(ref updating, value))
            {
                UpdateCommand.NotifyCanExecuteChanged();
            }
        }
    }

    public string UpdateButtonText => Text(updating ? HelpKeys.SatellitesUpdating : HelpKeys.SatellitesUpdateButton);

    public PassRowViewModel? SelectedPass
    {
        get => selected;
        set
        {
            if (SetProperty(ref selected, value))
            {
                SelectedPassChanged?.Invoke(value);
            }
        }
    }

    /// <summary>Raised when the selected pass changes (the sky view loads its track).</summary>
    public event Action<PassRowViewModel?>? SelectedPassChanged;

    /// <summary>"Tune and start" and Doppler following for the selected pass (Task 9). Null until the app gives the section a radio.</summary>
    public PassActions? Actions { get; private set; }

    /// <summary>Gives the section the radio it can tune. Creates the Doppler follower (idle until a pass is started).</summary>
    public void AttachRadio(ISatelliteRadio radio)
    {
        ArgumentNullException.ThrowIfNull(radio);
        if (Actions is not null || disposed)
        {
            return;
        }

        var follower = new DopplerFollower(predictor, radio, time, Text, log);
        Actions = new PassActions(radio, follower, catalog, time, ui, Text);
        SelectedPassChanged += Actions.SetPass;
        Actions.SetPass(selected);
        OnPropertyChanged(nameof(Actions));
    }

    /// <summary>True while the one-second countdown timer exists. It exists only while the section is shown and has passes.</summary>
    public bool TimerActive => timer is not null;

    public bool IsSectionVisible => visible;

    /// <summary>The orbit data in use (for tests and the sky view).</summary>
    public TleData Data => data;

    /// <summary>The text for a help key.</summary>
    public string Text(string key) => Help.Text(key);

    /// <summary>"Pictures (experimental)", "Decoder", "Listen only" or "Can't decode".</summary>
    public string FlagText(DecodeKind kind, string? decoderModule = null)
    {
        bool experimental = kind == DecodeKind.Pictures && decoderModule is not null && DecoderCatalog.ByModule(decoderModule)?.Experimental == true;
        return Text(kind switch
        {
            DecodeKind.Pictures => experimental ? HelpKeys.SatellitesFlagPicturesExperimental : HelpKeys.SatellitesFlagPictures,
            DecodeKind.Decoder => HelpKeys.SatellitesFlagDecoder,
            DecodeKind.Listen => HelpKeys.SatellitesFlagListen,
            _ => HelpKeys.SatellitesFlagNone,
        });
    }

    /// <summary>
    /// The section was expanded or collapsed. Shown: the data is read, the passes are worked out and the countdown starts.
    /// Hidden: the timer is disposed and nothing more runs.
    /// </summary>
    public void SetSectionVisible(bool isVisible)
    {
        if (disposed || visible == isVisible)
        {
            return;
        }

        visible = isVisible;
        OnPropertyChanged(nameof(IsSectionVisible));
        if (isVisible)
        {
            _ = RefreshAsync();
        }
        else
        {
            StopTimer();
        }
    }

    /// <summary>Works out the passes again (after a location, data or window change, or once a minute while shown).</summary>
    public async Task RefreshAsync()
    {
        if (disposed || !visible)
        {
            return;
        }

        int gen = ++generation;
        if (!dataLoaded)
        {
            await LoadDataAsync().ConfigureAwait(true);
            if (disposed || gen != generation)
            {
                return;
            }
        }

        UpdateBanner();
        if (settings.Location is not { } location)
        {
            SetPasses([], Text(HelpKeys.SatellitesEmptyNoLocation));
            StopTimer();
            return;
        }

        if (data.Records.Count == 0)
        {
            SetPasses([], Text(HelpKeys.SatellitesNoData));
            StopTimer();
            return;
        }

        computing = true;
        try
        {
            DateTimeOffset now = time.GetUtcNow();
            EngineResult readyResult = ready ? EngineResult.Success : await predictor.EnsureReadyAsync().ConfigureAwait(true);
            if (disposed || gen != generation)
            {
                return;
            }

            if (!readyResult.Ok)
            {
                SetPasses([], Text(HelpKeys.SatellitesUnavailable));
                StopTimer();
                return;
            }

            ready = true;
            EngineResult obs = await predictor.SetObserverAsync(location).ConfigureAwait(true);
            if (disposed || gen != generation)
            {
                return;
            }

            if (!obs.Ok)
            {
                SetPasses([], TextTemplate.Fill(Text(HelpKeys.SatellitesEngineProblem), ("reason", obs.Message)));
                StopTimer();
                return;
            }

            AppSettings s = store.Current;
            int[] ids = data.Records.Select(r => r.Norad).Where(id => catalog.Get(id) is not null).Distinct().Take(32).ToArray();
            EngineResult<PassList> result = await predictor.PassesAsync(ids, now.UtcDateTime, s.SatellitePassHours, s.SatelliteMinElevation).ConfigureAwait(true);
            if (disposed || gen != generation)
            {
                return;
            }

            if (!result.Ok || result.Value is null)
            {
                SetPasses([], TextTemplate.Fill(Text(HelpKeys.SatellitesEngineProblem), ("reason", result.Message)));
                StopTimer();
                return;
            }

            var rows = new List<PassRowViewModel>();
            foreach (SatellitePass pass in result.Value.Passes.OrderBy(p => p.AosUtc))
            {
                SatelliteInfo? info = catalog.Get(pass.Norad);
                if (info is null)
                {
                    continue;
                }

                bool daylight = pass.Daylight;
                if (info.Decode == DecodeKind.Pictures && !daylight)
                {
                    EngineResult<LookResult> look = await predictor.LookAsync(pass.Norad, pass.TcaUtc, 0).ConfigureAwait(true);
                    if (disposed || gen != generation)
                    {
                        return;
                    }

                    daylight = look.Ok && look.Value is { Sunlit: true };
                }

                rows.Add(MakeRow(pass, info, daylight, now));
            }

            lastCompute = now;
            string empty = rows.Count == 0
                ? TextTemplate.Fill(Text(HelpKeys.SatellitesEmptyNoPasses), ("hours", s.SatellitePassHours.ToString(UiFormat.Culture)), ("el", s.SatelliteMinElevation.ToString(UiFormat.Culture)))
                : "";
            if (result.Value.Note is { Length: > 0 } engineNote)
            {
                // The module's own plain sentence ("orbit data too old", "Stopped early"): shown with the list, never hidden.
                empty = empty.Length == 0 ? engineNote : empty + " " + engineNote;
            }

            SetPasses(rows, empty);
            if (rows.Count > 0)
            {
                StartTimer();
            }
            else
            {
                StopTimer();
            }
        }
        finally
        {
            computing = false;
        }
    }

    /// <summary>Counts down once: refreshes each row's text and drops passes that have ended. Called by the timer; public for tests.</summary>
    public void Tick()
    {
        if (disposed || !visible)
        {
            return;
        }

        DateTimeOffset now = time.GetUtcNow();
        bool ended = false;
        Sky.Tick();
        foreach (PassRowViewModel row in Passes.ToList())
        {
            if (now.UtcDateTime >= row.Pass.LosUtc)
            {
                Passes.Remove(row);
                if (ReferenceEquals(row, selected))
                {
                    SelectedPass = null;
                }

                ended = true;
                continue;
            }

            UpdateCountdown(row, now);
        }

        if (Passes.Count == 0)
        {
            StopTimer();
        }

        if (!computing && (ended || now - lastCompute >= RecomputeEvery))
        {
            _ = RefreshAsync();
        }
    }

    public void Dispose()
    {
        if (disposed)
        {
            return;
        }

        disposed = true;
        Actions?.Dispose(); // stops a Doppler session
        updateCts?.Cancel(); // an update in flight stops (the request is aborted, nothing is saved)
        settings.Changed -= OnSettingsChanged;
        StopTimer();
    }

    /// <summary>Reads the bundled snapshot and the cache (off the UI thread) and hands the newest records to the engine.</summary>
    internal async Task LoadDataAsync()
    {
        TleData loaded = await Task.Run(() => TleSnapshot.Load(paths.Snapshot, paths.CacheFile, log, time)).ConfigureAwait(true);
        if (disposed)
        {
            return;
        }

        data = loaded;
        dataLoaded = true;
        UpdateBanner();
        if (loaded.Records.Count == 0)
        {
            return;
        }

        if (!ready)
        {
            EngineResult r = await predictor.EnsureReadyAsync().ConfigureAwait(true);
            ready = r.Ok;
            if (!r.Ok)
            {
                return;
            }
        }

        EngineResult<LoadSummary> load = await predictor.LoadAsync(loaded.Text).ConfigureAwait(true);
        if (!load.Ok)
        {
            log("The satellite predictor did not accept the orbit data.");
        }
    }

    private async Task<bool> TrialAsync(string text, CancellationToken ct)
    {
        EngineResult r = await predictor.EnsureReadyAsync().ConfigureAwait(false);
        if (!r.Ok)
        {
            return true; // no predictor in this engine: the shell's own checks stand
        }

        trialRan = true;
        EngineResult<LoadSummary> load = await predictor.LoadAsync(text).ConfigureAwait(false);
        return load.Ok && load.Value is { Accepted: > 0 };
    }

    private async Task UpdateDataAsync()
    {
        if (updating || disposed || ConfirmUpdate is not { } confirm)
        {
            return;
        }

        updateCts = new CancellationTokenSource();
        IsUpdating = true;
        OnPropertyChanged(nameof(UpdateButtonText));
        UpdateStatus = "";
        trialRan = false;
        try
        {
            UpdateResult result = await updater.UpdateWithConfirmationAsync(confirm, Help, updateCts.Token).ConfigureAwait(true);
            if (disposed)
            {
                return;
            }

            UpdateStatus = UpdateText.Describe(result, Help, DataDateText());
            if (result.Outcome == UpdateOutcome.Updated || trialRan)
            {
                await LoadDataAsync().ConfigureAwait(true); // also puts the engine's set back after a refused trial
                if (!disposed && result.Outcome == UpdateOutcome.Updated)
                {
                    UpdateStatus = UpdateText.Describe(result, Help, DataDateText());
                    await RefreshAsync().ConfigureAwait(true);
                }
            }
        }
        finally
        {
            IsUpdating = false;
            OnPropertyChanged(nameof(UpdateButtonText));
        }
    }

    private string? DataDateText() =>
        data.NewestEpochUtc is { } d ? d.ToString("d MMM yyyy", UiFormat.Culture) : null;

    private void UpdateBanner()
    {
        Staleness = Assess();
        DataBanner = ZeeSDR.Shell.Satellites.Staleness.Banner(Staleness, Help, UiFormat.Culture);
        string[] parts = [ZeeSDR.Shell.Satellites.Staleness.Notice(Staleness, Help) ?? "", ZeeSDR.Shell.Satellites.Staleness.ClockWarning(Staleness, Help) ?? ""];
        Notice = string.Join(" ", parts.Where(p => p.Length > 0));
    }

    private StalenessInfo Assess() => ZeeSDR.Shell.Satellites.Staleness.Assess(data.NewestEpochUtc, data.SnapshotDateUtc, time.GetUtcNow());

    private void OnSettingsChanged()
    {
        if (disposed)
        {
            return;
        }

        ReadLocationTexts();
        Cities = BuildCities();
        OnPropertyChanged(nameof(Cities));
        OnPropertyChanged(nameof(HasLocation));
        LocationError = null;
        _ = RefreshAsync();
    }

    private void ReadLocationTexts()
    {
        AppSettings s = store.Current;
        LatitudeText = s.SatelliteLatitude is { } la ? ObserverLocation.Text(la) : "";
        LongitudeText = s.SatelliteLongitude is { } lo ? ObserverLocation.Text(lo) : "";
    }

    private void SetLocationFromText()
    {
        if (!ObserverLocation.TryParse(LatitudeText, LongitudeText, out ObserverLocation location, out LocationProblem problem))
        {
            LocationError = ObserverLocation.Sentence(problem, Help);
            return;
        }

        LocationError = null;
        settings.SetLocation(location);
    }

    private List<CityChoice> BuildCities()
    {
        IEnumerable<City> list = cities.All;
        if (ObserverLocation.TryParse(latitudeText, longitudeText, out ObserverLocation here, out _))
        {
            list = cities.Nearest(here.Lat, here.Lon, 12);
        }

        return list.Select(c => new CityChoice(c, TextTemplate.Fill(Text(HelpKeys.SatellitesCityLabel), ("name", c.Name), ("region", c.Region)))).ToList();
    }

    private void BuildSatelliteRows()
    {
        Satellites.Clear();
        foreach (SatelliteInfo info in catalog.Active)
        {
            var lines = new List<string>();
            foreach (SatelliteDownlink d in info.Downlinks)
            {
                lines.Add(TextTemplate.Fill(Text(HelpKeys.SatellitesDownlinkLine), ("label", d.Label), ("freq", UiNumber.Format(d.Hz / 1e6, 3, UiFormat.Culture)), ("flag", FlagText(d.Decode, d.Decoder))));
            }

            string name = info.Aka.Length > 0 && info.Name != info.Aka ? $"{info.Name} ({info.Aka})" : info.Name;
            Satellites.Add(new SatelliteRowViewModel(info, name, FlagText(info.Decode, info.Decoder), lines));
        }
    }

    private void SetPasses(List<PassRowViewModel> rows, string empty)
    {
        PassRowViewModel? keep = selected is null ? null : rows.FirstOrDefault(r => r.Pass.Norad == selected.Pass.Norad && r.Pass.AosUtc == selected.Pass.AosUtc);
        Passes.Clear();
        foreach (PassRowViewModel r in rows)
        {
            Passes.Add(r);
        }

        EmptyText = empty;
        if (!ReferenceEquals(keep, selected))
        {
            SelectedPass = keep;
        }
    }

    private PassRowViewModel MakeRow(SatellitePass pass, SatelliteInfo info, bool daylight, DateTimeOffset now)
    {
        var chips = new List<string>();
        if (pass.MaxElevation < LowPassDegrees)
        {
            chips.Add(Text(HelpKeys.SatellitesChipLow));
        }
        else if (pass.MaxElevation >= GoodPassDegrees)
        {
            chips.Add(Text(HelpKeys.SatellitesChipGood));
        }

        if (daylight)
        {
            chips.Add(Text(HelpKeys.SatellitesChipDaylight));
        }

        string name = info.Name;
        string maxEl = TextTemplate.Fill(Text(HelpKeys.SatellitesPassMaxEl), ("el", UiNumber.Format(pass.MaxElevation, 0, UiFormat.Culture)));
        var row = new PassRowViewModel(pass, info, name, "", maxEl, Duration(TimeSpan.FromSeconds(pass.DurationSeconds)), chips, daylight);
        row.Times = PassTimes(pass, now);
        UpdateCountdown(row, now);
        return row;
    }

    private string PassTimes(SatellitePass pass, DateTimeOffset now)
    {
        string los = ClockText(pass.LosUtc, now);
        return pass.InProgress || pass.AosUtc <= now.UtcDateTime
            ? TextTemplate.Fill(Text(HelpKeys.SatellitesPassTimesNow), ("los", los))
            : TextTemplate.Fill(Text(HelpKeys.SatellitesPassTimes), ("aos", ClockText(pass.AosUtc, now)), ("los", los));
    }

    private void UpdateCountdown(PassRowViewModel row, DateTimeOffset now)
    {
        DateTime n = now.UtcDateTime;
        if (n < row.Pass.AosUtc)
        {
            row.InProgress = false;
            row.Countdown = TextTemplate.Fill(Text(HelpKeys.SatellitesPassIn), ("t", Countdown(row.Pass.AosUtc - n)));
        }
        else if (n < row.Pass.LosUtc)
        {
            row.InProgress = true;
            row.Countdown = TextTemplate.Fill(Text(HelpKeys.SatellitesPassNow), ("t", Countdown(row.Pass.LosUtc - n)));
            row.Times = PassTimes(row.Pass, now);
        }
        else
        {
            row.InProgress = false;
            row.Countdown = Text(HelpKeys.SatellitesPassEnded);
        }
    }

    /// <summary>A time of day in local time (or UTC when that setting is on); other days get the weekday too.</summary>
    internal string ClockText(DateTime utc, DateTimeOffset now)
    {
        CultureInfo culture = UiFormat.Culture;
        if (store.Current.SatelliteShowUtc)
        {
            string t = utc.ToString(utc.Date == now.UtcDateTime.Date ? "t" : "ddd t", culture);
            return TextTemplate.Fill(Text(HelpKeys.SatellitesUtcTime), ("time", t));
        }

        DateTimeOffset local = TimeZoneInfo.ConvertTime(new DateTimeOffset(utc, TimeSpan.Zero), time.LocalTimeZone);
        DateTimeOffset localNow = TimeZoneInfo.ConvertTime(now, time.LocalTimeZone);
        return local.ToString(local.Date == localNow.Date ? "t" : "ddd t", culture);
    }

    /// <summary>A countdown: seconds under a minute, then whole minutes (rounded up), then hours and minutes.</summary>
    internal string Countdown(TimeSpan span)
    {
        int total = (int)Math.Max(0, Math.Ceiling(span.TotalSeconds));
        CultureInfo c = UiFormat.Culture;
        if (total < 60)
        {
            return TextTemplate.Fill(Text(HelpKeys.SatellitesDurSeconds), ("s", total.ToString(c)));
        }

        return Duration(TimeSpan.FromMinutes(Math.Ceiling(total / 60.0)));
    }

    /// <summary>A length of time to the minute: "10 min" or "1 h 5 min".</summary>
    internal string Duration(TimeSpan span)
    {
        int minutes = (int)Math.Max(0, Math.Round(span.TotalMinutes, MidpointRounding.AwayFromZero));
        CultureInfo c = UiFormat.Culture;
        return minutes < 60
            ? TextTemplate.Fill(Text(HelpKeys.SatellitesDurMinutes), ("m", minutes.ToString(c)))
            : TextTemplate.Fill(Text(HelpKeys.SatellitesDurHoursMinutes), ("h", (minutes / 60).ToString(c)), ("m", (minutes % 60).ToString(c)));
    }

    private void StartTimer()
    {
        if (timer is not null || disposed || !visible)
        {
            return;
        }

        timer = time.CreateTimer(_ => ui.Post(Tick), null, CountdownTick, CountdownTick);
        OnPropertyChanged(nameof(TimerActive));
    }

    private void StopTimer()
    {
        if (timer is null)
        {
            return;
        }

        timer.Dispose();
        timer = null;
        OnPropertyChanged(nameof(TimerActive));
    }
}
