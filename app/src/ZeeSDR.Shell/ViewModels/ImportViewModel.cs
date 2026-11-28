// SPDX-License-Identifier: GPL-3.0-or-later
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Import;
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>
/// The "Import from SDR++" page: choose the SDR++ folder, preview what it holds (read on the thread pool), pick the
/// parts to import, apply, and show the report. Created and used on the UI thread; every await resumes there.
/// </summary>
public sealed class ImportViewModel : ObservableObject
{
    /// <summary>Shown when the chosen folder has no <c>config.json</c>.</summary>
    public static string NotSdrppText => ShellText.Get(HelpKeys.ImpNotSdrpp);

    private static string NothingText => ShellText.Get(HelpKeys.ImpNothing);

    private readonly SdrppImporter importer;
    private readonly ImportApplier applier;
    private readonly IFilePicker picker;
    private readonly Func<ImportTargets> targets;
    private readonly AsyncRelayCommand browse;
    private readonly AsyncRelayCommand preview;
    private readonly AsyncRelayCommand apply;
    private string folderPath = "";
    private bool isBusy;
    private ImportPlan? plan;
    private ImportReport? report;
    private string? folderError;
    private string progressText = "";
    private bool includeRadio;
    private bool includeSource;
    private bool includeAudio;
    private bool includeDisplay;
    private bool includeBookmarks;
    private bool includeBandPlans;
    private string radioSummary = NothingText;
    private string sourceSummary = NothingText;
    private string audioSummary = NothingText;
    private string displaySummary = NothingText;
    private string bookmarksSummary = NothingText;
    private string bandPlansSummary = NothingText;

    public ImportViewModel(SdrppImporter importer, ImportApplier applier, IFilePicker picker, Func<ImportTargets> targets)
    {
        this.importer = importer ?? throw new ArgumentNullException(nameof(importer));
        this.applier = applier ?? throw new ArgumentNullException(nameof(applier));
        this.picker = picker ?? throw new ArgumentNullException(nameof(picker));
        this.targets = targets ?? throw new ArgumentNullException(nameof(targets));
        browse = new AsyncRelayCommand(BrowseAsync, () => !IsBusy);
        preview = new AsyncRelayCommand(PreviewAsync, () => !IsBusy);
        apply = new AsyncRelayCommand(ApplyAsync, CanApply);
    }

    /// <summary>The SDR++ folder (typed or chosen with <see cref="BrowseCommand"/>).</summary>
    public string FolderPath
    {
        get => folderPath;
        set => SetProperty(ref folderPath, value ?? "");
    }

    /// <summary>Chooses a folder, then previews it.</summary>
    public IAsyncRelayCommand BrowseCommand => browse;

    /// <summary>Reads <see cref="FolderPath"/> on the thread pool and shows what it holds.</summary>
    public IAsyncRelayCommand PreviewCommand => preview;

    /// <summary>How long a preview waits for the folder to be read before it gives up (a share that went offline).</summary>
    public TimeSpan PreviewTimeout { get; set; } = TimeSpan.FromSeconds(30);

    /// <summary>Applies the chosen parts of <see cref="Plan"/>.</summary>
    public IAsyncRelayCommand ApplyCommand => apply;

    /// <summary>True while the folder is read or the import is applied.</summary>
    public bool IsBusy
    {
        get => isBusy;
        private set
        {
            if (SetProperty(ref isBusy, value))
            {
                browse.NotifyCanExecuteChanged();
                preview.NotifyCanExecuteChanged();
                apply.NotifyCanExecuteChanged();
            }
        }
    }

    /// <summary>What the folder holds (null before a preview, or when the folder isn't SDR++).</summary>
    public ImportPlan? Plan
    {
        get => plan;
        private set
        {
            if (SetProperty(ref plan, value))
            {
                OnPropertyChanged(nameof(Warnings));
                apply.NotifyCanExecuteChanged();
            }
        }
    }

    /// <summary>The preview's notes about what will be skipped.</summary>
    public IReadOnlyList<string> Warnings => Plan?.Warnings ?? [];

