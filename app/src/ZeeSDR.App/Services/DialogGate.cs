// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Xaml.Controls;

namespace ZeeSDR.App.Services;

/// <summary>
/// The one way a <see cref="ContentDialog"/> opens (R33). WinUI allows one dialog at a time per window and throws when a
/// second one opens, so while a dialog is open <see cref="ShowAsync"/> returns null without showing. Every dialog of the
/// app goes through it (About, the SDR++ import, the driver dialog), and <see cref="IsOpen"/> keeps the TeachingTips
/// waiting (<c>TipScheduler.IsBlocked</c>). UI thread only.
/// </summary>
public static class DialogGate
{
    /// <summary>True while a dialog opened through the gate is showing.</summary>
    public static bool IsOpen { get; private set; }

    /// <summary>Raised after a dialog opened through the gate has closed (<see cref="IsOpen"/> is false again).</summary>
    public static event Action? Closed;

    /// <summary>
    /// Shows <paramref name="dialog"/> (its <c>XamlRoot</c> already set) and returns its result, or null without showing
    /// when another dialog is open.
    /// </summary>
    public static async Task<ContentDialogResult?> ShowAsync(ContentDialog dialog)
    {
        ArgumentNullException.ThrowIfNull(dialog);
        if (IsOpen)
        {
            return null;
        }

        IsOpen = true;
        try
        {
            return await dialog.ShowAsync();
        }
        finally
        {
            IsOpen = false;
            Closed?.Invoke();
        }
    }
}
