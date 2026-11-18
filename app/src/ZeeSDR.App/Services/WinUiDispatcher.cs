// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Dispatching;
using ZeeSDR.Shell.Engine;

namespace ZeeSDR.App.Services;

/// <summary>The shell's <see cref="IUiDispatcher"/> over the window's <see cref="DispatcherQueue"/>.</summary>
public sealed class WinUiDispatcher : IUiDispatcher
{
    private readonly DispatcherQueue queue;

    public WinUiDispatcher(DispatcherQueue queue)
    {
        this.queue = queue ?? throw new ArgumentNullException(nameof(queue));
    }

    public bool HasThreadAccess => queue.HasThreadAccess;

    /// <summary>
    /// False once the window has closed or the queue has shut down: the action is dropped. An action still queued when
    /// the window closes is dropped too (<see cref="UiLifetime"/>): view-model changes then reach bindings whose XAML may
    /// already be gone.
    /// </summary>
    public bool Post(Action action)
    {
        ArgumentNullException.ThrowIfNull(action);
        if (UiLifetime.IsClosed)
        {
            return false;
        }

        return queue.TryEnqueue(() =>
        {
            if (!UiLifetime.IsClosed)
            {
                action();
            }
        });
    }
}
