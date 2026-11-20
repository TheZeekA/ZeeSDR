// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Input;
using Windows.System;
using Windows.UI.Core;
using ZeeSDR.App.Services;
using ZeeSDR.App.Views;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App;

/// <summary>
/// The signal finder's window parts (Phase 5a Task 11): the Signals section, Ctrl+Shift+F (find signals on or off),
/// Ctrl+] and Ctrl+[ (next and previous signal), and the announcements after Tune, Next and Previous.
/// </summary>
public sealed partial class MainWindow
{
    /// <summary>The key code of "]" and "[" on a US keyboard (VK_OEM_6 and VK_OEM_4); WinUI has no names for them.</summary>
    private const int VkOemCloseBracket = 0xDD;
    private const int VkOemOpenBracket = 0xDB;

    /// <summary>Announces to the screen reader (UI tests read its last sentence).</summary>
    internal Announcer Announcer { get; private set; } = null!;

    private void WireSignals()
    {
        SignalsViewModel s = Main.Signals;
        Announcer = new Announcer(AnnounceText);
        s.Announce += Announcer.Announce;
        SidePanel.SignalsContent = new SignalsSection(s);

        // A KeyboardAccelerator cannot be made for the bracket keys (WinUI never matches an unnamed VirtualKey), so the window
        // watches the tunnelling key event for them: Ctrl alone, never with Shift or Alt.
        RootGrid.AddHandler(UIElement.PreviewKeyDownEvent, new KeyEventHandler(OnBracketKey), handledEventsToo: false);
    }

    private static bool IsDown(VirtualKey key) =>
        InputKeyboardSource.GetKeyStateForCurrentThread(key).HasFlag(CoreVirtualKeyStates.Down);

    private bool SignalKeysAvailable => !UiLifetime.IsClosed && !closing && wizard is null && !DialogGate.IsOpen;

    private void OnBracketKey(object sender, KeyRoutedEventArgs e)
    {
        int vk = (int)e.Key;
        if (vk is not (VkOemCloseBracket or VkOemOpenBracket) || !IsDown(VirtualKey.Control) || IsDown(VirtualKey.Shift) || IsDown(VirtualKey.Menu))
        {
            return;
        }

        e.Handled = true;
        if (SignalKeysAvailable)
        {
            _ = (vk == VkOemCloseBracket ? Main.Signals.NextCommand : Main.Signals.PreviousCommand).ExecuteAsync(null);
        }
    }

    private void OnFindSignalsAccelerator(KeyboardAccelerator sender, KeyboardAcceleratorInvokedEventArgs args)
    {
        args.Handled = true;
        if (SignalKeysAvailable)
        {
            _ = ToggleSignalsByShortcutAsync();
        }
    }

    /// <summary>Ctrl+Shift+F: turns the finder on or off, then says so (the shortcut has no focus change to hear).</summary>
    private async Task ToggleSignalsByShortcutAsync()
    {
        bool was = Main.Signals.IsOn;
        await Main.Signals.ToggleCommand.ExecuteAsync(null).ConfigureAwait(true);
        if (!UiLifetime.IsClosed && Main.Signals.IsOn != was)
        {
            Announcer.Announce(Localization.S.Text(Main.Signals.IsOn ? HelpKeys.SignalsShortcutOn : HelpKeys.SignalsShortcutOff));
        }
    }
}
