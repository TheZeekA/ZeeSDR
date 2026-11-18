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

    /// <summary>False once the queue has shut down (the window is gone): the action is dropped.</summary>
    public bool Post(Action action)
    {
        ArgumentNullException.ThrowIfNull(action);
        return queue.TryEnqueue(() => action());
    }
}
