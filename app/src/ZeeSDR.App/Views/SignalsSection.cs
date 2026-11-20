// SPDX-License-Identifier: GPL-3.0-or-later

using System.Collections.Specialized;
using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using ZeeSDR.App.Services;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>
/// The Signals section (Phase 5a Task 11, P16), above the finder's own settings: the Find signals toggle with the
/// signal count (a polite live region, which the view-model changes at most every 5 s), Next and Previous, the sentence
/// of the off or empty list, and one row per found signal (its text, Tune, Bookmark), nearest the tuned frequency first.
/// Built in code; UI thread only. The rows are rebuilt at most once per dispatcher turn, and the focus stays on the same
/// signal's button across a rebuild.
/// </summary>
public sealed class SignalsSection : UserControl
{
    private readonly SignalsViewModel vm;
    private readonly HelpPack help;
    private readonly Button toggle = new() { HorizontalAlignment = HorizontalAlignment.Left };
    private readonly TextBlock count = new() { FontSize = Services.TextScale.Caption };
    private readonly TextBlock explain = new() { TextWrapping = TextWrapping.Wrap };
    private readonly StackPanel list = new() { Spacing = 4 };
    private bool rebuildQueued;

    public SignalsSection(SignalsViewModel vm)
    {
        this.vm = vm ?? throw new ArgumentNullException(nameof(vm));
        help = vm.Help;
        var secondary = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];
        count.Foreground = secondary;
        explain.Foreground = secondary;

        AutomationProperties.SetAutomationId(this, AutomationIds.SignalsSection);
        AutomationProperties.SetName(this, help.Text(HelpKeys.SignalsTitle));
        AutomationProperties.SetAutomationId(list, AutomationIds.SignalsList);
        AutomationProperties.SetName(list, help.Text(HelpKeys.SignalsTitle));
        AutomationProperties.SetAutomationId(count, AutomationIds.SignalsCount);
        AutomationProperties.SetLiveSetting(count, Microsoft.UI.Xaml.Automation.Peers.AutomationLiveSetting.Polite);
        AutomationProperties.SetAutomationId(toggle, AutomationIds.SignalsSectionToggle);
        toggle.Command = vm.ToggleCommand;
        toggle.Style = (Style)Application.Current.Resources["AccentButtonStyle"];

