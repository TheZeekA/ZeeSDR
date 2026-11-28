// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.ObjectModel;
using System.Globalization;
using System.Text;
using System.Text.Json;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using ZeeSDR.Shell.Bookmarks;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Text;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>What an import did: whether the file was read, one summary sentence, and the file's warnings.</summary>
public sealed record ImportSummary(bool Ok, string Text, int Added, int Skipped, IReadOnlyList<string> Warnings);

/// <summary>What an export did: whether the file was written, and one sentence.</summary>
public sealed record ExportResult(bool Ok, string Text);

/// <summary>
/// The Bookmarks section: the lists (pick one or all, show/hide each on the waterfall), the rows filtered by the picked
/// list and a search, tune, add the current frequency, edit, remove, import and export files, and the starter-list offer.
/// The store saves every change; <see cref="MainViewModel"/> pushes the shown ones to the waterfall. Loading it sends
/// nothing to the engine or any store. UI thread only (file reading and writing run on the thread pool).
/// </summary>
public sealed class BookmarksViewModel : ObservableObject, IDisposable
{
    private const string DefaultList = "General";
    private const int OfferCount = 3;

    private readonly BookmarkStore store;
    private readonly MainViewModel? owner;
    private readonly AppSettingsStore? settings;
    private string? selectedList;
    private string searchText = "";
    private StarterListCatalog starterLists = StarterListCatalog.Empty;
    private string region = SafeRegion();
    private bool showStarterOffer;

    /// <param name="store">The bookmarks.</param>
    /// <param name="owner">The main view-model that tunes; null (tests, design time): tune and add do nothing.</param>
    /// <param name="settings">Where the starter offer's dismissal is kept; null: the offer never shows.</param>
    public BookmarksViewModel(BookmarkStore store, MainViewModel? owner, AppSettingsStore? settings = null)
    {
        this.store = store ?? throw new ArgumentNullException(nameof(store));
        this.owner = owner;
        this.settings = settings;
        TuneCommand = new AsyncRelayCommand<Bookmark>(TuneAsync);
        AddCurrentCommand = new RelayCommand(AddCurrent);
        RemoveCommand = new RelayCommand<Bookmark>(Remove);
        EditCommand = new RelayCommand<Bookmark>(Edit);
        ToggleShownCommand = new RelayCommand<string>(ToggleShown);
        AddStarterCommand = new RelayCommand<StarterList>(AddStarter);
        DismissStarterOfferCommand = new RelayCommand(DismissStarterOffer);
        Refresh();
        store.Changed += Refresh;
    }

    /// <summary>The view opens the editor dialog for this editor (add or edit).</summary>
    public event Action<BookmarkEditorViewModel>? EditRequested;

    /// <summary>The view shows its file picker (palette and menu entries).</summary>
    public event Action? ImportRequested;

    public event Action? ExportRequested;

    public event Action? StarterListsRequested;

    public event Action? ManageListsRequested;

    /// <summary>The view opens the Find FM stations dialog.</summary>
    public event Action? FindStationsRequested;

    /// <summary>The shell copy; the main view-model's pack, else the embedded one.</summary>
    public HelpPack Help => owner?.Help ?? HelpPack.Embedded;

    /// <summary>The bookmarks of the shown lists, in list order.</summary>
    public ObservableCollection<Bookmark> Items { get; } = [];

    /// <summary>
    /// Every bookmark, in list order, including the lists hidden on the waterfall (at most <see cref="BookmarkStore.MaxShown"/>):
    /// the command palette searches these, so a bookmark never becomes unreachable.
    /// </summary>
    public ObservableCollection<Bookmark> All { get; } = [];

    /// <summary>The section's rows: the picked list (or every list), filtered by <see cref="SearchText"/>, at most 4096.</summary>
    public ObservableCollection<Bookmark> Rows { get; } = [];

    /// <summary>Every list, in order.</summary>
    public ObservableCollection<BookmarkListItem> Lists { get; } = [];

    /// <summary>The picked list, or null for every list. A list that goes away falls back to null.</summary>
    public string? SelectedList
    {
        get => selectedList;
        set
        {
            if (SetProperty(ref selectedList, string.IsNullOrWhiteSpace(value) ? null : value))
            {
                RefreshRows();
            }
        }
    }

    /// <summary>Filters the rows by name or frequency text (any case).</summary>
    public string SearchText
    {
        get => searchText;
        set
        {
            if (SetProperty(ref searchText, value ?? ""))
            {
                RefreshRows();
            }
        }
    }

