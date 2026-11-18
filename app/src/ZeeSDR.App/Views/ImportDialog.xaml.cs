// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using System.Globalization;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Windows.System;
using ZeeSDR.Shell.Import;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>
/// The SDR++ import dialog over <see cref="ImportViewModel"/> (the folder is read on the thread pool, and only a local
/// drive path is read). Opened afresh it starts at the folder page; opened with a report ("Show details") it shows that
/// report. UI thread only.
/// </summary>
/// <remarks>
/// Colour schemes imported while the waterfall is not attached are not checked by the renderer until it attaches
/// (Task 11 M6). The dialog still imports them and says so; at attach a refused one is set aside (<c>.json.bad</c>) and a
/// notification tells the user (Task 13).
/// </remarks>
public sealed partial class ImportDialog : ContentDialog
{
    private readonly ImportViewModel vm;
    private readonly Func<bool> waterfallAttached;
    private readonly Func<int> bookmarkCount;
    private ImportReport? shownReport;
    private bool syncing;

    /// <param name="vm">The import view-model (shared; reset here unless a report is shown).</param>
    /// <param name="report">A report to show (the notification's "Show details"), or null to start afresh.</param>
    /// <param name="waterfallAttached">Whether the renderer is attached (new colour schemes are checked only then).</param>
    /// <param name="bookmarkCount">How many bookmarks there are now (to count the ones an import adds).</param>
    public ImportDialog(ImportViewModel vm, ImportReport? report, Func<bool> waterfallAttached, Func<int> bookmarkCount)
    {
        this.vm = vm ?? throw new ArgumentNullException(nameof(vm));
        this.waterfallAttached = waterfallAttached ?? throw new ArgumentNullException(nameof(waterfallAttached));
        this.bookmarkCount = bookmarkCount ?? throw new ArgumentNullException(nameof(bookmarkCount));
        InitializeComponent();
        shownReport = report;
        if (report is null)
        {
            vm.Reset();
        }

        syncing = true;
        FolderBox.Text = vm.FolderPath;
        syncing = false;
        vm.PropertyChanged += OnVmChanged;
        Closed += (_, _) => vm.PropertyChanged -= OnVmChanged;
        Update();
    }

    /// <summary>An import finished: its report and how many bookmarks it added.</summary>
    public event Action<ImportReport, int>? Imported;

    protected override void OnApplyTemplate()
    {
        base.OnApplyTemplate();

        // The dialog's own buttons get stable ids for UI Automation.
        if (GetTemplateChild("PrimaryButton") is Button primary)
        {
            AutomationProperties.SetAutomationId(primary, AutomationIds.ImportApplyButton);
        }

        if (GetTemplateChild("CloseButton") is Button close)
        {
            AutomationProperties.SetAutomationId(close, AutomationIds.ImportCloseButton);
        }
    }

    /// <summary>"1 setting", "2 settings".</summary>
    public static string Plural(int n, string what) =>
        n.ToString(CultureInfo.InvariantCulture) + " " + what + (n == 1 ? "" : "s");

    /// <summary>The notification's title: "Imported 23 settings and 34 bookmarks from SDR++".</summary>
    public static string ResultTitle(ImportReport r, int bookmarksAdded)
    {
        ArgumentNullException.ThrowIfNull(r);
        int settings = Math.Max(0, r.Applied - bookmarksAdded);
        return $"Imported {Plural(settings, "setting")} and {Plural(bookmarksAdded, "bookmark")} from SDR++";
    }

