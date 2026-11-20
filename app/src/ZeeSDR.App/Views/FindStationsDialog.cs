// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using ZeeSDR.App.Services;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Scanning;
using ZeeSDR.Shell.Text;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>
/// "Find FM stations" (P5, Task 14): what it does and how long it takes, Start, a progress bar over the band with the
/// frequency being checked and how many were found, then the results (an editable name, the frequency, "from RDS",
/// include) and Save as ‘FM stations’ (or Replace the list, when that list exists). Closing the dialog while it runs
/// cancels the sweep, which stops the scan and puts the radio and scanner back. Opened through <c>DialogGate</c>.
/// </summary>
public sealed class FindStationsDialog : ContentDialog
{
    private readonly FmStationFinder finder;
    private readonly BookmarksViewModel bookmarks;
    private readonly HelpPack help;
    private readonly Action<string> log;
    private readonly Button start = new() { Content = "Start" };
    private readonly Button stop = new() { Content = "Stop and keep these", Visibility = Visibility.Collapsed };
    private readonly TextBlock stopHint = new() { TextWrapping = TextWrapping.Wrap, Visibility = Visibility.Collapsed };
    private readonly ProgressBar progress = new() { Minimum = 0, Maximum = 1, Visibility = Visibility.Collapsed };
    private readonly TextBlock status = new() { TextWrapping = TextWrapping.Wrap };
    private readonly StackPanel results = new() { Spacing = 6 };
    private readonly StackPanel saveButtons = new() { Orientation = Orientation.Horizontal, Spacing = 8, Visibility = Visibility.Collapsed };
    private readonly List<(FoundStation Station, CheckBox Include, TextBox Name)> rows = [];
    private Action? cancel; // cancels the sweep in progress (the token source itself is owned by RunCoreAsync)
    private bool closing;

    public FindStationsDialog(FmStationFinder finder, BookmarksViewModel bookmarks, HelpPack help, Action<string> log)
    {
        this.finder = finder ?? throw new ArgumentNullException(nameof(finder));
        this.bookmarks = bookmarks ?? throw new ArgumentNullException(nameof(bookmarks));
        this.help = help ?? throw new ArgumentNullException(nameof(help));
        this.log = log ?? throw new ArgumentNullException(nameof(log));
        Title = "Find FM stations";
        CloseButtonText = "Close";
        AutomationProperties.SetAutomationId(this, AutomationIds.FindStationsDialog);
        AutomationProperties.SetAutomationId(start, AutomationIds.FindStationsStart);
        AutomationProperties.SetAutomationId(progress, AutomationIds.FindStationsProgress);
        AutomationProperties.SetName(progress, "How far the search has gone");
        AutomationProperties.SetAutomationId(results, AutomationIds.FindStationsResults);
        AutomationProperties.SetName(results, "Stations found");
        AutomationProperties.SetLiveSetting(status, Microsoft.UI.Xaml.Automation.Peers.AutomationLiveSetting.Polite);
        start.Click += (_, _) => _ = RunAsync();
        AutomationProperties.SetAutomationId(stop, AutomationIds.FindStationsStop);
        stop.Click += (_, _) => cancel?.Invoke(); // M5: ends the sweep early and shows what it found
        stopHint.Text = help.Text(HelpKeys.FinderStopHint);
        stopHint.Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];

        var save = new Button { Content = "Save as ‘FM stations’", Style = (Style)Application.Current.Resources["AccentButtonStyle"] };
        AutomationProperties.SetAutomationId(save, AutomationIds.FindStationsSave);
        save.Click += (_, _) => Save(replace: false);
        saveButtons.Children.Add(save);
        if (bookmarks.HasFoundStationsList)
        {
            var replace = new Button { Content = "Replace the list" };
            AutomationProperties.SetAutomationId(replace, AutomationIds.FindStationsReplace);
            ToolTipService.SetToolTip(replace, "Your list ‘FM stations’ already exists: replace its stations with these");
            replace.Click += (_, _) => Save(replace: true);
            saveButtons.Children.Add(replace);
        }