    /// <summary>The outcome of the last apply.</summary>
    public ImportReport? Report
    {
        get => report;
        private set => SetProperty(ref report, value);
    }

    /// <summary>Why the folder can't be imported, or null.</summary>
    public string? FolderError
    {
        get => folderError;
        private set => SetProperty(ref folderError, value);
    }

    /// <summary>The step being applied ("Applying radio settings…").</summary>
    public string ProgressText
    {
        get => progressText;
        private set => SetProperty(ref progressText, value);
    }

    public bool IncludeRadio
    {
        get => includeRadio;
        set => SetInclude(ref includeRadio, value);
    }

    public bool IncludeSource
    {
        get => includeSource;
        set => SetInclude(ref includeSource, value);
    }

    public bool IncludeAudio
    {
        get => includeAudio;
        set => SetInclude(ref includeAudio, value);
    }

    public bool IncludeDisplay
    {
        get => includeDisplay;
        set => SetInclude(ref includeDisplay, value);
    }

    public bool IncludeBookmarks
    {
        get => includeBookmarks;
        set => SetInclude(ref includeBookmarks, value);
    }

    public bool IncludeBandPlans
    {
        get => includeBandPlans;
        set => SetInclude(ref includeBandPlans, value);
    }

    /// <summary>"12 radio settings" (the mode, the frequency and the per-mode settings).</summary>
    public string RadioSummary
    {
        get => radioSummary;
        private set => SetProperty(ref radioSummary, value);
    }

    public string SourceSummary
    {
        get => sourceSummary;
        private set => SetProperty(ref sourceSummary, value);
    }

    public string AudioSummary
    {
        get => audioSummary;
        private set => SetProperty(ref audioSummary, value);
    }

    public string DisplaySummary
    {
        get => displaySummary;
        private set => SetProperty(ref displaySummary, value);
    }

    /// <summary>"34 bookmarks in 2 lists".</summary>
    public string BookmarksSummary
    {
        get => bookmarksSummary;
        private set => SetProperty(ref bookmarksSummary, value);
    }

    public string BandPlansSummary
    {
        get => bandPlansSummary;
        private set => SetProperty(ref bandPlansSummary, value);
    }

    /// <summary>
    /// Back to the first page (the dialog opens afresh): forgets the preview, the report and the folder's error; keeps
    /// the folder. Does nothing while busy.
    /// </summary>
    public void Reset()
    {
        if (IsBusy)
        {
            return;
        }

        Show(null, null);
        Report = null;
        ProgressText = "";
    }

    private static string Settings(int n, string what) => n == 0 ? NothingText : ImportApplier.Plural(n, what);

    private void SetInclude(ref bool field, bool value)
    {
        if (SetProperty(ref field, value))
        {
            apply.NotifyCanExecuteChanged();
        }
    }

    private bool CanApply() =>
        !IsBusy && Plan is not null && (IncludeRadio || IncludeSource || IncludeAudio || IncludeDisplay || IncludeBookmarks || IncludeBandPlans);

    private async Task BrowseAsync()
    {
        if (IsBusy)
        {
            return;
        }

        string? chosen = await picker.PickFolderAsync().ConfigureAwait(true);
        if (string.IsNullOrEmpty(chosen))
        {
            return;
        }

        FolderPath = chosen;
        await PreviewAsync().ConfigureAwait(true);
    }

