// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using ZeeSDR.App.Services;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Satellites;

namespace ZeeSDR.App.Views;

/// <summary>
/// "Tune and start" for the selected pass and the Doppler follower's status and buttons (Phase 4c Task 9). Everything is a button the
/// user presses; nothing here tunes by itself. Theme brushes only; every control has a name, a tooltip help text and an automation id.
/// UI thread only.
/// </summary>
public sealed class SatellitePassActions : UserControl
{
    private readonly PassActions actions;
    private readonly TextBlock hint = new() { TextWrapping = TextWrapping.Wrap };
    private readonly ComboBox downlinks = new() { HorizontalAlignment = HorizontalAlignment.Stretch };
    private readonly CheckBox doppler = new() { };
    private readonly Button tune = new() { HorizontalAlignment = HorizontalAlignment.Left };
    private readonly Button tuneNow = new() { HorizontalAlignment = HorizontalAlignment.Left };
    private readonly TextBlock status = new() { TextWrapping = TextWrapping.Wrap };
    private readonly TextBlock dopplerStatus = new() { TextWrapping = TextWrapping.Wrap };
    private readonly Button stop = new() { HorizontalAlignment = HorizontalAlignment.Left };
    private readonly Button resume = new() { HorizontalAlignment = HorizontalAlignment.Left };
    private readonly StackPanel body = new() { Spacing = 6 };
    private bool syncing;

    public SatellitePassActions(PassActions actions, Func<string, string> text)
    {
        this.actions = actions ?? throw new ArgumentNullException(nameof(actions));
        ArgumentNullException.ThrowIfNull(text);
        var secondary = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];
        hint.FontSize = TextScale.Caption;
        hint.Foreground = secondary;
        hint.Text = text(HelpKeys.SatellitesTuneSelect);
        status.FontSize = TextScale.Caption;
        dopplerStatus.FontSize = TextScale.Caption;

        AutomationProperties.SetAutomationId(this, AutomationIds.SatellitesTuneActions);
        AutomationProperties.SetName(this, text(HelpKeys.SatellitesTuneActionsName));

        downlinks.Header = text(HelpKeys.SatellitesDownlinkChoiceName);
        downlinks.DisplayMemberPath = nameof(DownlinkChoice.Label);
        Label(downlinks, text(HelpKeys.SatellitesDownlinkChoiceName), AutomationIds.SatellitesDownlink);

        doppler.Content = text(HelpKeys.SatellitesDopplerSwitch);
        Label(doppler, text(HelpKeys.SatellitesDopplerSwitch), AutomationIds.SatellitesDopplerSwitch);
        ToolTipService.SetToolTip(doppler, text(HelpKeys.SatellitesDopplerSwitchHelp));

        tune.Content = text(HelpKeys.SatellitesTuneButton);
        Label(tune, text(HelpKeys.SatellitesTuneButton), AutomationIds.SatellitesTuneStart);
        ToolTipService.SetToolTip(tune, text(HelpKeys.SatellitesTuneButtonHelp));
        tune.Command = actions.TuneAndStartCommand;

        tuneNow.Content = text(HelpKeys.SatellitesTuneNow);
        Label(tuneNow, text(HelpKeys.SatellitesTuneNow), AutomationIds.SatellitesTuneNow);
        ToolTipService.SetToolTip(tuneNow, text(HelpKeys.SatellitesTuneNowHelp));
        tuneNow.Command = actions.TuneNowCommand;

        stop.Content = text(HelpKeys.SatellitesDopplerStop);
        Label(stop, text(HelpKeys.SatellitesDopplerStop), AutomationIds.SatellitesDopplerStop);
        stop.Command = actions.StopDopplerCommand;
        resume.Content = text(HelpKeys.SatellitesDopplerResume);
        Label(resume, text(HelpKeys.SatellitesDopplerResume), AutomationIds.SatellitesDopplerResume);
        resume.Command = actions.ResumeDopplerCommand;

        AutomationProperties.SetAutomationId(status, AutomationIds.SatellitesTuneStatus);
        AutomationProperties.SetLiveSetting(status, Microsoft.UI.Xaml.Automation.Peers.AutomationLiveSetting.Polite);
        AutomationProperties.SetAutomationId(dopplerStatus, AutomationIds.SatellitesDopplerStatus);
        AutomationProperties.SetLiveSetting(dopplerStatus, Microsoft.UI.Xaml.Automation.Peers.AutomationLiveSetting.Polite);

        body.Children.Add(downlinks);
        body.Children.Add(doppler);
        body.Children.Add(new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, Children = { tune, tuneNow } });
        body.Children.Add(status);
        body.Children.Add(dopplerStatus);
        body.Children.Add(new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, Children = { stop, resume } });
        Content = new StackPanel { Spacing = 6, Children = { hint, body } };

        downlinks.SelectionChanged += (_, _) =>
        {
            if (!syncing && !UiLifetime.IsClosed && downlinks.SelectedItem is DownlinkChoice c && !ReferenceEquals(actions.SelectedDownlink, c))
            {
                actions.SelectedDownlink = c;
            }
        };
        doppler.Click += (_, _) =>
        {
            if (!syncing && !UiLifetime.IsClosed)
            {
                actions.FollowDoppler = doppler.IsChecked == true;
            }
        };
        actions.PropertyChanged += OnChanged;
        Unloaded += (_, _) => actions.PropertyChanged -= OnChanged;
        Loaded += (_, _) =>
        {
            actions.PropertyChanged -= OnChanged;
            actions.PropertyChanged += OnChanged; // after an Unloaded and Loaded cycle (a section collapsed and opened again)
            Sync();
        };
        Sync();
    }

    private static void Label(Control c, string name, string id)
    {
        AutomationProperties.SetName(c, name);
        AutomationProperties.SetAutomationId(c, id);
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
        syncing = true;
        try
        {
            bool has = actions.HasPass;
            hint.Visibility = has ? Visibility.Collapsed : Visibility.Visible;
            body.Visibility = has ? Visibility.Visible : Visibility.Collapsed;
            if (!ReferenceEquals(downlinks.ItemsSource, actions.Downlinks))
            {
                downlinks.ItemsSource = actions.Downlinks;
            }

            downlinks.SelectedItem = actions.SelectedDownlink;
            doppler.IsChecked = actions.FollowDoppler;
            doppler.Visibility = actions.DopplerSwitchVisible ? Visibility.Visible : Visibility.Collapsed;
            tuneNow.Visibility = actions.EarlyOffered ? Visibility.Visible : Visibility.Collapsed;
            Show(status, actions.Status);
            Show(dopplerStatus, actions.DopplerStatus);
            stop.Visibility = actions.DopplerActive ? Visibility.Visible : Visibility.Collapsed;
            resume.Visibility = actions.DopplerPaused ? Visibility.Visible : Visibility.Collapsed;
        }
        finally
        {
            syncing = false;
        }
    }

    private static void Show(TextBlock t, string value)
    {
        if (t.Text != value)
        {
            t.Text = value;
        }

        AutomationProperties.SetName(t, value);
        t.Visibility = value.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
    }
}
