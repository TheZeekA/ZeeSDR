// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using System.Runtime.ExceptionServices;
using Microsoft.VisualStudio.TestTools.UnitTesting;

namespace ZeeSDR.Tests.Shared;

/// <summary>
/// Bounded waits for tests. A cooperative MSTest timeout can't stop a test blocked in native code, so every wait in
/// a test goes through these helpers with an explicit timeout below the test's own. Each throws
/// <see cref="AssertFailedException"/> ("timed out after &lt;t&gt;: &lt;what&gt;") and never blocks past the timeout.
/// </summary>
internal static class Bounded
{
    /// <summary>
    /// Bound for any wait whose condition depends on real file I/O or on thread-pool or background work. GitHub's hosted
    /// Windows runners stall for several seconds (a 5 MB write took 8 s, small fsynced saves 16 s, thread-pool starvation
    /// likewise), so a tight bound flakes. Passing waits return at once; only a real hang pays this. Tests that use it run
    /// with a timeout of at least 45 s (this bound plus synchronous flushes and reads).
    /// </summary>
    public static readonly TimeSpan Io = TimeSpan.FromSeconds(25);

    private static readonly TimeSpan PollInterval = TimeSpan.FromMilliseconds(10);

    /// <summary>
    /// Polls <paramref name="cond"/> on the calling thread until it is true. <paramref name="cond"/> must be cheap and
    /// non-blocking; wrap a call that may block in <see cref="Run{T}"/> instead.
    /// </summary>
    public static void Wait(Func<bool> cond, TimeSpan timeout, string what, CancellationToken ct = default)
    {
        ArgumentNullException.ThrowIfNull(cond);
        var sw = Stopwatch.StartNew();
        while (true)
        {
            if (cond())
            {
                return;
            }

            TimeSpan remaining = timeout - sw.Elapsed;
            if (remaining <= TimeSpan.Zero)
            {
                throw TimedOut(timeout, what);
            }

            ct.ThrowIfCancellationRequested();
            ct.WaitHandle.WaitOne(remaining < PollInterval ? remaining : PollInterval);
        }
    }

    /// <summary>Runs <paramref name="f"/> on a dedicated background thread and waits at most <paramref name="timeout"/>.</summary>
    public static T Run<T>(Func<T> f, TimeSpan timeout, string what, CancellationToken ct = default)
    {
        ArgumentNullException.ThrowIfNull(f);
        T result = default!;
        ExceptionDispatchInfo? error = null;
        using var done = new ManualResetEventSlim(false);
        var thread = new Thread(() =>
        {
            try
            {
                result = f();
            }
#pragma warning disable CA1031 // Rethrown on the caller's thread.
            catch (Exception ex)
#pragma warning restore CA1031
            {
                error = ExceptionDispatchInfo.Capture(ex);
            }
            finally
            {
                try
                {
                    done.Set();
                }
                catch (ObjectDisposedException)
                {
                    // The caller timed out and disposed the event; nothing waits any more.
                }
            }
        })
        {
            IsBackground = true,
            Name = "Bounded.Run: " + what,
        };
        thread.Start();

        int which = WaitHandle.WaitAny([done.WaitHandle, ct.WaitHandle], timeout);
        if (which == WaitHandle.WaitTimeout)
        {
            throw TimedOut(timeout, what);
        }

        if (which == 1)
        {
            ct.ThrowIfCancellationRequested();
        }

        error?.Throw();
        return result;
    }

    /// <summary>Runs <paramref name="f"/> on the thread pool and waits at most <paramref name="timeout"/>.</summary>
    public static async Task<T> RunAsync<T>(Func<Task<T>> f, TimeSpan timeout, string what, CancellationToken ct = default)
    {
        ArgumentNullException.ThrowIfNull(f);
        Task<T> task = Task.Run(f, CancellationToken.None);
        using var delayCts = CancellationTokenSource.CreateLinkedTokenSource(ct);
        Task delay = Task.Delay(timeout, delayCts.Token);
        Task first = await Task.WhenAny(task, delay).ConfigureAwait(false);
        if (first != task)
        {
            ct.ThrowIfCancellationRequested();
            throw TimedOut(timeout, what);
        }

        await delayCts.CancelAsync().ConfigureAwait(false);
        return await task.ConfigureAwait(false);
    }

    private static AssertFailedException TimedOut(TimeSpan timeout, string what) =>
        new($"timed out after {timeout.TotalMilliseconds:0} ms: {what}");
}
