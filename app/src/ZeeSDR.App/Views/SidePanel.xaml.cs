// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using ZeeSDR.App.Controls;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>
/// The settings side panel. Set <see cref="Panel"/> once. It shows the sections, lets the user reorder them
/// (<see cref="SettingsPanelViewModel.MoveSection"/>), tells the rows the tier (for the pin), and reveals a setting
/// on request (expand, scroll to it, focus its control, flash it). UI thread only.
/// </summary>
public sealed partial class SidePanel : UserControl
{
    /// <summary>A reveal polls this often, this many times, for its row to be realised and laid out.</summary>
    private const int RevealAttempts = 40;
    private static readonly TimeSpan RevealPoll = TimeSpan.FromMilliseconds(25);

    private SettingsPanelViewModel panel = null!;
    private ContentControl? bookmarksHost;
    private UIElement? bookmarksContent;
    private TextBlock? bookmarksPlaceholder;
    private int dragFrom = -1;

    public SidePanel()
    {
        InitializeComponent();
    }

    public SettingsPanelViewModel Panel
    {
        get => panel;
        set
        {
            if (panel is not null)
            {
                panel.RevealRequested -= OnRevealRequested;
                panel.PropertyChanged -= OnPanelChanged;
            }

            panel = value ?? throw new ArgumentNullException(nameof(value));
            panel.RevealRequested += OnRevealRequested;
            panel.PropertyChanged += OnPanelChanged;
            Bindings.Update();
        }
    }

    /// <summary>What the Bookmarks section shows (Task 15's bookmark list); a placeholder until it is set.</summary>
    public UIElement? BookmarksContent
    {
        get => bookmarksContent;
        set
        {
            bookmarksContent = value;
            UpdateBookmarksHost();
        }
    }

    public static Visibility WhenText(string? text) => string.IsNullOrEmpty(text) ? Visibility.Collapsed : Visibility.Visible;

    public static Visibility WhenBookmarks(string? sectionId) => sectionId == SectionIds.Bookmarks ? Visibility.Visible : Visibility.Collapsed;

    /// <summary>The setting rows the panel has realised now (a recycled row has no setting).</summary>
    public IReadOnlyList<SettingRow> RealisedRows()
    {
        var rows = new List<SettingRow>();
        Collect(this, rows);
        return rows;
    }

    /// <summary>The realised row of <paramref name="vm"/>, or null.</summary>
    public SettingRow? RowOf(SettingViewModel vm) => RealisedRows().FirstOrDefault(r => ReferenceEquals(r.Setting, vm));

    private static void Collect(DependencyObject d, List<SettingRow> rows)
    {
        int n = VisualTreeHelper.GetChildrenCount(d);
        for (int i = 0; i < n; i++)
        {
            DependencyObject child = VisualTreeHelper.GetChild(d, i);
            if (child is SettingRow row)
            {
                if (row.Setting is not null)
                {
                    rows.Add(row);
                }
            }
            else
            {
                Collect(child, rows);
            }
        }
    }

    private bool Advanced => panel?.Tier == Tier.Advanced;

    private void OnPanelChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(SettingsPanelViewModel.Tier))
        {
            bool advanced = Advanced;
            foreach (SettingRow row in RealisedRows())
            {
                row.IsAdvanced = advanced;
            }
        }
    }

    private void OnRowPrepared(ItemsRepeater sender, ItemsRepeaterElementPreparedEventArgs args)
    {
        if (args.Element is SettingRow row)
        {
            row.IsAdvanced = Advanced;
        }
    }

    /// <summary>A row going back to the repeater's pool lets go of its setting.</summary>
#pragma warning disable CA1822 // XAML hooks it up on this instance.
    private void OnRowClearing(ItemsRepeater sender, ItemsRepeaterElementClearingEventArgs args)
    {
        if (args.Element is SettingRow row)
        {
            row.Setting = null;
        }
    }
#pragma warning restore CA1822

    private void OnBookmarksHostLoaded(object sender, RoutedEventArgs e)
    {
        if (sender is ContentControl host && host.Visibility == Visibility.Visible)
        {
            bookmarksHost = host;
            UpdateBookmarksHost();
        }
    }

    private void UpdateBookmarksHost()
    {
        if (bookmarksHost is null)
        {
            return;
        }

        bookmarksPlaceholder ??= new TextBlock
        {
            Margin = new Thickness(12, 4, 12, 8),
            TextWrapping = TextWrapping.Wrap,
            Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
            Text = "Your bookmarks will appear here.",
        };
        bookmarksHost.Content = bookmarksContent ?? bookmarksPlaceholder;
    }

    private void OnDragItemsStarting(object sender, DragItemsStartingEventArgs e)
    {
        dragFrom = e.Items.Count == 1 && e.Items[0] is SectionViewModel s ? panel.Sections.IndexOf(s) : -1;
    }

    /// <summary>
    /// The list has already moved the section in the collection; put it back and move it through the view-model, which
    /// saves the order.
    /// </summary>
    private void OnDragItemsCompleted(ListViewBase sender, DragItemsCompletedEventArgs args)
    {
        int from = dragFrom;
        dragFrom = -1;
        if (from < 0 || args.Items.Count != 1 || args.Items[0] is not SectionViewModel s)
        {
            return;
        }

        int to = panel.Sections.IndexOf(s);
        if (to < 0 || to == from)
        {
            return;
        }

        panel.Sections.Move(to, from);
        panel.MoveSection(from, to);
    }

    private void OnRevealRequested(SettingViewModel vm) => _ = RevealAsync(vm);

    /// <summary>Waits (up to about 1 s) for the row to be realised and laid out after its section expanded, then reveals it.</summary>
    private async Task RevealAsync(SettingViewModel vm)
    {
        for (int i = 0; i < RevealAttempts; i++)
        {
            if (RowOf(vm) is { ActualHeight: > 0 } row)
            {
                row.StartBringIntoView(new BringIntoViewOptions { AnimationDesired = true, VerticalAlignmentRatio = 0.3 });
                row.FocusControl();
                row.Flash();
                return;
            }

            await Task.Delay(RevealPoll).ConfigureAwait(true);
        }
    }
}
