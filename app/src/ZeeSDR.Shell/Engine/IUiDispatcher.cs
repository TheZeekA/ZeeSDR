// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Engine;

/// <summary>Posts work to the UI thread. In the app it wraps the window's DispatcherQueue.</summary>
public interface IUiDispatcher
{
    /// <summary>True on the UI thread.</summary>
    bool HasThreadAccess { get; }

    /// <summary>Queues <paramref name="action"/> to run on the UI thread. False if the dispatcher has shut down.</summary>
    bool Post(Action action);
}
