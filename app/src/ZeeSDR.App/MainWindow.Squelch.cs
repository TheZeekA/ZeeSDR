// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using ZeeSDR.App.Services;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App;

/// <summary>
/// The toolbar's squelch control, beside Gain: an On/Off switch and, while it is on, a slider with the level in dB. It shows
/// <see cref="MainViewModel.Squelch"/>, which reads and writes the selected radio's own squelch settings, so it always agrees with
/// the Radio section and with presets. At toolbar step 7 it moves into the "More" menu as On/Off, Lower and Higher items (before
/// Gain does); the "Squelch" label hides from step 5 and the slider narrows from step 6. A mode with no squelch shows nothing.
/// </summary>
public sealed partial class MainWindow
{
    private bool updatingSquelch;
    private int squelchStep;

    private void AttachSquelch()
    {
        Main.Squelch.PropertyChanged += OnSquelchChanged;
        UpdateSquelch();
    }

    private void OnSquelchChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (UiLifetime.IsClosed)
        {
            return;
        }

        UpdateSquelch();
        if (e.PropertyName is nameof(SquelchToolbarViewModel.IsAvailable) or nameof(SquelchToolbarViewModel.ShowSlider))
        {
            FitToolbar(); // the control appears, goes, or gains its slider
        }
    }

    /// <summary>Applies toolbar step <paramref name="step"/> to the squelch control and shows the view-model's state.</summary>
    private void ApplySquelchStep(int step)
    {
        squelchStep = step;
        UpdateSquelch();
    }

    private void UpdateSquelch()
    {
        SquelchToolbarViewModel q = Main.Squelch;
        bool inMore = squelchStep >= MostCompactToolbar - 1;
        updatingSquelch = true;
        try
        {
            SquelchPanel.Visibility = q.IsAvailable && !inMore ? Visibility.Visible : Visibility.Collapsed;
            SquelchLabel.Visibility = squelchStep >= 5 ? Visibility.Collapsed : Visibility.Visible;
            SquelchSwitch.IsChecked = q.IsOn;
            SquelchSwitch.Content = q.SwitchText;
            SquelchSlider.Minimum = q.Minimum;
            SquelchSlider.Maximum = q.Maximum;
            SquelchSlider.StepFrequency = q.Step;
            SquelchSlider.SmallChange = q.Step;
            SquelchSlider.LargeChange = q.Step * 5;
            SquelchSlider.Value = q.LevelDb;
            SquelchSlider.Width = squelchStep >= 6 ? 80 : 112;
            SquelchSlider.Visibility = q.ShowSlider ? Visibility.Visible : Visibility.Collapsed;
            SquelchValue.Text = q.ValueText;
            SquelchValue.Visibility = q.ShowSlider && squelchStep < 6 ? Visibility.Visible : Visibility.Collapsed;
            ToolTipService.SetToolTip(SquelchSwitch, q.Tooltip);
            ToolTipService.SetToolTip(SquelchSlider, q.Tooltip);
            AutomationProperties.SetHelpText(SquelchSwitch, q.Tooltip);
            AutomationProperties.SetHelpText(SquelchSlider, q.Tooltip);
            AutomationProperties.SetFullDescription(SquelchSlider, q.ValueText);

            bool menu = q.IsAvailable && inMore;
            OverflowSquelchSeparator.Visibility = menu ? Visibility.Visible : Visibility.Collapsed;
            OverflowSquelchOn.Visibility = OverflowSquelchSeparator.Visibility;
            OverflowSquelchLower.Visibility = OverflowSquelchSeparator.Visibility;
            OverflowSquelchHigher.Visibility = OverflowSquelchSeparator.Visibility;
            OverflowSquelchOn.IsChecked = q.IsOn;
            OverflowSquelchLower.IsEnabled = q.ShowSlider && q.LevelDb > q.Minimum;
            OverflowSquelchHigher.IsEnabled = q.ShowSlider && q.LevelDb < q.Maximum;
            ToolTipService.SetToolTip(OverflowSquelchOn, q.Tooltip);
            ToolTipService.SetToolTip(OverflowSquelchLower, q.Tooltip);
            ToolTipService.SetToolTip(OverflowSquelchHigher, q.Tooltip);
        }
        finally
        {
            updatingSquelch = false;
        }
    }

    private void OnSquelchSwitchClick(object sender, RoutedEventArgs e)
    {
        if (!updatingSquelch)
        {
            Main.Squelch.IsOn = SquelchSwitch.IsChecked == true;
            UpdateSquelch(); // a refused change shows what the radio has
        }
    }

    private void OnSquelchSliderChanged(object sender, Microsoft.UI.Xaml.Controls.Primitives.RangeBaseValueChangedEventArgs e)
    {
        if (!updatingSquelch)
        {
            Main.Squelch.LevelDb = e.NewValue;
            SquelchValue.Text = Main.Squelch.ValueText;
        }
    }

    private void OnOverflowSquelchOn(object sender, RoutedEventArgs e)
    {
        Main.Squelch.IsOn = OverflowSquelchOn.IsChecked;
        UpdateSquelch();
    }

    private void OnOverflowSquelchStep(object sender, RoutedEventArgs e)
    {
        if (sender is MenuFlyoutItem { Tag: string tag } && int.TryParse(tag, System.Globalization.NumberStyles.Integer, System.Globalization.CultureInfo.InvariantCulture, out int dir))
        {
            SquelchToolbarViewModel q = Main.Squelch;
            q.LevelDb = q.LevelDb + (dir * q.Step);
            UpdateSquelch();
        }
    }
}
