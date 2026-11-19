// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Specialized;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>
/// "Manage lists": each list with its name (rename on Enter or when the box loses the focus), colour, a waterfall
/// toggle and Delete, which asks first in a flyout naming how many bookmarks go with it (a second dialog can't open).
/// Opened through <c>DialogGate</c>; the caller disposes the view-model. UI thread only.
/// </summary>
public sealed class BookmarkListsDialog : ContentDialog
{
    private readonly BookmarkListsViewModel vm;
    private readonly StackPanel rows = new() { Spacing = 8 };
    private readonly TextBlock error = new() { TextWrapping = TextWrapping.Wrap };

    public BookmarkListsDialog(BookmarkListsViewModel vm)
    {
        this.vm = vm ?? throw new ArgumentNullException(nameof(vm));
        Title = "Manage lists";
        CloseButtonText = "Done";
        AutomationProperties.SetAutomationId(this, AutomationIds.BookmarkListsDialog);
        error.Foreground = (Brush)Application.Current.Resources["SystemFillColorCriticalBrush"];
        Content = new ScrollViewer { Content = new StackPanel { Spacing = 8, MinWidth = 360, Children = { rows, error } }, MaxHeight = 420 };
        vm.Lists.CollectionChanged += OnListsChanged;
        Closed += (_, _) => vm.Lists.CollectionChanged -= OnListsChanged;
        Build();
    }

    private void OnListsChanged(object? sender, NotifyCollectionChangedEventArgs e) => Build();

    private void Build()
    {
        rows.Children.Clear();
        if (vm.Lists.Count == 0)
        {
            rows.Children.Add(new TextBlock { Text = "You have no lists yet.", Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"] });
        }

        foreach (BookmarkListItem l in vm.Lists)
        {
            rows.Children.Add(Row(l));
        }
    }

    private Grid Row(BookmarkListItem l)
    {
        var g = new Grid { ColumnSpacing = 6 };
        foreach (GridLength w in new[] { new GridLength(1, GridUnitType.Star), GridLength.Auto, GridLength.Auto, GridLength.Auto })
        {
            g.ColumnDefinitions.Add(new ColumnDefinition { Width = w });
        }

        var name = new TextBox { Text = l.Name, VerticalAlignment = VerticalAlignment.Center };
        AutomationProperties.SetName(name, $"Name of the list {l.Name} ({l.Count} bookmarks)");
        void Rename()
        {
            if (!string.Equals(name.Text, l.Name, StringComparison.Ordinal))
            {
                if (!vm.Rename(l.Name, name.Text))
                {
                    name.Text = l.Name;
                }

                error.Text = vm.Error ?? "";
            }
        }

        name.LostFocus += (_, _) => Rename();
        name.KeyDown += (_, e) =>
        {
            if (e.Key == Windows.System.VirtualKey.Enter)
            {
                e.Handled = true;
                Rename();
            }
        };

        var colour = new Button { Padding = new Thickness(6), Content = new Ellipse { Width = 14, Height = 14, Fill = BookmarksSection.Brush(l.Color) } };
        AutomationProperties.SetName(colour, $"Colour of {l.Name}");
        ToolTipService.SetToolTip(colour, "The colour of this list's labels on the waterfall");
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
                vm.SetColor(l.Name, chosen);
            };
            swatches.Children.Add(s);
        }

        colour.Flyout = colourFlyout;
        Grid.SetColumn(colour, 1);

        var shown = new ToggleButton { IsChecked = l.Shown, Padding = new Thickness(6), Content = new FontIcon { Glyph = l.Shown ? "" : "", FontSize = 14 } };
        AutomationProperties.SetName(shown, $"Show {l.Name} on the waterfall");
        ToolTipService.SetToolTip(shown, l.Shown ? "Shown on the waterfall. Click to hide it." : "Hidden on the waterfall. Click to show it.");
        shown.Click += (_, _) => vm.SetShown(l.Name, shown.IsChecked == true);
        Grid.SetColumn(shown, 2);

        var delete = new Button { Padding = new Thickness(6), Content = new FontIcon { Glyph = "", FontSize = 14 } };
        AutomationProperties.SetName(delete, $"Delete {l.Name}");
        var confirm = new Button { Content = "Delete" };
        var flyout = new Flyout
        {
            Content = new StackPanel
            {
                Spacing = 8,
                MaxWidth = 280,
                Children = { new TextBlock { Text = vm.DeleteConfirmation(l.Name), TextWrapping = TextWrapping.Wrap }, confirm },
            },
        };
        confirm.Click += (_, _) =>
        {
            flyout.Hide();
            vm.Delete(l.Name);
        };
        delete.Flyout = flyout;
        Grid.SetColumn(delete, 3);

        g.Children.Add(name);
        g.Children.Add(colour);
        g.Children.Add(shown);
        g.Children.Add(delete);
        return g;
    }
}
