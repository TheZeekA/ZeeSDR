// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Specialized;
using System.ComponentModel;
using Microsoft.UI;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using Windows.System;
using ZeeSDR.Shell.Bookmarks;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Text;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.App.Views;

/// <summary>
/// The Bookmarks section of the side panel. It shows <see cref="BookmarksViewModel.Rows"/> (the picked list, or every
/// list including those hidden on the waterfall, filtered by the search). Dialogs and file pickers are the window's:
/// the section asks the view-model, which raises its requests. UI thread only.
/// </summary>
public sealed partial class BookmarksSection : UserControl
{
    private static string AllLists => Localization.S.Text(HelpKeys.BookmarksAllLists);
    private const string DefaultColor = "#22D3EE";

    private BookmarksViewModel? vm;
    private Bookmark? menuItem;
    private bool syncing;

    public BookmarksSection()
    {
        InitializeComponent();
    }

    /// <summary>A failed tune is logged here (the view-model reports it in the status bar).</summary>
    public Action<string>? Log { get; set; }

    /// <summary>Export in a format (the window shows the save picker). Set by the window.</summary>
    public Func<BookmarkFileFormat, Task>? ExportAs { get; set; }

    /// <summary>A bookmark was removed: the window offers Undo (re-adding this bookmark).</summary>
    public event Action<Bookmark>? Removed;

    public BookmarksViewModel? ViewModel
    {
        get => vm;
        set
        {
            if (vm is not null)
            {
                vm.All.CollectionChanged -= OnItemsChanged;
                vm.Rows.CollectionChanged -= OnItemsChanged;
                vm.Lists.CollectionChanged -= OnListsChanged;
                vm.PropertyChanged -= OnVmChanged;
            }

            vm = value;
            Rows.ItemsSource = vm?.Rows;
            if (vm is not null)
            {
                vm.All.CollectionChanged += OnItemsChanged;
                vm.Rows.CollectionChanged += OnItemsChanged;
                vm.Lists.CollectionChanged += OnListsChanged;
                vm.PropertyChanged += OnVmChanged;
            }

            SyncLists();
            SyncOffer();
            UpdateEmpty();
        }
    }

    /// <summary>The line under a bookmark's name: <c>100.3 MHz · WFM</c>, and its list when that isn't the general one.</summary>
    public static string Detail(double frequencyHz, string? mode, string? list)
    {
        string s = FrequencyText.Short(frequencyHz, UiFormat.Culture);
        if (!string.IsNullOrEmpty(mode))
        {
            s = Localization.S.Fill(HelpKeys.BookmarksDetailMode, ("detail", s), ("mode", mode));
        }

        if (!string.IsNullOrEmpty(list) && !string.Equals(list, "General", StringComparison.Ordinal))
        {
            s = Localization.S.Fill(HelpKeys.BookmarksDetailList, ("detail", s), ("list", list));
        }

        return s;
    }

    /// <summary>A <c>#RRGGBB</c> colour as a brush (Signal cyan when it isn't one).</summary>
    internal static SolidColorBrush Brush(string? hex)
    {
        string h = hex is { Length: 7 } && hex[0] == '#' ? hex : DefaultColor;
        try
        {
            byte r = Convert.ToByte(h.Substring(1, 2), 16), g = Convert.ToByte(h.Substring(3, 2), 16), b = Convert.ToByte(h.Substring(5, 2), 16);
            return new SolidColorBrush(ColorHelper.FromArgb(255, r, g, b));
        }
        catch (FormatException)
        {
            return new SolidColorBrush(ColorHelper.FromArgb(255, 0x22, 0xD3, 0xEE));
        }
    }

    private void OnItemsChanged(object? sender, NotifyCollectionChangedEventArgs e) => UpdateEmpty();

    private void OnListsChanged(object? sender, NotifyCollectionChangedEventArgs e) => SyncLists();

    private void OnVmChanged(object? sender, PropertyChangedEventArgs e)
    {
        switch (e.PropertyName)
        {
            case nameof(BookmarksViewModel.SelectedList):
                SyncLists();
                break;
            case nameof(BookmarksViewModel.ShowStarterOffer):
            case nameof(BookmarksViewModel.StarterOffer):
                SyncOffer();
                break;
        }
    }