    private async Task PreviewAsync()
    {
        if (IsBusy)
        {
            return;
        }

        Report = null;

        // The folder is user input: only a local drive path is read (never a network share or a device), checked before
        // anything touches the disk.
        if (!LocalFilePath.TryNormalizeFolder(FolderPath, out string folder, out string? invalid))
        {
            Show(null, invalid ?? ShellText.Get(HelpKeys.ImpChooseFolder));
            return;
        }

        IsBusy = true;
        try
        {
            ImportTargets t = targets();
            Task<ImportPlan> read = Task.Run(() => importer.Read(folder, t));
            if (await Task.WhenAny(read, Task.Delay(PreviewTimeout)).ConfigureAwait(true) != read)
            {
                // An offline mapped drive can stall each file access for minutes: give up, and drop the late result.
                _ = read.ContinueWith(r => _ = r.Exception, CancellationToken.None, TaskContinuationOptions.OnlyOnFaulted, TaskScheduler.Default);
                Show(null, ShellText.Fill(HelpKeys.ImpFolderSlow, ("seconds", PreviewTimeout.TotalSeconds.ToString("0", System.Globalization.CultureInfo.InvariantCulture))));
                return;
            }

            ImportPlan p = await read.ConfigureAwait(true);
            if (p.IsSdrppFolder)
            {
                Show(p, null);
            }
            else
            {
                Show(null, NotSdrppText);
            }
        }
#pragma warning disable CA1031 // A folder that can't be read is shown to the user, never a crash.
        catch (Exception e)
#pragma warning restore CA1031
        {
            Show(null, ShellText.Fill(HelpKeys.ImpFolderUnreadable, ("reason", e.Message)));
        }
        finally
        {
            IsBusy = false;
        }
    }

    private void Show(ImportPlan? p, string? error)
    {
        Plan = p;
        FolderError = error;
        IReadOnlyList<ImportOp> ops = p?.Ops ?? [];
        int radio = ops.Count(o => o.Category is ImportCategory.Radio or ImportCategory.General)
            + (p?.RadioMode.Length > 0 ? 1 : 0) + (p?.CenterHz is null ? 0 : 1);
        int source = ops.Count(o => o.Category == ImportCategory.Source) + (p?.Source is null ? 0 : 1);
        int audio = ops.Count(o => o.Category == ImportCategory.Audio);
        int display = ops.Count(o => o.Category == ImportCategory.Display) + (p?.Display?.Count ?? 0);
        int marks = p?.Bookmarks.Sum(l => l.Bookmarks.Count) ?? 0;
        int lists = p?.Bookmarks.Count(l => l.Bookmarks.Count > 0) ?? 0;
        int plans = p?.BandPlans.Count ?? 0;

        RadioSummary = Settings(radio, "radio setting");
        SourceSummary = Settings(source, "source setting");
        AudioSummary = Settings(audio, "audio setting");
        DisplaySummary = Settings(display, "display setting");
        BookmarksSummary = marks == 0 ? NothingText : ShellText.Fill(HelpKeys.ImpBookmarksSummary, ("bookmarks", ImportApplier.Plural(marks, "bookmark")), ("lists", ImportApplier.Plural(lists, "list")));
        BandPlansSummary = Settings(plans, "band plan");
        IncludeRadio = radio > 0;
        IncludeSource = source > 0;
        IncludeAudio = audio > 0;
        IncludeDisplay = display > 0 || (p?.Palettes.Count ?? 0) > 0;
        IncludeBookmarks = marks > 0;
        IncludeBandPlans = plans > 0;
    }

    private async Task ApplyAsync()
    {
        if (IsBusy || Plan is not { } p)
        {
            return;
        }

        IsBusy = true;
        Report = null;
        var selection = new ImportSelection(IncludeRadio, IncludeSource, IncludeAudio, IncludeDisplay, IncludeBookmarks, IncludeBandPlans);
        try
        {
            Report = await applier.ApplyAsync(p, selection, new InlineProgress(s => ProgressText = s)).ConfigureAwait(true);
        }
#pragma warning disable CA1031 // The applier reports per-item failures; anything else is shown, never a crash.
        catch (Exception e)
#pragma warning restore CA1031
        {
            Report = new ImportReport(0, 0, [ShellText.Fill(HelpKeys.ImpStopped, ("reason", e.Message))]);
        }
        finally
        {
            ProgressText = "";
            IsBusy = false;
        }
    }

    /// <summary>Reports on the caller's thread (the applier runs on the UI thread), unlike <see cref="Progress{T}"/>.</summary>
    private sealed class InlineProgress(Action<string> report) : IProgress<string>
    {
        public void Report(string value) => report(value);
    }
}
