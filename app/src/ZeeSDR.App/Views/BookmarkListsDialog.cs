// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Specialized;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>
/// "Manage lists": each list with its name (rename on Enter or when the box loses the focus), colour, a waterfall
/// toggle and Delete, which asks first in a flyout naming how many bookmarks go with it (a second dialog can't open).
/// A store change updates the rows in place: rebuilding them would destroy the box or button just clicked (review
/// minor 9). Opened through <c>DialogGate</c>; the caller disposes the view-model. UI thread only.
/// </summary>
public sealed class BookmarkListsDialog : ContentDialog
{
    private readonly BookmarkListsViewModel vm;
    private readonly StackPanel rows = new() { Spacing = 8 };
    private readonly TextBlock empty = new() { Text = Localization.S.Text(HelpKeys.ListsNone) };
    private readonly TextBlock error = new() { TextWrapping = TextWrapping.Wrap };
    private readonly List<Row> shown = [];

    public BookmarkListsDialog(BookmarkListsViewModel vm)
    {
        this.vm = vm ?? throw new ArgumentNullException(nameof(vm));
        Title = Localization.S.Text(HelpKeys.ListsTitle);
        CloseButtonText = Localization.S.Text(HelpKeys.CommonDone);
        AutomationProperties.SetAutomationId(this, AutomationIds.BookmarkListsDialog);
        error.Foreground = (Brush)Application.Current.Resources["SystemFillColorCriticalBrush"];
        empty.Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];
        Content = new ScrollViewer { Content = new StackPanel { Spacing = 8, MinWidth = 360, Children = { rows, error } }, MaxHeight = 420 };
        vm.Lists.CollectionChanged += OnListsChanged;
        Closed += (_, _) => vm.Lists.CollectionChanged -= OnListsChanged;
        Sync();
    }

    private void OnListsChanged(object? sender, NotifyCollectionChangedEventArgs e) => Sync();

    /// <summary>One row per list, by position: existing rows are updated, extra rows added or removed at the end.</summary>
    private void Sync()
    {
        for (int i = 0; i < vm.Lists.Count; i++)
        {
            if (i < shown.Count)
            {
                shown[i].Update(vm.Lists[i]);
            }
            else
            {
                var r = new Row(this, vm.Lists[i]);
                shown.Add(r);
                rows.Children.Add(r.Root);
            }
        }

        while (shown.Count > vm.Lists.Count)
        {
            rows.Children.Remove(shown[^1].Root);
            shown.RemoveAt(shown.Count - 1);
        }

        if (vm.Lists.Count == 0 && !rows.Children.Contains(empty))
        {
            rows.Children.Add(empty);
        }
        else if (vm.Lists.Count > 0)
        {
            rows.Children.Remove(empty);
        }
    }

    /// <summary>A list's row. Its handlers read <see cref="item"/>, which follows the store (a rename, a colour).</summary>
    private sealed class Row
    {
        private readonly BookmarkListsDialog owner;
        private readonly TextBox name = new() { VerticalAlignment = VerticalAlignment.Center };
        private readonly Ellipse colourDot = new() { Width = 14, Height = 14 };
        private readonly Button colour = new() { Padding = new Thickness(6) };
        private readonly ToggleButton shownToggle = new() { Padding = new Thickness(6) };
        private readonly FontIcon shownGlyph = new() { FontSize = 14 };
        private readonly Button delete = new() { Padding = new Thickness(6), Content = new FontIcon { Glyph = "", FontSize = 14 } };
        private readonly TextBlock confirmText = new() { TextWrapping = TextWrapping.Wrap };
        private BookmarkListItem item;

        public Row(BookmarkListsDialog owner, BookmarkListItem item)
        {
            this.owner = owner;
            this.item = item;
            Root = new Grid { ColumnSpacing = 6 };
            foreach (GridLength w in new[] { new GridLength(1, GridUnitType.Star), GridLength.Auto, GridLength.Auto, GridLength.Auto })
            {
                Root.ColumnDefinitions.Add(new ColumnDefinition { Width = w });
            }

            name.LostFocus += (_, _) => Rename();
            name.KeyDown += OnNameKey;

            colour.Content = colourDot;
            ToolTipService.SetToolTip(colour, Localization.S.Text(HelpKeys.ListsColourTip));
            var swatches = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 4 };
            var colourFlyout = new Flyout { Content = swatches };
            foreach (string c in BookmarkListsViewModel.Colors)
            {
                var s = new Button { Padding = new Thickness(6), Content = new Ellipse { Width = 16, Height = 16, Fill = BookmarksSection.Brush(c) } };
                AutomationProperties.SetName(s, c);
                string chosen = c;
                s.Click += (_, _) =>
                {
                    colourFlyout.Hide();
                    owner.vm.SetColor(this.item.Name, chosen);
                };
                swatches.Children.Add(s);
            }

            colour.Flyout = colourFlyout;
            Grid.SetColumn(colour, 1);

            shownToggle.Content = shownGlyph;
            shownToggle.Click += (_, _) => owner.vm.SetShown(this.item.Name, shownToggle.IsChecked == true);
            Grid.SetColumn(shownToggle, 2);

            var confirm = new Button { Content = Localization.S.Text(HelpKeys.CommonDelete) };
            var flyout = new Flyout { Content = new StackPanel { Spacing = 8, MaxWidth = 280, Children = { confirmText, confirm } } };
            flyout.Opening += (_, _) => confirmText.Text = owner.vm.DeleteConfirmation(this.item.Name);
            confirm.Click += (_, _) =>
            {
                flyout.Hide();
                owner.vm.Delete(this.item.Name);
            };
            delete.Flyout = flyout;
            Grid.SetColumn(delete, 3);

            Root.Children.Add(name);
            Root.Children.Add(colour);
            Root.Children.Add(shownToggle);
            Root.Children.Add(delete);
            Update(item, force: true);
        }

        public Grid Root { get; }

        public void Update(BookmarkListItem now, bool force = false)
        {
            if (!force && now == item)
            {
                return;
            }

            item = now;
            if (force || name.FocusState == FocusState.Unfocused)
            {
                name.Text = now.Name; // never under the user's typing
            }

            AutomationProperties.SetName(name, Localization.S.Fill(HelpKeys.ListsNameOf, ("name", now.Name), ("n", now.Count.ToString(System.Globalization.CultureInfo.InvariantCulture))));
            colourDot.Fill = BookmarksSection.Brush(now.Color);
            AutomationProperties.SetName(colour, Localization.S.Fill(HelpKeys.ListsColourOf, ("name", now.Name)));
            shownToggle.IsChecked = now.Shown;
            shownGlyph.Glyph = now.Shown ? "" : "";
            AutomationProperties.SetName(shownToggle, Localization.S.Fill(HelpKeys.ListsShowOn, ("name", now.Name)));
            ToolTipService.SetToolTip(shownToggle, Localization.S.Text(now.Shown ? HelpKeys.ListsShownTip : HelpKeys.ListsHiddenTip));
            AutomationProperties.SetName(delete, Localization.S.Fill(HelpKeys.ListsDeleteName, ("name", now.Name)));
        }

        private void OnNameKey(object sender, KeyRoutedEventArgs e)
        {
            if (e.Key == Windows.System.VirtualKey.Enter)
            {
                e.Handled = true;
                Rename();
            }
        }

        private void Rename()
        {
            if (string.Equals(name.Text, item.Name, StringComparison.Ordinal))
            {
                return;
            }

            if (!owner.vm.Rename(item.Name, name.Text))
            {
                name.Text = item.Name;
            }

            owner.error.Text = owner.vm.Error ?? "";
        }
    }
}
