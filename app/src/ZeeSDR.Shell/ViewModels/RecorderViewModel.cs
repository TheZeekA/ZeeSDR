// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Globalization;
using System.Text.Json;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Recording;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Text;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>Opens what the Recordings list shows: a folder through Explorer, a file with its Windows app. Set by the app.</summary>
public interface IRecordingLauncher
{
    /// <summary>Opens <paramref name="path"/> in Explorer; false when it couldn't.</summary>
    bool OpenFolder(string path);

    /// <summary>Opens <paramref name="path"/> (a <c>.wav</c> the list read itself, in <paramref name="folder"/>) with its Windows app; false when it couldn't.</summary>
    bool OpenFile(string path, string folder);
}

/// <summary>
/// The recorder (P8, Task 11): the toolbar's Record toggle, the status bar's "● Recording 02:13 · 18 MB", the folder,
/// the raw-signal size estimate, why the last recording stopped (a notification with Open folder), the OneDrive warning
/// (once per session, P9) and the Recordings list (newest 20). It reads the engine's <c>Recorder</c> owner: settings
/// <c>mode</c> and <c>folder</c>, readouts <c>recording</c>, <c>elapsedSec</c>, <c>fileBytes</c>, <c>filePath</c>,
/// <c>lastStop</c>, methods <c>setLabel</c> and <c>estimate</c>. Loading it sends nothing. UI thread only (the
/// folder is listed on the thread pool).
/// </summary>
public sealed class RecorderViewModel : ObservableObject, IDisposable
{
    public const string Owner = "Recorder";
    public const string StoppedNotificationId = "recording-stopped";
    public const string OneDriveNotificationId = "recording-onedrive";
    public const int RecentCount = 20;

    private static readonly TimeSpan MessageTime = TimeSpan.FromSeconds(8);

    private readonly IEngineClient engine;
    private readonly SettingsCatalog catalog;
    private readonly MainViewModel main;
    private readonly IUiDispatcher ui;
    private readonly AsyncRelayCommand toggle;
    private bool isRecording;
    private double elapsed;
    private long bytes;
    private string? filePath;
    private string lastStop = "";
    private string? estimateText;
    private bool oneDriveWarned;
    private bool disposed;
    private int recentGeneration;
    private bool starting; // a start is on its way to the engine
    private bool stopAfterStart; // a stop was pressed meanwhile

    public RecorderViewModel(IEngineClient engine, SettingsCatalog catalog, MainViewModel main, IUiDispatcher ui)
    {
        this.engine = engine ?? throw new ArgumentNullException(nameof(engine));
        this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
        this.main = main ?? throw new ArgumentNullException(nameof(main));
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        toggle = new AsyncRelayCommand(ToggleAsync, () => CanToggle, AsyncRelayCommandOptions.AllowConcurrentExecutions);
        OpenFolderCommand = new RelayCommand(() => OpenFolder(Folder));
        PlayCommand = new RelayCommand<RecordingFile>(Play);
        PlayInZeeSdrCommand = new AsyncRelayCommand<RecordingFile>(PlayInZeeSdrAsync, _ => !isRecording);
        main.TelemetryUpdated += OnTelemetry;
        main.PropertyChanged += OnMainChanged;
        catalog.Changed += OnCatalogChanged;
        ReadAll();
    }

    /// <summary>Opens folders and files; null (tests, design time): nothing opens.</summary>
    public IRecordingLauncher? Launcher { get; set; }

    /// <summary>Reads an environment variable (the OneDrive folders); the process environment unless a test replaces it.</summary>
    public Func<string, string?> Environment { get; set; } = System.Environment.GetEnvironmentVariable;

    public HelpPack Help => main.Help;

    /// <summary>True when the engine has a recorder.</summary>
    public bool IsAvailable => catalog.TryGet(new SettingId(Owner, "start"), out _);

    public bool IsRecording
    {
        get => isRecording;
        private set
        {
            if (SetProperty(ref isRecording, value))
            {
                Refresh();
                if (!value)
                {
                    _ = RefreshRecentAsync();
                }
            }
        }
    }

    /// <summary>Record can be pressed: there is a recorder, and the radio runs (or a recording runs, to stop it).</summary>
    public bool CanToggle => IsAvailable && (isRecording || main.RunState == RunState.Running);

    /// <summary>The Record button's tooltip: what pressing it does, or why it can't be pressed.</summary>
    public string ToggleTooltip => isRecording ? Help.Text(HelpKeys.RecorderToggleStop)
        : CanToggle ? Help.Text(HelpKeys.RecorderToggleStart) : Help.Text(HelpKeys.RecorderStoppedSource);

