// SPDX-License-Identifier: GPL-3.0-or-later

using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using ZeeSDR.App.Services;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Recording;
using ZeeSDR.Shell.Text;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>
/// The Recordings part of the Recorder section (P8, Task 12), above its settings: where recordings go with Open folder,
/// the raw-signal size estimate, and the newest recordings (name, frequency, length and size) with Play (its Windows
/// app) and, for a raw-signal recording, Play in ZeeSDR. Built in code; UI thread only.
/// </summary>
public sealed class RecordingsSection : UserControl
{
    private readonly RecorderViewModel vm;
    private readonly HelpPack help;
    private readonly TextBlock folder = new() { TextWrapping = TextWrapping.Wrap, FontSize = Services.TextScale.Caption };
    private readonly TextBlock estimate = new() { TextWrapping = TextWrapping.Wrap, FontSize = Services.TextScale.Caption };
    private readonly TextBlock empty = new() { TextWrapping = TextWrapping.Wrap };
    private readonly StackPanel list = new() { Spacing = 4 };

    public RecordingsSection(RecorderViewModel vm)
    {
        this.vm = vm ?? throw new ArgumentNullException(nameof(vm));
        help = vm.Help;
        var secondary = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];
        folder.Foreground = secondary;
        estimate.Foreground = secondary;
        empty.Foreground = secondary;
        empty.Text = help.Text(HelpKeys.RecordingsEmpty);
        AutomationProperties.SetAutomationId(list, AutomationIds.RecordingsList);
        AutomationProperties.SetName(list, help.Text(HelpKeys.RecordingsTitle));

        var open = new HyperlinkButton { Content = help.Text(HelpKeys.RecordingsOpenFolder), Padding = new Thickness(0), Command = vm.OpenFolderCommand };
        AutomationProperties.SetAutomationId(open, AutomationIds.RecordingsOpenFolder);
        Content = new StackPanel
        {
            Margin = new Thickness(12, 4, 12, 8),
            Spacing = 6,
            Children =
            {
                new TextBlock { Text = help.Text(HelpKeys.RecordingsTitle), Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"] },
                folder, open, estimate, empty, list,
            },
        };

        vm.PropertyChanged += OnChanged;
        vm.RecentRefreshed += OnRecent; // once per refresh (not once per row)
        Loaded += (_, _) =>
        {
            ShowFolder();
            ShowList();
            _ = vm.RefreshRecentAsync();
            _ = vm.RefreshEstimateAsync();
        };
    }

    private void OnChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (UiLifetime.IsClosed)
        {
            return;
        }

        if (e.PropertyName is nameof(RecorderViewModel.Folder))
        {
            ShowFolder();
            _ = vm.RefreshRecentAsync();
        }
        else if (e.PropertyName is nameof(RecorderViewModel.Mode))
        {
            ShowFolder();
            _ = vm.RefreshEstimateAsync();
        }
        else if (e.PropertyName is nameof(RecorderViewModel.EstimateText))
        {
            ShowFolder();
        }
        else if (e.PropertyName is nameof(RecorderViewModel.IsRecording))
        {
            ShowList(); // Play in ZeeSDR waits until the recording has stopped
        }
    }

    private void OnRecent()
    {
        if (!UiLifetime.IsClosed)
        {
            ShowList();
        }
    }

    private void ShowFolder()
    {
        folder.Text = help.Text(HelpKeys.RecordingsFolder).Replace("{folder}", vm.Folder, StringComparison.Ordinal);
        bool raw = vm.Mode == "baseband" && !string.IsNullOrEmpty(vm.EstimateText);
        estimate.Text = raw ? vm.EstimateText : "";
        estimate.Visibility = raw ? Visibility.Visible : Visibility.Collapsed;
    }

    private void ShowList()
    {
        list.Children.Clear();
        empty.Visibility = vm.Recent.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        foreach (RecordingFile f in vm.Recent)
        {
            list.Children.Add(Row(f));
        }
    }

    private Grid Row(RecordingFile f)
    {
        var parts = new List<string>();
        if (f.FrequencyHz is double hz)
        {
            parts.Add(FrequencyText.Short(hz, UiFormat.Culture));
        }

        if (f.Length is TimeSpan len)
        {
            parts.Add(len.TotalHours >= 1 ? len.ToString(@"h\:mm\:ss", System.Globalization.CultureInfo.InvariantCulture)
                : len.ToString(@"m\:ss", System.Globalization.CultureInfo.InvariantCulture));
        }

        parts.Add(RecorderViewModel.Size(f.Bytes));
        string kind = help.Text(f.Kind == RecordingKind.Baseband ? HelpKeys.RecordingsKindBaseband : HelpKeys.RecordingsKindAudio);
        var name = new TextBlock { Text = f.Name, TextTrimming = TextTrimming.CharacterEllipsis, TextWrapping = TextWrapping.NoWrap };
        ToolTipService.SetToolTip(name, f.Path);
        var detail = new TextBlock
        {
            Text = Localization.S.Fill(HelpKeys.RecordingsDetail, ("kind", kind), ("parts", parts.Skip(1).Aggregate(parts[0], (a, b) => Localization.S.Fill(HelpKeys.RecordingsPartsJoin, ("a", a), ("b", b))))),
            TextWrapping = TextWrapping.Wrap,
            FontSize = Services.TextScale.Caption,
            Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
        };
        var text = new StackPanel { Children = { name, detail } };
        AutomationProperties.SetName(text, f.Name + ", " + detail.Text);

        var buttons = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 4, VerticalAlignment = VerticalAlignment.Center };
        buttons.Children.Add(IconButton("", Localization.S.Fill(HelpKeys.RecordingsPlay, ("name", f.Name)), AutomationIds.RecordingPlay,
            () => vm.PlayCommand.Execute(f), f.Readable));
        if (f.Kind == RecordingKind.Baseband && f.Header is not null)
        {
            buttons.Children.Add(IconButton("", Localization.S.Fill(HelpKeys.RecordingsPlayInZeeSdr, ("name", f.Name)), AutomationIds.RecordingPlayInZeeSdr,
                () => _ = vm.PlayInZeeSdrCommand.ExecuteAsync(f), vm.PlayInZeeSdrCommand.CanExecute(f)));
        }

        var row = new Grid { ColumnSpacing = 8 };
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        row.Children.Add(text);
        Grid.SetColumn(buttons, 1);
        row.Children.Add(buttons);
        return row;
    }

    private static Button IconButton(string glyph, string name, string id, Action click, bool enabled)
    {
        var b = new Button
        {
            Content = new FontIcon { Glyph = glyph, FontSize = 14 },
            Width = 36,
            Height = 32,
            Padding = new Thickness(0),
            IsEnabled = enabled,
        };
        ToolTipService.SetToolTip(b, name);
        AutomationProperties.SetName(b, name);
        AutomationProperties.SetAutomationId(b, id);
        b.Click += (_, _) =>
        {
            if (!UiLifetime.IsClosed)
            {
                click();
            }
        };
        return b;
    }
}
