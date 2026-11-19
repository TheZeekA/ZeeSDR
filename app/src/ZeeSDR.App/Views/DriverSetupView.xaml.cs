// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using System.Globalization;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using ZeeSDR.App.Services;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>
/// Shows a <see cref="DriverSetupViewModel"/>. Install driver runs its <c>InstallCommand</c> (enabled by the view-model:
/// a dongle that needs a driver, the helper present and not already running); nothing launches before that click.
/// UI thread only; view-model changes that arrive after the window closed are ignored.
/// </summary>
public sealed partial class DriverSetupView : UserControl
{
    private DriverSetupViewModel? vm;

    public DriverSetupView()
    {
        InitializeComponent();
        Unloaded += (_, _) => Detach();
        Loaded += (_, _) => Attach();
    }

    /// <summary>"Not now": the host closes the page (the dialog) or moves on (the wizard).</summary>
    public event Action? NotNowRequested;

    /// <summary>The driver page's view-model (the composition's one instance).</summary>
    public DriverSetupViewModel? ViewModel
    {
        get => vm;
        set
        {
            Detach();
            vm = value;
            InstallButton.Command = value?.InstallCommand;
            if (IsLoaded)
            {
                Attach();
            }
        }
    }

    /// <summary>The Install driver button (the self-test checks that it is enabled only when a driver is needed).</summary>
    public Button InstallDriverButton => InstallButton;

    private void Attach()
    {
        if (vm is null)
        {
            return;
        }

        vm.PropertyChanged -= OnChanged;
        vm.PropertyChanged += OnChanged;
        Sync();
    }

    private void Detach()
    {
        if (vm is not null)
        {
            vm.PropertyChanged -= OnChanged;
        }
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
        if (vm is null)
        {
            return;
        }

        Explanation.Text = vm.Explanation;
        bool installing = vm.State == DriverState.Installing;
        InstallRing.IsActive = installing;
        InstallRing.Visibility = installing ? Visibility.Visible : Visibility.Collapsed;

        string? result = vm.ResultText;
        Result.IsOpen = !string.IsNullOrEmpty(result);
        Result.Message = result ?? "";
        Result.Severity = vm.State switch
        {
            DriverState.Installed or DriverState.Ready => InfoBarSeverity.Success,
            DriverState.Failed or DriverState.HelperMissing => InfoBarSeverity.Warning,
            _ => InfoBarSeverity.Informational,
        };
        AutomationProperties.SetName(Result, result ?? "");

        GuidancePanel.Visibility = vm.ShowGuidance ? Visibility.Visible : Visibility.Collapsed;
        Guidance.Text = string.Join(Environment.NewLine, vm.GuidanceSteps.Select((s, i) => (i + 1).ToString(CultureInfo.CurrentCulture) + ". " + s));
    }

    private void OnGuidance(object sender, RoutedEventArgs e) => vm?.ShowGuidanceCommand.Execute(null);

    private void OnNotNow(object sender, RoutedEventArgs e) => NotNowRequested?.Invoke();
}
