// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using ZeeSDR.App.Services;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>The status bar under the waterfall. Set <see cref="ViewModel"/> once, and <see cref="Recorder"/> for the recording indicator.</summary>
public sealed partial class StatusBar : UserControl
{
    private StatusBarViewModel viewModel = null!;
    private RecorderViewModel? recorder;

    public StatusBar()
    {
        InitializeComponent();
    }

    public StatusBarViewModel ViewModel
    {
        get => viewModel;
        set
        {
            viewModel = value ?? throw new ArgumentNullException(nameof(value));
            Bindings.Update();
        }
    }

    /// <summary>The recorder: while it records, "● Recording 02:13 · 18 MB" shows here; clicking it stops the recording.</summary>
    public RecorderViewModel? Recorder
    {
        get => recorder;
        set
        {
            if (recorder is not null)
            {
                recorder.PropertyChanged -= OnRecorderChanged;
            }

            recorder = value;
            if (recorder is not null)
            {
                recorder.PropertyChanged += OnRecorderChanged;
            }

            ShowRecording();
        }
    }

    private void OnRecorderChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (!UiLifetime.IsClosed && e.PropertyName is nameof(RecorderViewModel.StatusText) or nameof(RecorderViewModel.IsRecording))
        {
            ShowRecording();
        }
    }

    private void ShowRecording()
    {
        bool on = recorder is { IsRecording: true };
        RecordingIndicator.Visibility = on ? Visibility.Visible : Visibility.Collapsed;
        RecordingText.Text = on ? recorder!.StatusText : "";
        AutomationProperties.SetName(RecordingIndicator, RecordingText.Text);
    }

    /// <summary>Opens the About box (set by the window).</summary>
    public Func<Task>? ShowAbout { get; set; }

    private void OnAboutClick(object sender, RoutedEventArgs e)
    {
        if (!UiLifetime.IsClosed && ShowAbout is { } show)
        {
            _ = show();
        }
    }

    private void OnRecordingClick(object sender, RoutedEventArgs e)
    {
        if (!UiLifetime.IsClosed && recorder is { IsRecording: true } r && r.ToggleCommand.CanExecute(null))
        {
            _ = r.ToggleCommand.ExecuteAsync(null); // stops it
        }
    }
}