    private void UpdateEmpty()
    {
        bool empty = vm is null || vm.All.Count == 0;
        bool noMatch = !empty && vm!.Rows.Count == 0;
        EmptyText.Visibility = empty ? Visibility.Visible : Visibility.Collapsed;
        NoMatchText.Visibility = noMatch ? Visibility.Visible : Visibility.Collapsed;
        Rows.Visibility = empty || noMatch ? Visibility.Collapsed : Visibility.Visible;
    }

    /// <summary>The picker shows "All lists" and every list; the eye shows the picked list's waterfall state.</summary>
    private void SyncLists()
    {
        syncing = true;
        try
        {
            var names = new List<string> { AllLists };
            if (vm is not null)
            {
                names.AddRange(vm.Lists.Select(l => l.Name));
            }

            if (ListPicker.Items.Count != names.Count || !ListPicker.Items.Cast<object>().Select(o => o as string).SequenceEqual(names))
            {
                ListPicker.Items.Clear();
                foreach (string n in names)
                {
                    ListPicker.Items.Add(n);
                }
            }

            int index = vm?.SelectedList is { } sel ? names.FindIndex(n => string.Equals(n, sel, StringComparison.OrdinalIgnoreCase)) : 0;
            ListPicker.SelectedIndex = Math.Max(0, index);
            BookmarkListItem? picked = vm?.SelectedList is { } s2 ? vm.Lists.FirstOrDefault(l => string.Equals(l.Name, s2, StringComparison.OrdinalIgnoreCase)) : null;
            ShownToggle.IsEnabled = picked is not null;
            ShownToggle.IsChecked = picked?.Shown ?? false;
            ShownGlyph.Glyph = picked is { Shown: false } ? "" : "";
            string tip = picked is null ? "Pick a list to show or hide it on the waterfall"
                : picked.Shown ? $"‘{picked.Name}’ shows on the waterfall. Click to hide it." : $"‘{picked.Name}’ is hidden on the waterfall. Click to show it.";
            ToolTipService.SetToolTip(ShownToggle, tip);
            AutomationProperties.SetHelpText(ShownToggle, tip);
        }
        finally
        {
            syncing = false;
        }
    }

    private void SyncOffer()
    {
        StarterOffer.Visibility = vm is { ShowStarterOffer: true } ? Visibility.Visible : Visibility.Collapsed;
        StarterButtons.Children.Clear();
        if (vm is not { ShowStarterOffer: true })
        {
            return;
        }

        foreach (StarterList s in vm.StarterOffer)
        {
            var b = new Button { Content = new TextBlock { Text = s.Title, TextWrapping = TextWrapping.Wrap }, HorizontalAlignment = HorizontalAlignment.Stretch, HorizontalContentAlignment = HorizontalAlignment.Left };
            ToolTipService.SetToolTip(b, s.Description);
            AutomationProperties.SetName(b, Localization.S.Fill(HelpKeys.StarterListsAddName, ("title", s.Title)));
            StarterList chosen = s;
            b.Click += (_, _) => vm?.AddStarterCommand.Execute(chosen);
            StarterButtons.Children.Add(b);
        }
    }

    private void OnListPicked(object sender, SelectionChangedEventArgs e)
    {
        if (syncing || vm is null)
        {
            return;
        }

        vm.SelectedList = ListPicker.SelectedItem is string s && s != AllLists ? s : null;
    }

    private void OnShownClick(object sender, RoutedEventArgs e)
    {
        if (vm?.SelectedList is { } list)
        {
            vm.ToggleShownCommand.Execute(list);
        }

        SyncLists();
    }

    private void OnSearchChanged(object sender, TextChangedEventArgs e)
    {
        if (vm is not null)
        {
            vm.SearchText = Search.Text;
        }
    }