    public IAsyncRelayCommand ToggleCommand => toggle;

    /// <summary>"● Recording 02:13 · 18 MB" while recording, else "".</summary>
    public string StatusText => isRecording ? FormatStatus(elapsed, bytes, Help) : "";

    /// <summary><c>audio</c> or <c>baseband</c>.</summary>
    public string Mode => Str(catalog.ValueOf(new SettingId(Owner, "mode"))) ?? "audio";

    /// <summary>Where recordings go: the folder setting, or the default <c>%USERPROFILE%\ZeeSDR Recordings</c> when it is unset.</summary>
    public string Folder => Str(catalog.ValueOf(new SettingId(Owner, "folder"))) is { Length: > 0 } f ? f : DefaultFolder;

    /// <summary>The default recordings folder: <c>%USERPROFILE%\ZeeSDR Recordings</c> (its name has a space).</summary>
    public static string DefaultFolder =>
        Path.Combine(System.Environment.GetFolderPath(System.Environment.SpecialFolder.UserProfile), "ZeeSDR Recordings");

    /// <summary>"About 35 GB per hour at this sample rate." (from <c>estimate</c>), or null before it is asked.</summary>
    public string? EstimateText
    {
        get => estimateText;
        private set => SetProperty(ref estimateText, value);
    }

    /// <summary>The newest recordings of <see cref="Folder"/> (refreshed when a recording stops and when asked).</summary>
    public ObservableCollection<RecordingFile> Recent { get; } = [];

    public IRelayCommand OpenFolderCommand { get; }

    /// <summary>Plays a file of <see cref="Recent"/> with its Windows app (only files the list read itself).</summary>
    public IRelayCommand<RecordingFile> PlayCommand { get; }

    /// <summary>A raw-signal recording of <see cref="Recent"/> in ZeeSDR: the File source, its float flag from the header (ruling I4) and the path. It does not start.</summary>
    public IAsyncRelayCommand<RecordingFile> PlayInZeeSdrCommand { get; }

    /// <summary>"● Recording 1:02:03 · 2.1 GB" (minutes and seconds under an hour).</summary>
    public static string FormatStatus(double elapsedSec, long fileBytes, HelpPack help)
    {
        ArgumentNullException.ThrowIfNull(help);
        var t = TimeSpan.FromSeconds(double.IsFinite(elapsedSec) && elapsedSec > 0 ? Math.Floor(elapsedSec) : 0);
        string time = t.TotalHours >= 1
            ? string.Create(CultureInfo.InvariantCulture, $"{(int)t.TotalHours}:{t.Minutes:00}:{t.Seconds:00}")
            : string.Create(CultureInfo.InvariantCulture, $"{t.Minutes}:{t.Seconds:00}");
        return help.Text(HelpKeys.RecorderStatus).Replace("{time}", time, StringComparison.Ordinal).Replace("{size}", Size(fileBytes), StringComparison.Ordinal);
    }

    /// <summary>A size in decimal units: "512 KB", "1.2 MB", "18 MB", "2.1 GB" (one decimal under 10).</summary>
    public static string Size(double bytes)
    {
        (double v, string unit) = bytes >= 1e9 ? (bytes / 1e9, "GB") : bytes >= 1e6 ? (bytes / 1e6, "MB") : (Math.Max(0, bytes) / 1e3, "KB");
        string n = v < 10 && unit != "KB" ? v.ToString("0.0", CultureInfo.InvariantCulture).Replace('.', UiFormat.DecimalSeparator) : Math.Round(v).ToString("0", CultureInfo.InvariantCulture);
        return n + " " + unit;
    }

    /// <summary>Raised once each time <see cref="Recent"/> has been refilled (the view rebuilds its rows once).</summary>
    public event Action? RecentRefreshed;

    /// <summary>
    /// Lists <see cref="Folder"/> on the thread pool into <see cref="Recent"/>. Only the newest refresh lands, and only
    /// while its folder is still the current one (review M3).
    /// </summary>
    public async Task RefreshRecentAsync()
    {
        int generation = ++recentGeneration;
        string folder = Folder;
        IReadOnlyList<RecordingFile> list = await Task.Run(() => RecordingsCatalog.List(folder, RecentCount, s => main.Log?.Invoke(s))).ConfigureAwait(true);
        if (disposed || generation != recentGeneration || !string.Equals(folder, Folder, StringComparison.OrdinalIgnoreCase))
        {
            return;
        }

        Recent.Clear();
        foreach (RecordingFile f in list)
        {
            Recent.Add(f);
        }

        RecentRefreshed?.Invoke();
    }