    /// <summary>The shipped starter lists (set by the composition once loaded).</summary>
    public StarterListCatalog StarterLists
    {
        get => starterLists;
        set
        {
            starterLists = value ?? StarterListCatalog.Empty;
            OnPropertyChanged(nameof(StarterOffer));
            OnPropertyChanged(nameof(StarterChoices));
            RefreshOffer();
        }
    }

    /// <summary>The PC's region (ISO 3166 two letters), which orders the starter lists.</summary>
    public string Region
    {
        get => region;
        set
        {
            region = value ?? "";
            OnPropertyChanged(nameof(StarterOffer));
            OnPropertyChanged(nameof(StarterChoices));
        }
    }

    /// <summary>Every starter list, the region's first.</summary>
    public IReadOnlyList<StarterList> StarterChoices => starterLists.For(region);

    /// <summary>The first starter lists the empty section offers (the region's first).</summary>
    public IReadOnlyList<StarterList> StarterOffer => [.. StarterChoices.Take(OfferCount)];

    /// <summary>True while there are no bookmarks, the offer wasn't dismissed and there is something to offer.</summary>
    public bool ShowStarterOffer
    {
        get => showStarterOffer;
        private set => SetProperty(ref showStarterOffer, value);
    }

    /// <summary>Tunes to the bookmark, then sets its mode and bandwidth (when it has them) on the selected VFO's radio.</summary>
    public IAsyncRelayCommand<Bookmark> TuneCommand { get; }

    /// <summary>
    /// Bookmarks the tuned frequency in the picked list (or General), named after the RDS name when the label shows one,
    /// else after the frequency and mode (<c>100.3 MHz WFM</c>).
    /// </summary>
    public IRelayCommand AddCurrentCommand { get; }

    public IRelayCommand<Bookmark> RemoveCommand { get; }

    /// <summary>Raises <see cref="EditRequested"/> with an editor for the bookmark (null: a new one at the tuned frequency).</summary>
    public IRelayCommand<Bookmark> EditCommand { get; }

    /// <summary>Shows or hides the named list on the waterfall.</summary>
    public IRelayCommand<string> ToggleShownCommand { get; }

    /// <summary>Copies a starter list into the store as a normal, editable list.</summary>
    public IRelayCommand<StarterList> AddStarterCommand { get; }

    public IRelayCommand DismissStarterOfferCommand { get; }

    /// <summary>Whether the finder's list ("FM stations") exists, so its dialog offers "Replace the list".</summary>
    public bool HasFoundStationsList => store.GetList(Scanning.FmStationFinder.ListName) is not null;

    /// <summary>
    /// Saves the finder's stations as "FM stations" (shown, Signal cyan): merged into an existing list, or with
    /// <paramref name="replace"/> (after the user confirmed) replacing its bookmarks, keeping its place. Returns how many were added.
    /// </summary>
    public int SaveFoundStations(IEnumerable<Scanning.FoundStation> stations, bool replace)
    {
        ArgumentNullException.ThrowIfNull(stations);
        return store.AddList(Scanning.FmStationFinder.ToList(stations), replace);
    }

    public void RequestImport() => ImportRequested?.Invoke();

    public void RequestExport() => ExportRequested?.Invoke();

    public void RequestStarterLists() => StarterListsRequested?.Invoke();

    public void RequestManageLists() => ManageListsRequested?.Invoke();

    public void RequestFindStations() => FindStationsRequested?.Invoke();

    /// <summary>A view-model for the Manage lists dialog (dispose it when the dialog closes).</summary>
    public BookmarkListsViewModel CreateListsEditor() => new(store, Help);

    /// <summary>Reads a list file (on the thread pool) and merges it into the store.</summary>
    public async Task<ImportSummary> ImportFileAsync(string path)
    {
        ArgumentException.ThrowIfNullOrEmpty(path);
        BookmarkImport import;
        try
        {
            string fallback = Path.GetFileNameWithoutExtension(path);
            import = await Task.Run(() => BookmarkFiles.Read(path, fallback)).ConfigureAwait(true);
        }
        catch (BookmarkFileException e)
        {
            return new ImportSummary(false, e.Message, 0, 0, []);
        }

        Dictionary<string, int> before = Counts();
        int added = store.MergeImported(import.Lists);
        Dictionary<string, int> after = Counts();
        int lists = after.Count(kv => kv.Value > before.GetValueOrDefault(kv.Key));
        HelpPack h = Help;
        string text = added == 0
            ? h.Text(HelpKeys.BookmarksImportNothingNew)
            : h.Text(HelpKeys.BookmarksImportAdded)
                .Replace("{bookmarks}", BookmarkListsViewModel.Count(h, added), StringComparison.Ordinal)
                .Replace("{lists}", BookmarkListsViewModel.ListCount(h, lists), StringComparison.Ordinal);
        if (import.Skipped > 0)
        {
            text += " " + (import.Skipped == 1
                ? h.Text(HelpKeys.BookmarksImportSkippedOne)
                : h.Text(HelpKeys.BookmarksImportSkippedMany).Replace("{n}", import.Skipped.ToString(CultureInfo.InvariantCulture), StringComparison.Ordinal));
        }

        return new ImportSummary(true, text, added, import.Skipped, import.Warnings);
    }

