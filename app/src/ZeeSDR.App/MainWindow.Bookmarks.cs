// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.App.Services;
using ZeeSDR.App.Views;
using ZeeSDR.Shell.Bookmarks;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App;

/// <summary>
/// The Bookmarks section's dialogs and file pickers (Phase 3a Task 8): the editor, Manage lists, the starter lists,
/// Import (open picker) and Export (save picker). Every continuation returns at once when the window has closed.
/// </summary>
public sealed partial class MainWindow
{
    /// <summary>Where <c>stationlists\</c> sits: beside the app.</summary>
    internal static string StationListsDir => Path.Combine(AppContext.BaseDirectory, "stationlists");

    private FilePickerService? bookmarkPicker;

    /// <summary>The toolbar station label's text as shown (the glyph, a space and the name; the self-test reads it).</summary>
    public string StationLabelText => string.Concat(StationLabel.Inlines.OfType<Microsoft.UI.Xaml.Documents.Run>().Select(r => r.Text));

    private void WireBookmarks(BookmarksSection section, FilePickerService picker)
    {
        bookmarkPicker = picker;
        BookmarksViewModel b = Main.Bookmarks;
        section.ExportAs = ExportBookmarksAsync;
        b.EditRequested += editor => _ = ShowBookmarkEditorAsync(editor);
        b.ImportRequested += () => _ = ImportBookmarksAsync();
        b.ExportRequested += () => _ = ExportBookmarksAsync(BookmarkFileFormat.Csv);
        b.ManageListsRequested += () => _ = ShowManageListsAsync();
        b.StarterListsRequested += () => _ = ShowStarterListsAsync();
        b.FindStationsRequested += () => _ = ShowFindStationsAsync();
        _ = LoadStarterListsAsync();
    }

    /// <summary>The open Find FM stations dialog, or null (the self-test drives it).</summary>
    internal FindStationsDialog? FindStations { get; private set; }

    private Task findStationsShown = Task.CompletedTask;

    /// <summary>
    /// Opens Find FM stations (P5). Closing it while it runs cancels the sweep, which restores the radio; the returned
    /// task ends only once that restore has finished (I5), and opening it again meanwhile waits for it first.
    /// </summary>
    internal Task ShowFindStationsAsync()
    {
        Task previous = findStationsShown;
        findStationsShown = ShowFindStationsCoreAsync(previous);
        return findStationsShown;
    }

    private async Task ShowFindStationsCoreAsync(Task previous)
    {
        await previous.ConfigureAwait(true); // never faults: each one logs its own failure
        if (UiLifetime.IsClosed || Composition.IsShuttingDown)
        {
            return;
        }

        var finder = new Shell.Scanning.FmStationFinder(Composition.Engine, Main, Composition.Presets, Main.Bookmarks.Region, Composition.Time,
            Composition.HelpPack) { Log = s => Composition.Log.Warn(s) };
        var dialog = new FindStationsDialog(finder, Main.Bookmarks, Composition.HelpPack, s => Composition.Log.Info(s));
        FindStations = dialog;
        Composition.StopActiveSweep = dialog.CancelAndWaitAsync;
        try
        {
            await ShowDialogAsync(dialog).ConfigureAwait(true);
            await dialog.Running.ConfigureAwait(true); // the restore after a close mid-sweep
            if (dialog.Saved)
            {
                Composition.Panel.OpenSection(Shell.Settings.SectionIds.Bookmarks); // show the user where their stations went
            }
        }
#pragma warning disable CA1031 // A failed dialog is logged; it must not stop the next one from opening.
        catch (Exception e)
#pragma warning restore CA1031
        {
            Composition.Log.Error("find stations: " + e.Message);
        }
        finally
        {
            FindStations = null;
            if (Composition.StopActiveSweep == dialog.CancelAndWaitAsync)
            {
                Composition.StopActiveSweep = null;
            }
        }
    }

    private async Task LoadStarterListsAsync()
    {
        try
        {
            StarterListCatalog c = await StarterListCatalog.LoadAsync(StationListsDir, s => Composition.Log.Warn(s)).ConfigureAwait(true);
            if (!UiLifetime.IsClosed)
            {
                Main.Bookmarks.StarterLists = c;
            }
        }
#pragma warning disable CA1031 // Missing starter lists only hide the offer.
        catch (Exception e)
#pragma warning restore CA1031
        {
            Composition.Log.Warn("starter lists: " + e.Message);
        }
    }

    private async Task ShowBookmarkEditorAsync(BookmarkEditorViewModel editor)
    {
        if (UiLifetime.IsClosed)
        {
            return;
        }

        Microsoft.UI.Xaml.Controls.ContentDialogResult? r = await ShowDialogAsync(new BookmarkEditDialog(editor) { Log = s => Composition.Log.Info(s) }).ConfigureAwait(true);
        Composition.Log.Info($"bookmark editor closed: {r?.ToString() ?? "not shown"}");
    }

    private async Task ShowManageListsAsync()
    {
        if (UiLifetime.IsClosed)
        {
            return;
        }

        using BookmarkListsViewModel lists = Main.Bookmarks.CreateListsEditor();
        await ShowDialogAsync(new BookmarkListsDialog(lists)).ConfigureAwait(true);
    }

    private async Task ShowStarterListsAsync()
    {
        if (UiLifetime.IsClosed)
        {
            return;
        }

        await ShowDialogAsync(new StarterListsDialog(Main.Bookmarks)).ConfigureAwait(true);
    }

    private async Task ImportBookmarksAsync()
    {
        if (UiLifetime.IsClosed || bookmarkPicker is null)
        {
            return;
        }

        string? path = await bookmarkPicker.PickFileAsync([".json", ".csv"]).ConfigureAwait(true);
        if (path is null || UiLifetime.IsClosed)
        {
            return;
        }

        ImportSummary s = await Main.Bookmarks.ImportFileAsync(path).ConfigureAwait(true);
        if (UiLifetime.IsClosed)
        {
            return;
        }

        foreach (string w in s.Warnings)
        {
            Composition.Log.Info("bookmark import: " + w);
        }

        Main.Status.PostMessage(s.Text, s.Ok ? StatusPriority.Info : StatusPriority.Warning, TimeSpan.FromSeconds(10));
    }

    private async Task ExportBookmarksAsync(BookmarkFileFormat format)
    {
        if (UiLifetime.IsClosed || bookmarkPicker is null)
        {
            return;
        }

        string? list = Main.Bookmarks.SelectedList;
        (string name, string label, string ext) = format switch
        {
            BookmarkFileFormat.SdrppFrequencyManager => ("frequency_manager_config", "SDR++ frequency manager", ".json"),
            BookmarkFileFormat.ZeeSdr => (list ?? "ZeeSDR bookmarks", "ZeeSDR bookmark list", ".json"),
            _ => (list ?? "ZeeSDR bookmarks", "CSV file (Excel)", ".csv"),
        };
        string? path = await bookmarkPicker.PickSaveFileAsync(name, label, ext).ConfigureAwait(true);
        if (path is null || UiLifetime.IsClosed)
        {
            return;
        }

        ExportResult r = await Main.Bookmarks.ExportFileAsync(path, format, list).ConfigureAwait(true);
        if (!UiLifetime.IsClosed)
        {
            Main.Status.PostMessage(r.Text, r.Ok ? StatusPriority.Info : StatusPriority.Warning, TimeSpan.FromSeconds(10));
        }
    }
}