    /// <summary>Asks the recorder how much a recording takes at the current mode and rate.</summary>
    public async Task RefreshEstimateAsync()
    {
        if (!IsAvailable)
        {
            return;
        }

        EngineResult<string> r = await engine.CallAsync(Owner, "estimate", "{}").ConfigureAwait(true);
        if (disposed || !r.Ok)
        {
            return;
        }

        try
        {
            using JsonDocument doc = JsonDocument.Parse(r.Value ?? "");
            if (doc.RootElement.ValueKind == JsonValueKind.Object && doc.RootElement.TryGetProperty("bytesPerSecond", out JsonElement b)
                && b.ValueKind == JsonValueKind.Number && b.TryGetDouble(out double bps) && bps > 0)
            {
                EstimateText = Help.Text(HelpKeys.RecorderEstimate).Replace("{size}", Size(bps * 3600), StringComparison.Ordinal);
            }
        }
        catch (JsonException e)
        {
            main.Log?.Invoke("recorder: the estimate was not readable: " + e.Message); // review M4
        }
    }

    public void Dispose()
    {
        if (disposed)
        {
            return;
        }

        disposed = true;
        main.TelemetryUpdated -= OnTelemetry;
        main.PropertyChanged -= OnMainChanged;
        catalog.Changed -= OnCatalogChanged;
    }

    private static string? Str(JsonElement v) => v.ValueKind == JsonValueKind.String ? v.GetString() : null;

    /// <summary>
    /// Start, or stop. A press while a start is still on its way (the status bar's stop, a second Ctrl+R) stops the
    /// recording as soon as the start has gone through, instead of being lost or starting a second time.
    /// </summary>
    private async Task ToggleAsync()
    {
        if (starting)
        {
            stopAfterStart = true;
            return;
        }

        if (isRecording)
        {
            Report(await engine.InvokeActionAsync(Owner, "stop").ConfigureAwait(true));
            return;
        }

        starting = true;
        stopAfterStart = false;
        try
        {
            await StartAsync().ConfigureAwait(true);
        }
        finally
        {
            starting = false;
        }

        if (stopAfterStart && !disposed)
        {
            stopAfterStart = false;
            Report(await engine.InvokeActionAsync(Owner, "stop").ConfigureAwait(true));
        }
    }

    private async Task StartAsync()
    {

        if (Mode == "baseband" && !oneDriveWarned && OneDrive.Contains(Folder, Environment))
        {
            oneDriveWarned = true; // P9: once per session; the recording still starts
            main.Notifications.Show(new ShellNotification(OneDriveNotificationId, NotificationSeverity.Warning, Help.Text(HelpKeys.RecordingsOneDriveTitle),
                Help.Text(HelpKeys.RecordingsOneDrive), []));
        }

        // The station label names the file ($n): the RDS name, else the bookmark's (P8).
        string label = MainViewModel.JsonString(main.StationLabel ?? "");
        await engine.CallAsync(Owner, "setLabel", "{\"text\":" + label + "}").ConfigureAwait(true);
        Report(await engine.InvokeActionAsync(Owner, "start").ConfigureAwait(true));
    }

    /// <summary>A refusal posts the engine's sentence (P8) to the status bar.</summary>
    private void Report(EngineResult r)
    {
        if (!r.Ok && !disposed)
        {
            main.Status.PostMessage(string.IsNullOrEmpty(r.Message) ? r.Status.ToString() : r.Message, StatusPriority.Warning, MessageTime);
        }
    }

    private void OpenFolder(string folder)
    {
        if (Launcher is { } l && !l.OpenFolder(folder))
        {
            main.Status.PostMessage(Help.Text(HelpKeys.RecordingsOpenFailed).Replace("{file}", folder, StringComparison.Ordinal), StatusPriority.Warning, MessageTime);
        }
    }

    private void Play(RecordingFile? f)
    {
        // Only a .wav the list read itself (the Global Constraints: ZeeSDR opens nothing else).
        if (f is null || !Recent.Any(x => string.Equals(x.Path, f.Path, StringComparison.OrdinalIgnoreCase))
            || !f.Path.EndsWith(".wav", StringComparison.OrdinalIgnoreCase) || Launcher is not { } l)
        {
            return;
        }

        if (!l.OpenFile(f.Path, Folder))
        {
            main.Status.PostMessage(Help.Text(HelpKeys.RecordingsOpenFailed).Replace("{file}", f.Name, StringComparison.Ordinal), StatusPriority.Warning, MessageTime);
        }
    }

