// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using ZeeSDR.App.Services;
using ZeeSDR.App.Views;
using ZeeSDR.Shell.Help;

namespace ZeeSDR.App;

/// <summary>
/// The receivers' window parts (3c): the receivers bar at the top of the Radio section, and the question before removing a
/// receiver the recorder or scanner uses.
/// </summary>
public sealed partial class MainWindow
{
    private void WireReceivers()
    {
        SidePanel.ReceiversContent = new ReceiversBar(Main.Receivers, Composition.HelpPack, s => Composition.Log.Warn(s));
        Main.Receivers.Dialogs = this;
    }

    /// <summary>"Remove Radio 2? Removing Radio 2 stops the recording." through <see cref="DialogGate"/>; "Keep it" is the default.</summary>
    public async Task<bool> ConfirmRemoveReceiverAsync(string name, string usedBy)
    {
        if (UiLifetime.IsClosed || closing)
        {
            return false;
        }

        HelpPack help = Composition.HelpPack;
        var dialog = new ContentDialog
        {
            Title = help.Text(HelpKeys.ReceiversRemoveTitle).Replace("{name}", name, StringComparison.Ordinal),
            Content = new TextBlock
            {
                Text = help.Text(HelpKeys.ReceiversRemoveBody).Replace("{name}", name, StringComparison.Ordinal).Replace("{what}", usedBy, StringComparison.Ordinal),
                TextWrapping = TextWrapping.Wrap,
                MaxWidth = 420,
            },
            PrimaryButtonText = help.Text(HelpKeys.ReceiversRemove),
            CloseButtonText = help.Text(HelpKeys.ReceiversKeep),
            DefaultButton = ContentDialogButton.Close,
        };
        AutomationProperties.SetAutomationId(dialog, AutomationIds.ReceiverRemoveDialog);
        ContentDialogResult? r = await ShowDialogAsync(dialog).ConfigureAwait(true);
        return r == ContentDialogResult.Primary && !UiLifetime.IsClosed && !closing;
    }
}
