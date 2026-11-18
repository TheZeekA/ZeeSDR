// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.App.Services;

/// <summary>
/// Whether the main window has closed. <c>Window.Close()</c> returns at once, and WinUI tears the window's XAML down a
/// few tens of ms later while the dispatcher still runs the work already queued on it (timer ticks, <c>TryEnqueue</c>
/// callbacks). A XAML call from such work then fails with E_UNEXPECTED, and an exception that escapes a dispatcher
/// callback ends the process with 0xC000027B (a stowed exception). So every dispatcher callback that touches XAML returns
/// at once when <see cref="IsClosed"/> is true.
/// </summary>
public static class UiLifetime
{
    private static int closed;

    /// <summary>True once the main window has started to close for good.</summary>
    public static bool IsClosed => Volatile.Read(ref closed) != 0;

    /// <summary>Called on the UI thread right before the window closes for good.</summary>
    public static void MarkClosed() => Volatile.Write(ref closed, 1);
}
