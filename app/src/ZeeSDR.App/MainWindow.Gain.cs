// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using ZeeSDR.App.Services;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App;

/// <summary>
/// The toolbar's gain control: an Auto switch and, while Auto is off, a slider with the gain in dB. It shows
/// <see cref="MainViewModel.Gain"/>, which reads and writes the selected source's own gain settings, so it always agrees
/// with the side panel. At the most compact toolbar step (8) it moves into the "More" menu as Auto, Lower and Higher items;
/// a source with no gain control shows nothing.
/// </summary>
public sealed partial class MainWindow
{
    private bool updatingGain;
    private int gainStep;

    private void AttachGain()
    {
        Main.Gain.PropertyChanged += OnGainChanged;
        UpdateGain();
    }

    private void OnGainChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (UiLifetime.IsClosed)
        {
            return;
        }

        UpdateGain();
        if (e.PropertyName is nameof(GainToolbarViewModel.IsAvailable) or nameof(GainToolbarViewModel.ShowSlider))
        {
            FitToolbar(); // the control appears, goes, or gains its slider
        }
    }

    /// <summary>Applies toolbar step <paramref name="step"/> to the gain control and shows the view-model's state.</summary>
    private void ApplyGainStep(int step)
    {
        gainStep = step;
        UpdateGain();
    }

    private void UpdateGain()
    {
        GainToolbarViewModel g = Main.Gain;
        bool inMore = gainStep >= MostCompactToolbar;
        updatingGain = true;
        try
        {
            GainPanel.Visibility = g.IsAvailable && !inMore ? Visibility.Visible : Visibility.Collapsed;
            GainAuto.IsChecked = g.IsAuto;
            GainSlider.Minimum = g.Minimum;
            GainSlider.Maximum = g.Maximum;
            GainSlider.StepFrequency = g.Step;
            GainSlider.SmallChange = g.Step;
            GainSlider.LargeChange = g.Step * 5;
            GainSlider.Value = g.GainDb;
            GainSlider.Width = gainStep >= 6 ? 80 : 112;
            GainLabel.Visibility = gainStep >= 5 ? Visibility.Collapsed : Visibility.Visible;
            GainSlider.Visibility = g.ShowSlider ? Visibility.Visible : Visibility.Collapsed;
            GainValue.Text = g.ValueText;
            GainValue.Visibility = g.ShowSlider && gainStep < 6 ? Visibility.Visible : Visibility.Collapsed;
            ToolTipService.SetToolTip(GainAuto, g.AutoTooltip);
            ToolTipService.SetToolTip(GainSlider, g.Tooltip);
            AutomationProperties.SetHelpText(GainAuto, g.AutoTooltip);
            AutomationProperties.SetHelpText(GainSlider, g.Tooltip);
            AutomationProperties.SetFullDescription(GainSlider, g.ValueText);

            bool menu = g.IsAvailable && inMore;
            OverflowGainSeparator.Visibility = menu ? Visibility.Visible : Visibility.Collapsed;
            OverflowGainAuto.Visibility = OverflowGainSeparator.Visibility;
            OverflowGainLower.Visibility = OverflowGainSeparator.Visibility;
            OverflowGainHigher.Visibility = OverflowGainSeparator.Visibility;
            OverflowGainAuto.IsChecked = g.IsAuto;
            OverflowGainLower.IsEnabled = !g.IsAuto && g.GainDb > g.Minimum;
            OverflowGainHigher.IsEnabled = !g.IsAuto && g.GainDb < g.Maximum;
            ToolTipService.SetToolTip(OverflowGainAuto, g.AutoTooltip);
            ToolTipService.SetToolTip(OverflowGainLower, g.Tooltip);
            ToolTipService.SetToolTip(OverflowGainHigher, g.Tooltip);
        }
        finally
        {
            updatingGain = false;
        }
    }

    private void OnGainAutoClick(object sender, RoutedEventArgs e)
    {
        if (!updatingGain)
        {
            Main.Gain.IsAuto = GainAuto.IsChecked == true;
            UpdateGain(); // a refused change shows what the source has
        }
    }

    private void OnGainSliderChanged(object sender, Microsoft.UI.Xaml.Controls.Primitives.RangeBaseValueChangedEventArgs e)
    {
        if (!updatingGain)
        {
            Main.Gain.GainDb = e.NewValue;
            GainValue.Text = Main.Gain.ValueText;
        }
    }

    private void OnOverflowGainAuto(object sender, RoutedEventArgs e)
    {
        Main.Gain.IsAuto = OverflowGainAuto.IsChecked;
        UpdateGain();
    }

    private void OnOverflowGainStep(object sender, RoutedEventArgs e)
    {
        if (sender is MenuFlyoutItem { Tag: string tag } && int.TryParse(tag, System.Globalization.NumberStyles.Integer, System.Globalization.CultureInfo.InvariantCulture, out int dir))
        {
            GainToolbarViewModel g = Main.Gain;
            g.GainDb = g.GainDb + (dir * g.Step);
            UpdateGain();
        }
    }
}