    private async void OnItemClick(object sender, ItemClickEventArgs e)
    {
        if (vm is null || e.ClickedItem is not Bookmark b)
        {
            return;
        }

        try
        {
            await vm.TuneCommand.ExecuteAsync(b).ConfigureAwait(true);
        }
#pragma warning disable CA1031 // A failed tune is reported by the view-model; this only guards the UI.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            Log?.Invoke("bookmark tune failed: " + ex.Message);
        }
    }

    private void OnAddClick(object sender, RoutedEventArgs e) => vm?.AddCurrentCommand.Execute(null);

    private void OnImportClick(object sender, RoutedEventArgs e) => vm?.RequestImport();

    private async void OnExportClick(object sender, RoutedEventArgs e)
    {
        BookmarkFileFormat format = ((sender as FrameworkElement)?.Tag as string) switch
        {
            "sdrpp" => BookmarkFileFormat.SdrppFrequencyManager,
            "zeesdr" => BookmarkFileFormat.ZeeSdr,
            _ => BookmarkFileFormat.Csv,
        };
        try
        {
            if (ExportAs is { } export)
            {
                await export(format).ConfigureAwait(true);
            }
        }
#pragma warning disable CA1031 // The export reports its own failures; this only guards the UI.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            Log?.Invoke("bookmark export failed: " + ex.Message);
        }
    }

    private void OnManageClick(object sender, RoutedEventArgs e) => vm?.RequestManageLists();

    private void OnStarterMoreClick(object sender, RoutedEventArgs e) => vm?.RequestStarterLists();

    private void OnStarterDismissClick(object sender, RoutedEventArgs e) => vm?.DismissStarterOfferCommand.Execute(null);

    private void OnFindStationsClick(object sender, RoutedEventArgs e) => vm?.RequestFindStations();

    /// <summary>The row's name for screen readers and UI Automation (the bookmark's name, then where it is), and its list's colour dot.</summary>
    private void OnContainerContentChanging(ListViewBase sender, ContainerContentChangingEventArgs args)
    {
        if (args.Item is not Bookmark b)
        {
            return;
        }

        AutomationProperties.SetName(args.ItemContainer, b.Name + ", " + Detail(b.FrequencyHz, b.Mode, b.List));
        if (args.ItemContainer.ContentTemplateRoot is Grid g && g.Children.OfType<Ellipse>().FirstOrDefault() is { } dot)
        {
            string? color = vm?.Lists.FirstOrDefault(l => string.Equals(l.Name, b.List, StringComparison.OrdinalIgnoreCase))?.Color;
            dot.Fill = Brush(color);
        }
    }

    /// <summary>Delete on a focused row removes that bookmark.</summary>
    private void OnRowsKeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (e.Key == VirtualKey.Delete && BookmarkOf(e.OriginalSource) is { } b)
        {
            e.Handled = true;
            Remove(b);
        }
    }

    /// <summary>Right-click, Shift+F10 or the Menu key on a row (raised on the row's container, bubbling here): the row's menu.</summary>
    private void OnRowsContextRequested(UIElement sender, ContextRequestedEventArgs args)
    {
        if (ContainerOf(args.OriginalSource) is not { } container || Rows.ItemFromContainer(container) is not Bookmark b)
        {
            return;
        }

        args.Handled = true;
        menuItem = b;
        var menu = (MenuFlyout)Resources["RowMenu"];
        if (args.TryGetPosition(container, out Windows.Foundation.Point at))
        {
            menu.ShowAt(container, at);
        }
        else
        {
            menu.ShowAt(container);
        }
    }

    private void OnEditClick(object sender, RoutedEventArgs e)
    {
        if (menuItem is { } b)
        {
            vm?.EditCommand.Execute(b);
        }

        menuItem = null;
    }

    private void OnRemoveClick(object sender, RoutedEventArgs e)
    {
        if (menuItem is { } b)
        {
            Remove(b);
        }

        menuItem = null;
    }

    private void OnShowListClick(object sender, RoutedEventArgs e)
    {
        if (menuItem is { } b && vm is not null)
        {
            vm.SelectedList = b.List;
        }

        menuItem = null;
    }

    private void Remove(Bookmark b)
    {
        int index = vm?.Rows.IndexOf(b) ?? -1;
        vm?.RemoveCommand.Execute(b);
        Removed?.Invoke(b);

        // The focus stays in the list, on the row that took the removed one's place.
        if (vm is { Rows.Count: > 0 } && index >= 0 && Rows.ContainerFromIndex(Math.Min(index, vm.Rows.Count - 1)) is ListViewItem next)
        {
            next.Focus(FocusState.Keyboard);
        }
    }

    private Bookmark? BookmarkOf(object? source) =>
        ContainerOf(source) is { } c ? Rows.ItemFromContainer(c) as Bookmark : null;

    /// <summary>The row container that holds <paramref name="source"/> (or is it).</summary>
    private ListViewItem? ContainerOf(object? source)
    {
        for (DependencyObject? d = source as DependencyObject; d is not null && !ReferenceEquals(d, Rows); d = VisualTreeHelper.GetParent(d))
        {
            if (d is ListViewItem item)
            {
                return item;
            }
        }

        return null;
    }
}
