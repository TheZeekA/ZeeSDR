// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Specialized;
using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using ZeeSDR.App.Controls;
using ZeeSDR.App.Services;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>
/// The Satellites section (Phase 4c Task 7): the location, the orbit data banner with the opt-in update, the satellite list with
/// its honest decode flags, and the next passes with a countdown. Built in code from the view-model's help-pack texts; theme
/// brushes only (so high contrast follows the system); every control has a name and an automation id. UI thread only.
/// </summary>
public sealed class SatellitesSection : UserControl
{
    private readonly SatellitesViewModel vm;
    private readonly TextBox latitude = new() { MinWidth = 120 };
    private readonly TextBox longitude = new() { MinWidth = 120 };
    private readonly ComboBox cityBox = new() { HorizontalAlignment = HorizontalAlignment.Stretch };
    private readonly TextBlock locationError = new() { TextWrapping = TextWrapping.Wrap };
    private readonly TextBlock banner = new() { TextWrapping = TextWrapping.Wrap };
    private readonly TextBlock notice = new() { TextWrapping = TextWrapping.Wrap };
    private readonly Button update = new() { HorizontalAlignment = HorizontalAlignment.Left };
    private readonly TextBlock updateStatus = new() { TextWrapping = TextWrapping.Wrap };
    private readonly TextBlock empty = new() { TextWrapping = TextWrapping.Wrap };
    private readonly StackPanel satellites = new() { Spacing = 8 };
    private readonly StackPanel passes = new() { Spacing = 6 };
    private readonly SkyTrackView sky;
    private SatellitePassActions? actionsView;
    private readonly StackPanel details = new() { Spacing = 8, Margin = new Thickness(0, 2, 0, 6) };
    private readonly List<(PassRowViewModel Row, PropertyChangedEventHandler Handler)> subscriptions = [];
    private readonly Dictionary<PassRowViewModel, Button> passButtons = [];
    private bool rebuildQueued;
    private bool syncingCity;

    public SatellitesSection(SatellitesViewModel vm)
    {
        this.vm = vm ?? throw new ArgumentNullException(nameof(vm));
        sky = new SkyTrackView(vm);
        var secondary = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];
        double caption = TextScale.Caption;
        foreach (TextBlock t in new[] { banner, notice, updateStatus, empty, locationError })
        {
            t.FontSize = caption;
        }

        banner.Foreground = secondary;
        updateStatus.Foreground = secondary;
        empty.Foreground = secondary;
        notice.Foreground = (Brush)Application.Current.Resources["SystemFillColorCautionBrush"];
        locationError.Foreground = (Brush)Application.Current.Resources["SystemFillColorCriticalBrush"];

        AutomationProperties.SetAutomationId(this, AutomationIds.SatellitesSection);
        AutomationProperties.SetName(this, vm.Text(HelpKeys.SatellitesSectionName));
        Label(latitude, vm.Text(HelpKeys.SatellitesLatitude), AutomationIds.SatellitesLatitude);
        Label(longitude, vm.Text(HelpKeys.SatellitesLongitude), AutomationIds.SatellitesLongitude);
        latitude.Header = vm.Text(HelpKeys.SatellitesLatitude);
        longitude.Header = vm.Text(HelpKeys.SatellitesLongitude);
        Label(cityBox, vm.Text(HelpKeys.SatellitesPickCity), AutomationIds.SatellitesCity);
        cityBox.Header = vm.Text(HelpKeys.SatellitesPickCity);
        cityBox.DisplayMemberPath = nameof(CityChoice.Label);
        AutomationProperties.SetAutomationId(locationError, AutomationIds.SatellitesLocationError);
        AutomationProperties.SetAutomationId(banner, AutomationIds.SatellitesBanner);
        AutomationProperties.SetAutomationId(notice, AutomationIds.SatellitesNotice);
        AutomationProperties.SetAutomationId(updateStatus, AutomationIds.SatellitesUpdateStatus);
        AutomationProperties.SetLiveSetting(updateStatus, Microsoft.UI.Xaml.Automation.Peers.AutomationLiveSetting.Polite);
        AutomationProperties.SetAutomationId(empty, AutomationIds.SatellitesEmpty);
        AutomationProperties.SetAutomationId(satellites, AutomationIds.SatellitesList);
        AutomationProperties.SetName(satellites, vm.Text(HelpKeys.SatellitesListName));
        AutomationProperties.SetAutomationId(passes, AutomationIds.SatellitesPasses);
        AutomationProperties.SetName(passes, vm.Text(HelpKeys.SatellitesPassesName));
        AutomationProperties.SetAutomationId(update, AutomationIds.SatellitesUpdate);
        update.Command = vm.UpdateCommand;

        var setLocation = new Button { Content = vm.Text(HelpKeys.SatellitesSetLocation), Command = vm.SetLocationCommand };
        AutomationProperties.SetAutomationId(setLocation, AutomationIds.SatellitesSetLocation);
        var clear = new Button { Content = vm.Text(HelpKeys.SatellitesClearLocation), Command = vm.ClearLocationCommand };
        AutomationProperties.SetAutomationId(clear, AutomationIds.SatellitesClearLocation);

