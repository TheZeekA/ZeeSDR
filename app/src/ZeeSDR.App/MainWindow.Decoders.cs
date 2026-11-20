// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Xaml.Controls;
using ZeeSDR.App.Services;
using ZeeSDR.App.Views;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App;

/// <summary>
/// The decoders' window parts (Phase 4a Task 9): the cards in the Decoders section, the output pane under the
/// waterfall, and the pager notice (the decoders' <see cref="IDialogs"/>).
/// </summary>
public sealed partial class MainWindow : IDialogs
{
    /// <summary>The pager notice while it shows (UI tests drive it), else null.</summary>
    internal PagerNoticeDialog? PagerNotice { get; private set; }

    private void WireDecoders()
    {
        DecodersViewModel d = Main.Decoders;
        SidePanel.DecodersContent = new DecodersSection(d);
        DecoderPaneHost.Content = new DecoderOutputPane(d.Pane);
        d.Dialogs = this;
    }

    /// <summary>The notice before pager messages are first shown, through <see cref="DialogGate"/>; true only for "I understand".</summary>
    public async Task<bool?> ShowPagerNoticeAsync()
    {
        if (UiLifetime.IsClosed || closing)
        {
            return false;
        }

        for (int i = 0; i < 40 && DialogGate.IsOpen && !UiLifetime.IsClosed && !closing; i++)
        {
            await Task.Delay(50).ConfigureAwait(true); // a dialog that is just closing is let go first
        }

        var dialog = new PagerNoticeDialog(Composition.HelpPack);
        PagerNotice = dialog;
        try
        {
            ContentDialogResult? r = await ShowDialogAsync(dialog).ConfigureAwait(true);
            if (r is null)
            {
                return UiLifetime.IsClosed || closing ? false : null; // another window kept it from showing (review M-10)
            }

            return r == ContentDialogResult.Primary && !UiLifetime.IsClosed && !closing;
        }
        finally
        {
            PagerNotice = null;
        }
    }
}