    /// <summary>Writes one list (or every list when <paramref name="list"/> is null) to <paramref name="path"/> on the thread pool.</summary>
    public async Task<ExportResult> ExportFileAsync(string path, BookmarkFileFormat format, string? list)
    {
        ArgumentException.ThrowIfNullOrEmpty(path);
        IReadOnlyList<BookmarkList> lists = list is null ? store.Lists : store.GetList(list) is { } one ? [one] : [];
        string file = Path.GetFileName(path);
        HelpPack h = Help;
        if (lists.Sum(l => l.Bookmarks.Count) == 0)
        {
            return new ExportResult(false, h.Text(HelpKeys.BookmarksExportNothing)); // a deleted or empty list: no empty file
        }

        string text = BookmarkFiles.Write(lists, format);
        try
        {
            // Not AtomicFile (it would create a missing folder, and this path is the user's own choice): a temp file in the
            // same folder, then moved over the target, so a failed write never leaves half a file.
            await Task.Run(() =>
            {
                string temp = path + ".zeesdr-tmp";
                try
                {
                    File.WriteAllText(temp, text, new UTF8Encoding(false));
                    File.Move(temp, path, overwrite: true);
                }
                finally
                {
                    if (File.Exists(temp))
                    {
                        File.Delete(temp);
                    }
                }
            }).ConfigureAwait(true);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException
                                      or System.Security.SecurityException)
        {
            return new ExportResult(false, h.Text(HelpKeys.BookmarksExportFailed).Replace("{file}", file, StringComparison.Ordinal));
        }

        return new ExportResult(true, h.Text(HelpKeys.BookmarksExportDone)
            .Replace("{bookmarks}", BookmarkListsViewModel.Count(h, lists.Sum(l => l.Bookmarks.Count)), StringComparison.Ordinal)
            .Replace("{file}", file, StringComparison.Ordinal));
    }

    public void Dispose() => store.Changed -= Refresh;

    private static string SafeRegion()
    {
        try
        {
            return RegionInfo.CurrentRegion.TwoLetterISORegionName;
        }
        catch (ArgumentException)
        {
            return "";
        }
    }

    private Dictionary<string, int> Counts() =>
        store.Lists.ToDictionary(l => l.Name, l => l.Bookmarks.Count, StringComparer.OrdinalIgnoreCase);

    private async Task TuneAsync(Bookmark? b)
    {
        if (b is null || owner is null)
        {
            return;
        }

        EngineResult r = await owner.TuneAsync(b.FrequencyHz).ConfigureAwait(true);
        if (!r.Ok)
        {
            owner.Status.PostMessage(ShellText.Fill(HelpKeys.MsgCantTuneTo, ("what", b.Name), ("reason", owner.TuneFailureText(r))), StatusPriority.Warning, TimeSpan.FromSeconds(8));
            return;
        }

        // The mode first: switching it resets the bandwidth to the mode's default.
        if (b.Mode is { Length: > 0 } m)
        {
            Report(b, await owner.SetVfoSettingAsync("mode", MainViewModel.JsonString(m)).ConfigureAwait(true));
        }

        if (b.BandwidthHz is { } bw && double.IsFinite(bw) && bw > 0)
        {
            Report(b, await owner.SetVfoSettingAsync("bandwidth", MainViewModel.JsonNumber(bw)).ConfigureAwait(true));
        }
    }

    private void Report(Bookmark b, EngineResult r)
    {
        if (!r.Ok)
        {
            owner?.Status.PostMessage(ShellText.Fill(HelpKeys.MsgCantFullyApply, ("name", b.Name), ("reason", r.Message)), StatusPriority.Info, TimeSpan.FromSeconds(8));
        }
    }

    /// <summary>A bookmark of the tuned frequency, as Add this frequency makes it; null without an owner.</summary>
    private Bookmark? Current()
    {
        if (owner is null)
        {
            return null;
        }

        double hz = owner.TunedHz;
        JsonElement modeValue = owner.Mode?.EngineValue ?? default;
        string? mode = modeValue.ValueKind == JsonValueKind.String ? modeValue.GetString() : null;
        string name = owner.StationLabelSource == StationSource.Rds && owner.StationLabel is { Length: > 0 } rds
            ? rds
            : FrequencyText.Short(hz, CultureInfo.InvariantCulture) + (string.IsNullOrEmpty(mode) ? "" : " " + mode);
        double? bw = owner.SelectedVfo?.BandwidthHz is { } b && b > 0 ? b : null;
        return new Bookmark(name, hz, bw, mode, selectedList ?? DefaultList);
    }