        // The two buttons share the row and their labels wrap, so neither sticks out at 200% text.
        foreach (Button b in new[] { setLocation, clear })
        {
            b.Content = new TextBlock { Text = (string)b.Content, TextWrapping = TextWrapping.Wrap };
            b.HorizontalAlignment = HorizontalAlignment.Stretch;
        }

        var locationButtons = new Grid { ColumnSpacing = 8 };
        locationButtons.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        locationButtons.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        locationButtons.Children.Add(setLocation);
        Grid.SetColumn(clear, 1);
        locationButtons.Children.Add(clear);

        // The retired-satellites sentence comes from the bundled satellite data file (an allowlisted translation input).
        TextBlock retiredNote = Caption(vm.RetiredNote, secondary);
        AutomationProperties.SetAutomationId(retiredNote, AutomationIds.SatellitesRetiredNote);

        var coords = new Grid { ColumnSpacing = 8 };
        coords.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        coords.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        coords.Children.Add(latitude);
        Grid.SetColumn(longitude, 1);
        coords.Children.Add(longitude);

        Content = new StackPanel
        {
            Margin = new Thickness(12, 4, 12, 8),
            Spacing = 8,
            Children =
            {
                Caption(vm.Intro, secondary),
                Caption(vm.Glossary, secondary),
                Heading(vm.Text(HelpKeys.SatellitesLocationTitle)),
                coords,
                locationButtons,
                locationError,
                cityBox,
                Caption(vm.Privacy, secondary),
                Heading(vm.Text(HelpKeys.SatellitesDataTitle)),
                banner,
                notice,
                update,
                updateStatus,
                Heading(vm.Text(HelpKeys.SatellitesListTitle)),
                satellites,
                retiredNote,
                Heading(vm.Text(HelpKeys.SatellitesPassesTitle)),
                empty,
                passes,
            },
        };
        if (vm.Actions is { } pa)
        {
            actionsView = new SatellitePassActions(pa, vm.Text);
        }

        // The selected pass's sky plot and Tune and start sit directly under that pass, so a click visibly opens them.
        details.Children.Add(sky);
        if (actionsView is not null)
        {
            details.Children.Add(Heading(vm.Text(HelpKeys.SatellitesTuneTitle)));
            details.Children.Add(actionsView);
        }

