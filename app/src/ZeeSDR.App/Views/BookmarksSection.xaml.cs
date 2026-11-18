// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Specialized;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Windows.System;
using ZeeSDR.Shell.Text;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.App.Views;

/// <summary>
/// The bookmark list in the side panel's Bookmarks section. It shows <see cref="BookmarksViewModel.All"/> (every list,
/// also those hidden on the waterfall, so no bookmark is ever out of reach). UI thread only.
/// </summary>
public sealed partial class BookmarksSection : UserControl
{
    private BookmarksViewModel? vm;
    private Bookmark? menuItem;

    public BookmarksSection()
    {
        InitializeComponent();
    }

    /// <summary>A failed tune is logged here (the view-model reports it in the status bar).</summary>
    public Action<string>? Log { get; set; }

    public BookmarksViewModel? ViewModel
    {
        get => vm;
        set
        {
            if (vm is not null)
            {
                vm.All.CollectionChanged -= OnItemsChanged;
            }

            vm = value;
            Rows.ItemsSource = vm?.All;
            if (vm is not null)
            {
                vm.All.CollectionChanged += OnItemsChanged;
            }

            UpdateEmpty();
        }
    }

    /// <summary>The line under a bookmark's name: <c>100.3 MHz · WFM</c>, and its list when that isn't the general one.</summary>
    public static string Detail(double frequencyHz, string? mode, string? list)
    {
        string s = FrequencyText.Short(frequencyHz);
        if (!string.IsNullOrEmpty(mode))
        {
            s += " · " + mode;
        }

        if (!string.IsNullOrEmpty(list) && !string.Equals(list, "General", StringComparison.Ordinal))
        {
            s += " · " + list;
        }

        return s;
    }

    private void OnItemsChanged(object? sender, NotifyCollectionChangedEventArgs e) => UpdateEmpty();

    private void UpdateEmpty()
    {
        bool empty = vm is null || vm.All.Count == 0;
        EmptyText.Visibility = empty ? Visibility.Visible : Visibility.Collapsed;
        Rows.Visibility = empty ? Visibility.Collapsed : Visibility.Visible;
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

    /// <summary>The row's name for screen readers and UI Automation: the bookmark's name, then where it is.</summary>
#pragma warning disable CA1822 // XAML hooks it up on this instance.
    private void OnContainerContentChanging(ListViewBase sender, ContainerContentChangingEventArgs args)
    {
        if (args.Item is Bookmark b)
        {
            AutomationProperties.SetName(args.ItemContainer, b.Name + ", " + Detail(b.FrequencyHz, b.Mode, b.List));
        }
    }
#pragma warning restore CA1822

    /// <summary>A bookmark was removed: the window offers Undo (re-adding this bookmark).</summary>
    public event Action<Bookmark>? Removed;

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

    private void OnRemoveClick(object sender, RoutedEventArgs e)
    {
        if (menuItem is { } b)
        {
            Remove(b);
        }

        menuItem = null;
    }

    private void Remove(Bookmark b)
    {
        int index = vm?.All.IndexOf(b) ?? -1;
        vm?.RemoveCommand.Execute(b);
        Removed?.Invoke(b);

        // The focus stays in the list, on the row that took the removed one's place.
        if (vm is { All.Count: > 0 } && index >= 0 && Rows.ContainerFromIndex(Math.Min(index, vm.All.Count - 1)) is ListViewItem next)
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
