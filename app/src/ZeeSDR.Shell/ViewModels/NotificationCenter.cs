// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.ObjectModel;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>How serious a notification is (maps to the InfoBar severity).</summary>
public enum NotificationSeverity { Informational, Success, Warning, Error }

/// <summary>A button on a notification. <see cref="Execute"/> runs on the UI thread.</summary>
public sealed record NotificationAction(string Label, Func<Task> Execute);

/// <summary>A message for the user with optional actions. One per <see cref="Id"/> is visible at a time.</summary>
public sealed record ShellNotification(string Id, NotificationSeverity Severity, string Title, string Message, IReadOnlyList<NotificationAction> Actions);

/// <summary>The notifications shown over the waterfall: at most three, newest first, one per id. UI thread only.</summary>
public sealed class NotificationCenter
{
    /// <summary>The most notifications visible at once.</summary>
    public const int MaxVisible = 3;

    public ObservableCollection<ShellNotification> Visible { get; } = [];

    /// <summary>Shows <paramref name="n"/> on top. It replaces a visible one with the same id; the oldest beyond three goes.</summary>
    public void Show(ShellNotification n)
    {
        ArgumentNullException.ThrowIfNull(n);
        Dismiss(n.Id);
        Visible.Insert(0, n);
        while (Visible.Count > MaxVisible)
        {
            Visible.RemoveAt(Visible.Count - 1);
        }
    }

    /// <summary>Removes the notification with <paramref name="id"/>, if it is visible.</summary>
    public void Dismiss(string id)
    {
        for (int i = Visible.Count - 1; i >= 0; i--)
        {
            if (string.Equals(Visible[i].Id, id, StringComparison.Ordinal))
            {
                Visible.RemoveAt(i);
            }
        }
    }
}