        latitude.TextChanged += (_, _) =>
        {
            if (latitude.Text != vm.LatitudeText)
            {
                vm.LatitudeText = latitude.Text;
            }
        };
        longitude.TextChanged += (_, _) =>
        {
            if (longitude.Text != vm.LongitudeText)
            {
                vm.LongitudeText = longitude.Text;
            }
        };
        cityBox.SelectionChanged += (_, _) =>
        {
            if (!syncingCity && cityBox.SelectedItem is CityChoice choice && !UiLifetime.IsClosed)
            {
                vm.SelectCityCommand.Execute(choice);
            }
        };
        vm.PropertyChanged += OnChanged;
        vm.Satellites.CollectionChanged += OnListChanged;
        vm.Passes.CollectionChanged += OnListChanged;
        Loaded += (_, _) => Sync();
        Sync();
        BuildSatellites();
        BuildPasses();
    }


    private static TextBlock Caption(string text, Brush brush) => new() { Text = text, TextWrapping = TextWrapping.Wrap, FontSize = TextScale.Caption, Foreground = brush, Visibility = text.Length > 0 ? Visibility.Visible : Visibility.Collapsed };

    private static TextBlock Heading(string text)
    {
        var h = new TextBlock { Text = text, Margin = new Thickness(0, 6, 0, 0), Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"], TextWrapping = TextWrapping.Wrap };
        AutomationProperties.SetHeadingLevel(h, Microsoft.UI.Xaml.Automation.Peers.AutomationHeadingLevel.Level3);
        return h;
    }

    private static void Label(Control c, string name, string id)
    {
        AutomationProperties.SetName(c, name);
        AutomationProperties.SetAutomationId(c, id);
        ToolTipService.SetToolTip(c, name);
    }

    private void OnChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (!UiLifetime.IsClosed)
        {
            Sync();
        }
    }

    private void Sync()
    {
        if (latitude.Text != vm.LatitudeText)
        {
            latitude.Text = vm.LatitudeText;
        }

        if (longitude.Text != vm.LongitudeText)
        {
            longitude.Text = vm.LongitudeText;
        }

        syncingCity = true;
        if (!ReferenceEquals(cityBox.ItemsSource, vm.Cities))
        {
            cityBox.ItemsSource = vm.Cities;
        }

        cityBox.SelectedIndex = -1;
        syncingCity = false;
        Show(locationError, vm.LocationError ?? "");
        Show(banner, vm.DataBanner);
        Show(notice, vm.Notice);
        Show(updateStatus, vm.UpdateStatus);
        Show(empty, vm.EmptyText);
        update.Content = vm.UpdateButtonText;
        AutomationProperties.SetName(update, vm.UpdateButtonText);
        update.IsEnabled = vm.UpdateCommand.CanExecute(null);
    }

    private static void Show(TextBlock t, string text)
    {
        if (t.Text != text)
        {
            t.Text = text;
        }

        AutomationProperties.SetName(t, text);
        t.Visibility = text.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
    }

    private void OnListChanged(object? sender, NotifyCollectionChangedEventArgs e)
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
                BuildSatellites();
                BuildPasses();
                Sync();
            }
        }))
        {
            rebuildQueued = false;
        }
    }

    private void BuildSatellites()
    {
        satellites.Children.Clear();
        var secondary = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];
        foreach (SatelliteRowViewModel s in vm.Satellites)
        {
            var lines = new StackPanel { Spacing = 0 };
            lines.Children.Add(new TextBlock { Text = s.Name, Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"], TextWrapping = TextWrapping.Wrap });
            lines.Children.Add(new TextBlock { Text = s.Flag, FontSize = TextScale.Caption, TextWrapping = TextWrapping.Wrap });
            foreach (string d in s.DownlinkLines)
            {
                lines.Children.Add(new TextBlock { Text = d, FontSize = TextScale.Caption, Foreground = secondary, TextWrapping = TextWrapping.Wrap });
            }

            lines.Children.Add(new TextBlock { Text = s.Why, FontSize = TextScale.Caption, Foreground = secondary, TextWrapping = TextWrapping.Wrap });
            ToolTipService.SetToolTip(lines, s.Why);
            AutomationProperties.SetName(lines, s.Description);
            AutomationProperties.SetAutomationId(lines, AutomationIds.SatelliteRow(s.Info.Norad));
            satellites.Children.Add(lines);
        }
    }

    private void BuildPasses()
    {
        foreach ((PassRowViewModel row, PropertyChangedEventHandler handler) in subscriptions)
        {
            row.PropertyChanged -= handler;
        }

        subscriptions.Clear();
        passes.Children.Clear();
        passButtons.Clear();
        var secondary = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];
        foreach (PassRowViewModel row in vm.Passes)
        {
            var name = new TextBlock { Text = row.Name, Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"], TextWrapping = TextWrapping.Wrap };
            var times = new TextBlock { Text = row.Times, FontSize = TextScale.Caption, TextWrapping = TextWrapping.Wrap };
            var detail = new TextBlock { Text = row.MaxElevationText + ", " + row.DurationText, FontSize = TextScale.Caption, Foreground = secondary, TextWrapping = TextWrapping.Wrap };
            var countdown = new TextBlock { Text = row.Countdown, FontSize = TextScale.Caption, TextWrapping = TextWrapping.Wrap };
            var chips = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 4 };
            foreach (string chip in row.Chips)
            {
                chips.Children.Add(new Border
                {
                    Padding = new Thickness(6, 1, 6, 1),
                    CornerRadius = new CornerRadius(8),
                    BorderThickness = new Thickness(1),
                    BorderBrush = (Brush)Application.Current.Resources["ControlStrokeColorDefaultBrush"],
                    Child = new TextBlock { Text = chip, FontSize = TextScale.Caption },
                });
            }

            var body = new StackPanel { Spacing = 0, Children = { name, times, detail, countdown, chips } };
            var button = new Button { Content = body, HorizontalAlignment = HorizontalAlignment.Stretch, HorizontalContentAlignment = HorizontalAlignment.Left, Padding = new Thickness(10, 6, 10, 6) };
            AutomationProperties.SetAutomationId(button, AutomationIds.SatellitePass(row.Pass.Norad, row.Pass.AosUtc));
            AutomationProperties.SetName(button, row.Summary);
            PassRowViewModel captured = row;
            passButtons[captured] = button;
            button.Click += (_, _) =>
            {
                if (!UiLifetime.IsClosed)
                {
                    vm.SelectedPass = captured;
                    ShowSelection();

                }
            };
            PropertyChangedEventHandler handler = (_, e) =>
            {
                if (UiLifetime.IsClosed)
                {
                    return;
                }

                countdown.Text = captured.Countdown;
                times.Text = captured.Times;
                AutomationProperties.SetName(button, captured.Summary);
            };
            row.PropertyChanged += handler;
            subscriptions.Add((row, handler));
            passes.Children.Add(button);
        }

        ShowSelection();
    }

    /// <summary>Marks the selected pass with an accent border (theme brushes, so high contrast follows the system).</summary>
    private void ShowSelection()
    {
        foreach ((PassRowViewModel row, Button b) in passButtons)
        {
            bool on = ReferenceEquals(row, vm.SelectedPass);
            b.BorderThickness = new Thickness(on ? 3 : 1);
            b.BorderBrush = (Brush)Application.Current.Resources[on ? "AccentFillColorDefaultBrush" : "ControlStrokeColorDefaultBrush"];
        }

        // Details go right under the selected pass, or at the end of the list while none is selected.
        passes.Children.Remove(details);
        int at = passes.Children.Count;
        if (vm.SelectedPass is { } sel && passButtons.TryGetValue(sel, out Button? selButton))
        {
            int i = passes.Children.IndexOf(selButton);
            if (i >= 0)
            {
                at = i + 1;
            }
        }

        passes.Children.Insert(at, details);
    }
}