    private void AddCurrent()
    {
        if (Current() is { } b)
        {
            store.Add(b);
        }
    }

    /// <summary>Opens the editor for a new bookmark that starts from <paramref name="template"/> (a found signal); the list is the selected one.</summary>
    public void RequestAdd(Bookmark template)
    {
        ArgumentNullException.ThrowIfNull(template);
        string[] names = [.. store.Lists.Select(l => l.Name)];
        string list = selectedList ?? DefaultList;
        EditRequested?.Invoke(new BookmarkEditorViewModel(null, names, list, Commit, Help, template: template with { List = list }));
    }

    private void Edit(Bookmark? existing)
    {
        string[] names = [.. store.Lists.Select(l => l.Name)];
        BookmarkEditorViewModel editor;
        if (existing is null)
        {
            // The tuned frequency as a template: kept exact while its box is unchanged (review I1).
            editor = new BookmarkEditorViewModel(null, names, selectedList ?? DefaultList, Commit, Help, template: Current());
        }
        else
        {
            editor = new BookmarkEditorViewModel(existing, names, existing.List, Commit, Help);
        }

        EditRequested?.Invoke(editor);
    }

    /// <summary>Applies an editor's result: update in place, or add a new one. False when the store refused it.</summary>
    private bool Commit(Bookmark? existing, Bookmark updated)
    {
        if (existing is not null)
        {
            return store.Update(existing, updated) || existing == updated;
        }

        int before = store.Lists.Sum(l => l.Bookmarks.Count);
        store.Add(updated);
        return store.Lists.Sum(l => l.Bookmarks.Count) > before;
    }

    private void Remove(Bookmark? b)
    {
        if (b is not null)
        {
            store.Remove(b);
        }
    }

    private void ToggleShown(string? list)
    {
        if (list is not null && store.GetList(list) is { } l)
        {
            store.SetListShown(l.Name, !l.Shown);
        }
    }

    private void AddStarter(StarterList? s)
    {
        if (s is null)
        {
            return;
        }

        store.AddList(s.List, replaceExisting: false);
        settings?.Update(a => a.StarterListsOffered = true);
        RefreshOffer();
    }

    private void DismissStarterOffer()
    {
        settings?.Update(a => a.StarterListsOffered = true);
        RefreshOffer();
    }

    private void RefreshOffer() =>
        ShowStarterOffer = settings is not null && !settings.Current.StarterListsOffered && starterLists.All.Count > 0 && All.Count == 0;

    private void Refresh()
    {
        BookmarkListsViewModel.Sync(Items, store.Shown);
        BookmarkListsViewModel.Sync(All, [.. store.Lists.SelectMany(l => l.Bookmarks).Take(BookmarkStore.MaxShown)]);
        BookmarkListsViewModel.Sync(Lists, BookmarkListsViewModel.Items(store));
        if (selectedList is not null && store.GetList(selectedList) is null)
        {
            SelectedList = null; // refreshes the rows
        }
        else
        {
            RefreshRows();
        }

        RefreshOffer();
    }

    private void RefreshRows()
    {
        IEnumerable<BookmarkList> lists = store.Lists;
        if (selectedList is not null)
        {
            lists = lists.Where(l => string.Equals(l.Name, selectedList, StringComparison.OrdinalIgnoreCase));
        }

        string q = searchText.Trim();
        IEnumerable<Bookmark> rows = lists.SelectMany(l => l.Bookmarks);
        if (q.Length > 0)
        {
            rows = rows.Where(b => b.Name.Contains(q, StringComparison.OrdinalIgnoreCase)
                || FrequencyText.Short(b.FrequencyHz, UiFormat.Culture).Contains(q, StringComparison.OrdinalIgnoreCase)
                || FrequencyText.Short(b.FrequencyHz, CultureInfo.InvariantCulture).Contains(q, StringComparison.OrdinalIgnoreCase)
                || FrequencyText.Toolbar(b.FrequencyHz, UiFormat.Culture).Contains(q, StringComparison.OrdinalIgnoreCase)
                || FrequencyText.Toolbar(b.FrequencyHz, CultureInfo.InvariantCulture).Contains(q, StringComparison.OrdinalIgnoreCase));
        }

        BookmarkListsViewModel.Sync(Rows, [.. rows.Take(BookmarkStore.MaxShown)]);
    }
}
