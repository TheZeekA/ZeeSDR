// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Engine;

namespace ZeeSDR.Shell.Tests.Fakes;

/// <summary>
/// A UI dispatcher for tests: <see cref="Post"/> (any thread) queues the action, and <see cref="RunAll"/> runs the
/// queue, including actions posted while it runs, on the calling thread. <see cref="HasThreadAccess"/> is true on the
/// thread that created it.
/// </summary>
internal sealed class QueueDispatcher : IUiDispatcher
{
    private readonly object gate = new();
    private readonly Queue<Action> queue = new();
    private readonly int uiThreadId = Environment.CurrentManagedThreadId;
    private int maxPending;
    private bool closed;

    public bool HasThreadAccess => Environment.CurrentManagedThreadId == uiThreadId;

    /// <summary>When true, <see cref="Post"/> refuses work (a dispatcher that has shut down).</summary>
    public bool Closed
    {
        get
        {
            lock (gate)
            {
                return closed;
            }
        }

        set
        {
            lock (gate)
            {
                closed = value;
            }
        }
    }

    /// <summary>Posts queued and not yet run.</summary>
    public int PendingCount
    {
        get
        {
            lock (gate)
            {
                return queue.Count;
            }
        }
    }

    /// <summary>The most posts that were ever queued at once.</summary>
    public int MaxPending
    {
        get
        {
            lock (gate)
            {
                return maxPending;
            }
        }
    }

    public bool Post(Action action)
    {
        ArgumentNullException.ThrowIfNull(action);
        lock (gate)
        {
            if (closed)
            {
                return false;
            }

            queue.Enqueue(action);
            maxPending = Math.Max(maxPending, queue.Count);
            return true;
        }
    }

    /// <summary>Runs the actions queued now, newest first (an out-of-order dispatcher). Returns how many ran.</summary>
    public int RunNewestFirst()
    {
        Action[] now;
        lock (gate)
        {
            now = [.. queue.Reverse()];
            queue.Clear();
        }

        foreach (Action a in now)
        {
            a();
        }

        return now.Length;
    }

    /// <summary>Runs queued actions until the queue is empty. Returns how many ran.</summary>
    public int RunAll()
    {
        int ran = 0;
        while (true)
        {
            Action next;
            lock (gate)
            {
                if (queue.Count == 0)
                {
                    return ran;
                }

                next = queue.Dequeue();
            }

            next();
            ran++;
        }
    }
}
