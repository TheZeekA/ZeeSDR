// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using ZeeSDR.App.Services;
using ZeeSDR.App.Views;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App;

/// <summary>
/// The recorder's window parts (P8, Task 12): the toolbar's Record button (and its "More" menu item at the narrowest
/// toolbar step), Ctrl+R, the status bar's recording indicator and the Recordings part of the Recorder section.
/// </summary>
public sealed partial class MainWindow
{
    private void WireRecorder()
    {
        RecorderViewModel r = Main.Recorder;
        r.Launcher = new RecordingLauncher(s => Composition.Log.Warn(s));
        SidePanel.RecorderContent = new RecordingsSection(r);
        StatusBarView.Recorder = r;
        r.PropertyChanged += OnRecorderChanged;
        UpdateRecordButton();
    }

    private void OnRecorderChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (UiLifetime.IsClosed)
        {
            return;
        }

        if (e.PropertyName is nameof(RecorderViewModel.IsAvailable))
        {
            FitToolbar(); // the button appears or goes
        }

        if (e.PropertyName is nameof(RecorderViewModel.IsRecording) or nameof(RecorderViewModel.CanToggle)
            or nameof(RecorderViewModel.ToggleTooltip) or nameof(RecorderViewModel.IsAvailable))
        {
            UpdateRecordButton();
        }
    }

    /// <summary>The Record button's look follows the recorder: a red dot to start, a square to stop, disabled while it can't.</summary>
    private void UpdateRecordButton()
    {
        RecorderViewModel r = Main.Recorder;
        RecordGlyph.Glyph = r.IsRecording ? "" : ""; // Stop square / Record dot
        RecordButton.IsEnabled = r.CanToggle;
        OverflowRecord.IsEnabled = r.CanToggle;
        string name = r.IsRecording ? "Stop recording" : "Record";
        AutomationProperties.SetName(RecordButton, name);
        OverflowRecord.Text = name;
        ToolTipService.SetToolTip(RecordButton, r.ToggleTooltip);
        ToolTipService.SetToolTip(OverflowRecord, r.ToggleTooltip);
        AutomationProperties.SetHelpText(RecordButton, r.ToggleTooltip);
        AutomationProperties.SetHelpText(OverflowRecord, r.ToggleTooltip);
        if (RecordButton.Visibility == Visibility.Collapsed && OverflowRecord.Visibility == Visibility.Collapsed && r.IsAvailable)
        {
            FitToolbar();
        }
    }

    private void OnRecordClick(object sender, RoutedEventArgs e) => ToggleRecording();

    /// <summary>Starts or stops a recording (the button, the menu item, Ctrl+R and the status bar indicator).</summary>
    internal void ToggleRecording()
    {
        if (!UiLifetime.IsClosed && !closing && Main.Recorder.ToggleCommand.CanExecute(null))
        {
            _ = Main.Recorder.ToggleCommand.ExecuteAsync(null);
        }
    }
}