    private void OnVmChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(ImportViewModel.FolderPath) && FolderBox.Text != vm.FolderPath)
        {
            syncing = true;
            FolderBox.Text = vm.FolderPath;
            syncing = false;
        }

        Update();
    }

    /// <summary>Shows the page and the buttons that match the view-model.</summary>
    private void Update()
    {
        bool busy = vm.IsBusy;
        bool report = shownReport is not null;
        bool choose = !report && vm.Plan is not null;

        FolderPage.Visibility = !report && !choose ? Visibility.Visible : Visibility.Collapsed;
        ChoicePage.Visibility = choose ? Visibility.Visible : Visibility.Collapsed;
        ReportPage.Visibility = report ? Visibility.Visible : Visibility.Collapsed;

        FolderBox.IsEnabled = !busy;
        BrowseButton.IsEnabled = !busy;
        PreviewButton.IsEnabled = !busy;
        Busy.IsActive = busy && !choose;
        Busy.Visibility = Busy.IsActive ? Visibility.Visible : Visibility.Collapsed;
        FolderError.Text = vm.FolderError ?? "";
        FolderError.Visibility = string.IsNullOrEmpty(vm.FolderError) ? Visibility.Collapsed : Visibility.Visible;

        ProgressText.Text = vm.ProgressText;
        ProgressPanel.Visibility = busy && choose ? Visibility.Visible : Visibility.Collapsed;

        syncing = true;
        try
        {
            RadioBox.IsChecked = vm.IncludeRadio;
            SourceBox.IsChecked = vm.IncludeSource;
            AudioBox.IsChecked = vm.IncludeAudio;
            DisplayBox.IsChecked = vm.IncludeDisplay;
            BookmarksBox.IsChecked = vm.IncludeBookmarks;
            BandPlansBox.IsChecked = vm.IncludeBandPlans;
        }
        finally
        {
            syncing = false;
        }

        foreach (CheckBox box in new[] { RadioBox, SourceBox, AudioBox, DisplayBox, BookmarksBox, BandPlansBox })
        {
            box.IsEnabled = !busy;
        }

        RadioSummary.Text = vm.RadioSummary;
        SourceSummary.Text = vm.SourceSummary;
        AudioSummary.Text = vm.AudioSummary;
        DisplaySummary.Text = vm.DisplaySummary + (vm.Plan is { Palettes.Count: > 0 } p ? $", {Plural(p.Palettes.Count, "colour scheme")}" : "");
        BookmarksSummary.Text = vm.BookmarksSummary;
        BandPlansSummary.Text = vm.BandPlansSummary;

        IReadOnlyList<string> warnings = vm.Warnings;
        if (!ReferenceEquals(WarningsList.ItemsSource, warnings))
        {
            WarningsList.ItemsSource = warnings;
        }

        WarningsExpander.Header = warnings.Count == 1 ? "1 note about what will be skipped" : $"{warnings.Count} notes about what will be skipped";
        WarningsExpander.Visibility = warnings.Count > 0 ? Visibility.Visible : Visibility.Collapsed;
        DetachedNote.Visibility = choose && vm.IncludeDisplay && vm.Plan is { Palettes.Count: > 0 } && !waterfallAttached()
            ? Visibility.Visible
            : Visibility.Collapsed;

        if (shownReport is { } r)
        {
            ReportTitle.Text = r.Skipped > 0
                ? $"The import is done. {Plural(r.Skipped, "item")} couldn't be imported; the notes below say why."
                : "The import is done. Here's what changed:";
            ReportLines.ItemsSource = r.Lines;
            PrimaryButtonText = "";
            CloseButtonText = "Done";
        }
        else
        {
            PrimaryButtonText = "Import";
            CloseButtonText = "Cancel";
            IsPrimaryButtonEnabled = choose && vm.ApplyCommand.CanExecute(null);
        }
    }

    private void OnFolderTextChanged(object sender, TextChangedEventArgs e)
    {
        if (!syncing)
        {
            vm.FolderPath = FolderBox.Text;
        }
    }

    private void OnFolderKeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (e.Key == VirtualKey.Enter)
        {
            e.Handled = true; // Enter previews; it must not press Import
            _ = RunAsync(vm.PreviewCommand.ExecuteAsync(null));
        }
    }

    private void OnBrowseClick(object sender, RoutedEventArgs e) => _ = RunAsync(vm.BrowseCommand.ExecuteAsync(null));

    private void OnPreviewClick(object sender, RoutedEventArgs e) => _ = RunAsync(vm.PreviewCommand.ExecuteAsync(null));

    private void OnBackClick(object sender, RoutedEventArgs e)
    {
        vm.Reset();
        Update();
    }

    private void OnChoiceChanged(object sender, RoutedEventArgs e)
    {
        if (syncing)
        {
            return;
        }

        vm.IncludeRadio = RadioBox.IsChecked == true;
        vm.IncludeSource = SourceBox.IsChecked == true;
        vm.IncludeAudio = AudioBox.IsChecked == true;
        vm.IncludeDisplay = DisplayBox.IsChecked == true;
        vm.IncludeBookmarks = BookmarksBox.IsChecked == true;
        vm.IncludeBandPlans = BandPlansBox.IsChecked == true;
        Update();
    }

    /// <summary>Import keeps the dialog open: it applies, then shows the report.</summary>
    private void OnImportClick(ContentDialog sender, ContentDialogButtonClickEventArgs args)
    {
        args.Cancel = true;
        if (shownReport is null && vm.Plan is not null && vm.ApplyCommand.CanExecute(null))
        {
            _ = ApplyAsync();
        }
    }

    private async Task ApplyAsync()
    {
        int before = bookmarkCount();
        await RunAsync(vm.ApplyCommand.ExecuteAsync(null)).ConfigureAwait(true);
        if (vm.Report is { } r)
        {
            shownReport = r;
            Update();
            Imported?.Invoke(r, Math.Max(0, bookmarkCount() - before));
        }
    }

    /// <summary>The view-model reports its own failures; this only keeps an unexpected one from crashing the window.</summary>
    private async Task RunAsync(Task t)
    {
        try
        {
            await t.ConfigureAwait(true);
        }
#pragma warning disable CA1031 // See above.
        catch (Exception e)
#pragma warning restore CA1031
        {
            FolderError.Text = "ZeeSDR couldn't do that: " + e.Message;
            FolderError.Visibility = Visibility.Visible;
        }

        Update();
    }

    /// <summary>The dialog stays open while the folder is read or the import runs.</summary>
    private void OnClosing(ContentDialog sender, ContentDialogClosingEventArgs args)
    {
        if (vm.IsBusy)
        {
            args.Cancel = true;
        }
    }
}