        Button next = NavButton("", help.Text(HelpKeys.SignalsPaletteNext), AutomationIds.SignalsNext, vm.NextCommand); // Up
        Button previous = NavButton("", help.Text(HelpKeys.SignalsPalettePrevious), AutomationIds.SignalsPrevious, vm.PreviousCommand); // Down
        var nav = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 4, Children = { next, previous } };
        var top = new Grid { ColumnSpacing = 8 };
        top.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        top.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        top.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        top.Children.Add(toggle);
        Grid.SetColumn(count, 1);
        count.VerticalAlignment = VerticalAlignment.Center;
        top.Children.Add(count);
        Grid.SetColumn(nav, 2);
        top.Children.Add(nav);

        Content = new StackPanel
        {
            Margin = new Thickness(12, 4, 12, 8),
            Spacing = 6,
            Children =
            {
                new TextBlock { Text = help.Text(HelpKeys.SignalsSectionHelp), TextWrapping = TextWrapping.Wrap, FontSize = Services.TextScale.Caption, Foreground = secondary },
                top, explain, list,
            },
        };

        vm.PropertyChanged += OnChanged;
        vm.Items.CollectionChanged += OnItemsChanged;
        Loaded += (_, _) =>
        {
            ShowState();
            Rebuild();
        };
        ShowState();
    }

    private static Button NavButton(string glyph, string name, string id, System.Windows.Input.ICommand command)
    {
        var b = new Button { Content = new FontIcon { Glyph = glyph, FontSize = 14 }, Width = 36, Height = 32, Padding = new Thickness(0), Command = command };
        ToolTipService.SetToolTip(b, name);
        AutomationProperties.SetName(b, name);
        AutomationProperties.SetAutomationId(b, id);
        return b;
    }

    private void OnChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (!UiLifetime.IsClosed)
        {
            ShowState();
        }
    }

    private void ShowState()
    {
        toggle.Content = vm.ToggleText;
        AutomationProperties.SetName(toggle, vm.ToggleText);
        count.Text = vm.IsOn ? vm.CountText : "";
        AutomationProperties.SetName(count, count.Text);
        count.Visibility = count.Text.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
        explain.Text = vm.ExplainText;
        explain.Visibility = explain.Text.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
    }

    private void OnItemsChanged(object? sender, NotifyCollectionChangedEventArgs e)
    {
        if (rebuildQueued || UiLifetime.IsClosed)
        {
            return;
        }

        rebuildQueued = true; // Clear() then Add() x n is one rebuild
        if (!DispatcherQueue.TryEnqueue(() =>
        {
            rebuildQueued = false;
            if (!UiLifetime.IsClosed)
            {
                Rebuild();
            }
        }))
        {
            rebuildQueued = false;
        }
    }

    private void Rebuild()
    {
        string? focusId = FocusedRowButtonId();
        list.Children.Clear();
        Button? refocus = null;
        foreach (SignalItemViewModel item in vm.Items)
        {
            list.Children.Add(Row(item, out Button tune, out Button bookmark));
            if (focusId == AutomationProperties.GetAutomationId(tune))
            {
                refocus = tune;
            }
            else if (focusId == AutomationProperties.GetAutomationId(bookmark))
            {
                refocus = bookmark;
            }
        }

        ShowState();
        refocus?.Focus(FocusState.Programmatic);
    }

    private string? FocusedRowButtonId()
    {
        if (XamlRoot is null || FocusManager.GetFocusedElement(XamlRoot) is not Button b)
        {
            return null;
        }

        string id = AutomationProperties.GetAutomationId(b);
        return id.StartsWith("SignalTune:", StringComparison.Ordinal) || id.StartsWith("SignalBookmark:", StringComparison.Ordinal) ? id : null;
    }

    private Grid Row(SignalItemViewModel item, out Button tune, out Button bookmark)
    {
        var text = new TextBlock { Text = item.Text, TextWrapping = TextWrapping.Wrap, VerticalAlignment = VerticalAlignment.Center };
        string full = item.Name is { Length: > 0 } n ? n + ", " + item.Text : item.Text;
        AutomationProperties.SetName(text, full);
        if (!item.IsActive)
        {
            text.Opacity = 0.6; // a signal that stopped, kept for a few seconds
        }

        tune = new Button { Content = help.Text(HelpKeys.SignalsTune), Padding = new Thickness(10, 4, 10, 4) };
        string tuneName = help.Text(HelpKeys.SignalsTune) + " " + item.FrequencyText;
        AutomationProperties.SetName(tune, tuneName);
        AutomationProperties.SetAutomationId(tune, AutomationIds.SignalTune(item.Id));
        SignalItemViewModel row = item;
        tune.Click += (_, _) =>
        {
            if (!UiLifetime.IsClosed)
            {
                _ = vm.TuneCommand.ExecuteAsync(row);
            }
        };

        bookmark = new Button { Content = new FontIcon { Glyph = "", FontSize = 14 }, Width = 36, Height = 32, Padding = new Thickness(0) };
        string bookmarkName = help.Text(HelpKeys.SignalsBookmark) + " " + item.FrequencyText;
        AutomationProperties.SetName(bookmark, bookmarkName);
        ToolTipService.SetToolTip(bookmark, bookmarkName);
        AutomationProperties.SetAutomationId(bookmark, AutomationIds.SignalBookmark(item.Id));
        bookmark.Click += (_, _) =>
        {
            if (!UiLifetime.IsClosed)
            {
                vm.BookmarkCommand.Execute(row);
            }
        };

        var buttons = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 4, VerticalAlignment = VerticalAlignment.Center, Children = { tune, bookmark } };
        var grid = new Grid { ColumnSpacing = 8 };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        grid.Children.Add(text);
        Grid.SetColumn(buttons, 1);
        grid.Children.Add(buttons);
        return grid;
    }
}
