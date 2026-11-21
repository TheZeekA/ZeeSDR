// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using Microsoft.UI.Xaml.Controls;
using ZeeSDR.App.Services;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>
/// The driver page in a dialog. Show it only through <see cref="DialogGate"/> (the window's <c>ShowDialogAsync</c>).
/// It probes the USB devices again when it opens; nothing is installed unless the user clicks Install driver.
/// </summary>
public sealed partial class DriverDialog : ContentDialog
{
    private readonly DriverSetupViewModel vm;
    private readonly HelpPack help;

    public DriverDialog(DriverSetupViewModel vm, HelpPack help, Action<string>? log)
    {
        this.vm = vm ?? throw new ArgumentNullException(nameof(vm));
        this.help = help ?? throw new ArgumentNullException(nameof(help));
        InitializeComponent();
        Page.ViewModel = vm;
        Page.NotNowRequested += Hide;
        vm.PropertyChanged += OnChanged;
        Closed += (_, _) => vm.PropertyChanged -= OnChanged;
        this.log = log;
        Opened += (_, _) =>
        {
            FocusClose();
            _ = RefreshAsync();
        };
        SyncFinding();
    }

    /// <summary>The Close button, once the template has been applied (the self-test checks it has the focus).</summary>
    internal Button? CloseButtonPart => GetTemplateChild("CloseButton") as Button;

    /// <summary>
    /// The focus starts on Close, never on the page's Install driver: a stray Enter or Space must not start the UAC
    /// prompt. Set again a dispatcher turn later, after the dialog's own initial focus has been placed.
    /// </summary>
    private void FocusClose()
    {
        CloseButtonPart?.Focus(Microsoft.UI.Xaml.FocusState.Programmatic);
        DispatcherQueue.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low, () =>
        {
            if (!UiLifetime.IsClosed && IsLoaded)
            {
                CloseButtonPart?.Focus(Microsoft.UI.Xaml.FocusState.Programmatic);
            }
        });
    }

    private readonly Action<string>? log;

    /// <summary>"Look again": probes again and keeps the dialog open.</summary>
    private void OnLookAgain(ContentDialog sender, ContentDialogButtonClickEventArgs args)
    {
        args.Cancel = true;
        _ = RefreshAsync();
    }

    private async Task RefreshAsync()
    {
        try
        {
            await vm.RefreshAsync().ConfigureAwait(true);
        }
#pragma warning disable CA1031 // A failed probe shows as "not found"; the log says why.
        catch (Exception e)
#pragma warning restore CA1031
        {
            log?.Invoke("driver dialog: probe failed: " + e.Message);
        }
    }

    /// <summary>The page inside (the self-test reads its Install driver button).</summary>
    public DriverSetupView SetupView => Page;

    private void OnChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (!UiLifetime.IsClosed && e.PropertyName is nameof(DriverSetupViewModel.State) or nameof(DriverSetupViewModel.Finding) or null)
        {
            SyncFinding();
        }
    }

    private void SyncFinding() => Finding.Text = help.Text(vm.Finding switch
    {
        RadioFinding.Ready => HelpKeys.WizardRadioReady,
        RadioFinding.NeedsDriver => HelpKeys.WizardRadioNeedsDriver,
        RadioFinding.NotFound => HelpKeys.WizardRadioNotFound,
        _ => HelpKeys.WizardRadioLooking,
    });
}