    private async Task PlayInZeeSdrAsync(RecordingFile? f)
    {
        if (isRecording || f is null || f.Kind != RecordingKind.Baseband || f.Header is not { } h
            || !Recent.Any(x => string.Equals(x.Path, f.Path, StringComparison.OrdinalIgnoreCase)))
        {
            return;
        }

        await main.SelectSourceAsync("File").ConfigureAwait(true);
        EngineResult flag = await engine.SetValueAsync("source.File", "float32", h.IsFloat ? "true" : "false").ConfigureAwait(true);
        Report(flag);
        if (flag.Ok)
        {
            Report(await engine.SetValueAsync("source.File", "path", MainViewModel.JsonString(f.Path)).ConfigureAwait(true));
        }
    }

    private void ReadAll()
    {
        isRecording = catalog.TelemetryOf(new SettingId(Owner, "recording")).ValueKind == JsonValueKind.True;
        elapsed = catalog.TelemetryOf(new SettingId(Owner, "elapsedSec")) is { ValueKind: JsonValueKind.Number } e ? e.GetDouble() : 0;
        bytes = catalog.TelemetryOf(new SettingId(Owner, "fileBytes")) is { ValueKind: JsonValueKind.Number } b && b.TryGetInt64(out long n) ? n : 0;
        filePath = Str(catalog.TelemetryOf(new SettingId(Owner, "filePath")));
        lastStop = Str(catalog.TelemetryOf(new SettingId(Owner, "lastStop"))) ?? "";
    }

    private void OnTelemetry(SettingId id, JsonElement v)
    {
        if (disposed || id.Owner != Owner)
        {
            return;
        }

        switch (id.Key)
        {
            case "recording":
                IsRecording = v.ValueKind == JsonValueKind.True;
                break;
            case "elapsedSec" when v.ValueKind == JsonValueKind.Number:
                elapsed = v.GetDouble();
                OnPropertyChanged(nameof(StatusText));
                break;
            case "fileBytes" when v.ValueKind == JsonValueKind.Number && v.TryGetInt64(out long n):
                bytes = n;
                OnPropertyChanged(nameof(StatusText));
                break;
            case "filePath":
                filePath = Str(v);
                break;
            case "lastStop":
                string now = Str(v) ?? "";
                if (now.Length > 0 && now != lastStop)
                {
                    ShowStopped(now);
                }

                lastStop = now;
                break;
        }
    }

    /// <summary>Why the recording ended (P8 sentences), with Open folder: the stopped file's folder.</summary>
    private void ShowStopped(string why)
    {
        string folder = filePath is { Length: > 0 } p && Path.GetDirectoryName(p) is { Length: > 0 } d ? d : Folder;
        main.Notifications.Show(new ShellNotification(StoppedNotificationId, NotificationSeverity.Warning, Help.Text(HelpKeys.RecorderStoppedTitle), why,
            [new NotificationAction(Help.Text(HelpKeys.RecordingsOpenFolder), () =>
            {
                OpenFolder(folder);
                return Task.CompletedTask;
            })]));
        _ = RefreshRecentAsync();
    }

    private void OnMainChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(MainViewModel.RunState))
        {
            Refresh();
        }
    }

    private void OnCatalogChanged(SettingsCatalogChange change)
    {
        if (change.Owner != Owner)
        {
            return;
        }

        if (change.Kind == SettingsChangeKind.OwnerRemoved)
        {
            // Review I2: the recorder went away (the engine restarted or the module unloaded): nothing records now.
            elapsed = 0;
            bytes = 0;
            filePath = null;
            IsRecording = false;
        }
        else if (change.Kind == SettingsChangeKind.OwnerReplaced)
        {
            bool was = isRecording;
            ReadAll();
            if (was != isRecording)
            {
                isRecording = was;
                IsRecording = !was;
            }
        }

        if (change.Kind != SettingsChangeKind.Telemetry)
        {
            OnPropertyChanged(nameof(Mode));
            OnPropertyChanged(nameof(Folder));
            OnPropertyChanged(nameof(IsAvailable));
            Refresh();
        }
    }

    private void Refresh()
    {
        OnPropertyChanged(nameof(CanToggle));
        OnPropertyChanged(nameof(ToggleTooltip));
        OnPropertyChanged(nameof(StatusText));
        toggle.NotifyCanExecuteChanged();
        PlayInZeeSdrCommand.NotifyCanExecuteChanged();
    }
}