        Content = new ScrollViewer
        {
            MaxHeight = 480,
            Content = new StackPanel
            {
                Spacing = 10,
                MinWidth = 380,
                Children =
                {
                    new TextBlock { Text = help.Text(HelpKeys.FinderExplain), TextWrapping = TextWrapping.Wrap },
                    new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, Children = { start, stop } },
                    stopHint, progress, status, results, saveButtons,
                },
            },
        };
        Closing += (_, _) =>
        {
            closing = true;
            cancel?.Invoke(); // closing while it runs cancels the sweep (which restores the radio)
        };
    }

    /// <summary>The sweep in progress (the self-test waits for it), or a completed task.</summary>
    public Task Running { get; private set; } = Task.CompletedTask;

    /// <summary>Starts the sweep as the Start button does (the self-test drives it).</summary>
    internal void StartForTest() => _ = RunAsync();

    /// <summary>Stops the sweep early as the Stop button does, keeping what it found (the self-test drives it).</summary>
    internal void StopForTest() => cancel?.Invoke();

    /// <summary>Cancels the sweep in progress, if any, and waits until it has put the radio back (the window's close runs it).</summary>
    public Task CancelAndWaitAsync()
    {
        closing = true;
        cancel?.Invoke();
        return Running;
    }

    private Task RunAsync()
    {
        if (!Running.IsCompleted)
        {
            return Running;
        }

        Running = RunCoreAsync();
        return Running;
    }

    private async Task RunCoreAsync()
    {
        using var source = new CancellationTokenSource();
        cancel = source.Cancel;
        start.IsEnabled = false;
        stop.Visibility = Visibility.Visible;
        stopHint.Visibility = Visibility.Visible;
        progress.Visibility = Visibility.Visible;
        progress.Value = 0;
        results.Children.Clear();
        rows.Clear();
        saveButtons.Visibility = Visibility.Collapsed;
        status.Text = help.Text(HelpKeys.FinderFound).Replace("{n}", "0", StringComparison.Ordinal);
        var report = new Progress<FinderProgress>(p =>
        {
            if (UiLifetime.IsClosed)
            {
                return;
            }

            progress.Value = p.Fraction;
            status.Text = help.Text(HelpKeys.FinderChecking).Replace("{freq}", FrequencyText.Short(p.Hz), StringComparison.Ordinal) + " · "
                + help.Text(HelpKeys.FinderFound).Replace("{n}", p.Found.ToString(CultureInfo.InvariantCulture), StringComparison.Ordinal);
        });
        FinderResult r;
        try
        {
            r = await finder.RunAsync(report, source.Token).ConfigureAwait(true);
        }
#pragma warning disable CA1031 // A failed sweep is reported in the dialog, never a crash.
        catch (Exception e)
#pragma warning restore CA1031
        {
            log("find stations failed: " + e.Message);
            r = new FinderResult([], help.Text(HelpKeys.FinderCouldNotStart));
        }

        cancel = null;
        if (UiLifetime.IsClosed || closing)
        {
            return; // closed: nothing more to show (Close discards what was found)
        }

        stop.Visibility = Visibility.Collapsed;
        stopHint.Visibility = Visibility.Collapsed;
        start.IsEnabled = true;
        start.Content = "Search again";
        progress.Visibility = Visibility.Collapsed;
        if (r.Problem is { } problem)
        {
            status.Text = problem;
            return;
        }

        if (r.Stations.Count == 0)
        {
            status.Text = help.Text(HelpKeys.FinderNoneFound);
            return;
        }

        int named = r.Stations.Count(s => s.FromRds);
        status.Text = help.Text(HelpKeys.FinderSummary).Replace("{n}", r.Stations.Count.ToString(CultureInfo.InvariantCulture), StringComparison.Ordinal)
            .Replace("{named}", named.ToString(CultureInfo.InvariantCulture), StringComparison.Ordinal);
        foreach (FoundStation s in r.Stations)
        {
            var include = new CheckBox { IsChecked = true, MinWidth = 0 };
            var name = new TextBox { Text = s.Name, MinWidth = 200 };
            AutomationProperties.SetName(include, "Keep " + s.Name);
            AutomationProperties.SetName(name, "Name for " + FrequencyText.Short(s.Hz));
            var detail = new TextBlock
            {
                Text = FrequencyText.Short(s.Hz) + (s.FromRds ? " · from RDS" : ""),
                VerticalAlignment = VerticalAlignment.Center,
                Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
            };
            var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, Children = { include, name, detail } };
            rows.Add((s, include, name));
            results.Children.Add(row);
        }

        saveButtons.Visibility = Visibility.Visible;
    }

    private void Save(bool replace)
    {
        FoundStation[] keep =
        [
            .. rows.Where(r => r.Include.IsChecked == true)
                .Select(r => r.Station with { Name = string.IsNullOrWhiteSpace(r.Name.Text) ? r.Station.Name : r.Name.Text.Trim() }),
        ];
        int added = bookmarks.SaveFoundStations(keep, replace);
        log($"find stations: saved {keep.Length} ({added} new, replace {replace})");
        status.Text = help.Text(HelpKeys.FinderSaved).Replace("{n}", keep.Length.ToString(CultureInfo.InvariantCulture), StringComparison.Ordinal);
        Hide();
    }
}
