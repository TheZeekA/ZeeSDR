// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Xaml.Controls;
using ZeeSDR.App.Services;
using ZeeSDR.App.Views;
using ZeeSDR.Shell.Connections;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App;

/// <summary>
/// The Connections section's window parts (Phase 3b Task 19): the tool cards, the clipboard for Copy address, and the
/// LAN warning dialog the panel's LAN guard asks before "Allow other computers" is sent.
/// </summary>
public sealed partial class MainWindow : IConfirmService
{
    /// <summary>The LAN warning while it shows (the self-test and UI tests drive it), else null.</summary>
    internal LanWarningDialog? LanWarning { get; private set; }

    private void WireConnections()
    {
        SidePanel.ConnectionsContent = new ConnectionsSection(Main.Connections, Composition.HelpPack);
        Main.Connections.Clipboard = new AppClipboard(s => Composition.Log.Warn(s));
        Composition.Panel.Lan.Confirm = this;
    }

    /// <summary>
    /// Shows the LAN warning (through <see cref="DialogGate"/>, default button "Keep it on this computer"). True only
    /// when the user chose "Allow other computers"; false when the window is closing or another dialog is open.
    /// </summary>
    public async Task<bool> ConfirmLanAsync(string toolTitle, int port)
    {
        if (UiLifetime.IsClosed || closing)
        {
            return false;
        }

        // A dialog that is just closing (the previous warning) is let go first, so this question isn't lost.
        for (int i = 0; i < 40 && DialogGate.IsOpen && !UiLifetime.IsClosed && !closing; i++)
        {
            await Task.Delay(50).ConfigureAwait(true);
        }

        var dialog = new LanWarningDialog(Composition.HelpPack, toolTitle, port);
        LanWarning = dialog;
        try
        {
            ContentDialogResult? r = await ShowDialogAsync(dialog).ConfigureAwait(true);
            bool yes = r == ContentDialogResult.Primary && !UiLifetime.IsClosed && !closing;
            Composition.Log.Info($"connections: {toolTitle} allow other computers: {(yes ? "allowed" : "kept on this computer")}");
            return yes;
        }
        finally
        {
            LanWarning = null;
        }
    }

    /// <summary>The system clipboard (Copy address).</summary>
    private sealed class AppClipboard(Action<string> log) : IClipboard
    {
        public void SetText(string text)
        {
            try
            {
                var data = new Windows.ApplicationModel.DataTransfer.DataPackage();
                data.SetText(text);
                Windows.ApplicationModel.DataTransfer.Clipboard.SetContent(data);
            }
#pragma warning disable CA1031 // The clipboard can be busy (another program holds it): logged, never a crash.
            catch (Exception e)
#pragma warning restore CA1031
            {
                log("clipboard: " + e.Message);
            }
        }
    }
}
