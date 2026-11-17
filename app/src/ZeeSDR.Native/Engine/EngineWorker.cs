// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using ZeeSDR.Native.Interop;

namespace ZeeSDR.Native.Engine;

/// <summary>
/// The one thread every <c>zse_*</c> call runs on (MTA, background). Jobs run in FIFO order, with two kinds coalesced:
/// <list type="bullet">
/// <item>the view window (<see cref="PostView"/>): only the latest pending one runs, ahead of queued jobs but never
/// two views in a row while a job waits;</item>
/// <item>setting values (<see cref="PostSetValue"/>): only the latest pending value per <c>(owner, key)</c> runs. A newer
/// value moves the setting to the back of the queue, and the replaced value's <c>done</c> still runs, with status 0 and
/// message <c>"superseded"</c>.</item>
/// </list>
/// A job running longer than <see cref="BusyThreshold"/> raises <see cref="Busy"/>(true), then (false) when it ends.
/// <see cref="Stop"/> refuses new work, lets the current job finish, drops the queue (pending <see cref="Invoke{T}"/>
/// tasks are cancelled, pending sets report status 100 = Unavailable), runs a final job on this thread and joins it.
/// </summary>
public sealed class EngineWorker
{
    /// <summary>A job running longer than this raises <see cref="Busy"/>.</summary>
    public static readonly TimeSpan BusyThreshold = TimeSpan.FromSeconds(15);

    /// <summary><c>EngineStatus.Unavailable</c>: the status of a set the worker refused or dropped.</summary>
    internal const int StatusUnavailable = 100;

    internal const string StoppingMessage = "the radio engine is shutting down";

    private readonly object gate = new();
    private readonly LinkedList<Item> queue = new();
    private readonly Dictionary<(string Owner, string Key), LinkedListNode<Item>> pendingSets = [];
    private readonly Thread thread;
    private readonly TimeProvider time;
    private readonly ITimer busyTimer;
    private readonly object busyGate = new();
    private (double Offset, double Span)? pendingView;
    private bool stopRequested;
    private Action? finalJob;
    private bool jobRunning;
    private long jobStart;
    private bool busyRaised;

    public EngineWorker(string name = "ZeeSDR engine worker", TimeProvider? time = null)
    {
        this.time = time ?? TimeProvider.System;
        busyTimer = this.time.CreateTimer(_ => OnBusyTimer(), null, Timeout.InfiniteTimeSpan, Timeout.InfiniteTimeSpan);
        ViewJob = DefaultViewJob;
        SetValueJob = DefaultSetValueJob;
        thread = new Thread(Loop) { IsBackground = true, Name = name };
        thread.SetApartmentState(ApartmentState.MTA);
        thread.Start();
    }

    /// <summary>
    /// True once a job has run for <see cref="BusyThreshold"/>, false when that job ends. Raised on a timer thread
    /// (true) or the worker (false), under a lock that keeps the two in order: handlers must not block.
    /// </summary>
    public event Action<bool>? Busy;

    /// <summary>Where failures are reported (a failed view, a throwing callback). Any thread; must not throw.</summary>
    public Action<string> Log { get; set; } = static s => Trace.WriteLine("ZeeSDR engine worker: " + s);

    /// <summary>Test-only: runs on the worker before each job with "view", "set" or "job".</summary>
    internal Action<string>? JobRanForTest { get; set; }

    /// <summary>Test-only seam: what a view job does (default: <c>zse_set_view</c>).</summary>
    internal Action<double, double> ViewJob { get; set; }

    /// <summary>Test-only seam: what a set job does (default: <c>zse_set_value</c>), returning (status, message).</summary>
    internal Func<string, string, string, (int Status, string Message)> SetValueJob { get; set; }

    internal bool StopRequested
    {
        get
        {
            lock (gate)
            {
                return stopRequested;
            }
        }
    }

    internal bool IsWorkerThread => Thread.CurrentThread == thread;

    /// <summary>Test-only: no job is running (its end, including the Busy bookkeeping, has completed) and none waits.</summary>
    internal bool IsIdleForTest
    {
        get
        {
            lock (gate)
            {
                lock (busyGate)
                {
                    return !jobRunning && queue.Count == 0 && pendingView is null;
                }
            }
        }
    }

    /// <summary>
    /// Queues <paramref name="job"/>. The task completes with its result or exception, never on the worker thread
    /// (continuations run asynchronously). After <see cref="Stop"/> (or if the job is dropped by it) the task is
    /// cancelled.
    /// </summary>
    public Task<T> Invoke<T>(Func<T> job)
    {
        ArgumentNullException.ThrowIfNull(job);
        var item = new JobItem<T>(job);
        lock (gate)
        {
            if (stopRequested)
            {
                return Task.FromCanceled<T>(new CancellationToken(true));
            }

            queue.AddLast(item);
            Monitor.Pulse(gate);
        }

        return item.Task;
    }

    /// <summary>Sets the engine's view window; only the latest pending one runs. Ignored after <see cref="Stop"/>.</summary>
    public void PostView(double offsetHz, double spanHz)
    {
        lock (gate)
        {
            if (stopRequested)
            {
                return;
            }

            pendingView = (offsetHz, spanHz);
            Monitor.Pulse(gate);
        }
    }

    /// <summary>
    /// Sets a value; only the latest pending value per <c>(owner, key)</c> is sent. <paramref name="done"/> runs on the
    /// worker with the engine status and message (status 0, <c>"superseded"</c> when a newer value replaced it). After
    /// <see cref="Stop"/> it runs at once on the caller with status 100 (Unavailable).
    /// </summary>
    public void PostSetValue(string owner, string key, string json, Action<int, string> done)
    {
        ArgumentNullException.ThrowIfNull(owner);
        ArgumentNullException.ThrowIfNull(key);
        ArgumentNullException.ThrowIfNull(json);
        ArgumentNullException.ThrowIfNull(done);
        lock (gate)
        {
            if (!stopRequested)
            {
                var item = new SetItem(owner, key, json, done);
                if (pendingSets.Remove((owner, key), out LinkedListNode<Item>? old))
                {
                    queue.Remove(old);
                    var replaced = (SetItem)old.Value;
                    item.Superseded.AddRange(replaced.Superseded);
                    item.Superseded.Add(replaced.Done);
                }

                pendingSets[(owner, key)] = queue.AddLast(item);
                Monitor.Pulse(gate);
                return;
            }
        }

        SafeDone(done, StatusUnavailable, StoppingMessage);
    }

    /// <summary>
    /// Refuses new work, lets the current job finish, drops the queue, runs <paramref name="finalJob"/> on the worker
    /// and waits at most <paramref name="timeout"/> for the thread to end. Returns false if it did not (a job is
    /// stuck): the thread is then left running. Blocks, so never call it on the UI thread (nor on the worker).
    /// A second call keeps the first final job and only waits again.
    /// </summary>
    public bool Stop(Action finalJob, TimeSpan timeout)
    {
        ArgumentNullException.ThrowIfNull(finalJob);
        if (IsWorkerThread)
        {
            throw new InvalidOperationException("EngineWorker.Stop must not be called on the worker thread");
        }

        lock (gate)
        {
            if (!stopRequested)
            {
                stopRequested = true;
                this.finalJob = finalJob;
                Monitor.PulseAll(gate);
            }
        }

        return thread.Join(timeout);
    }

    private void Loop()
    {
        bool lastWasView = false;
        while (true)
        {
            Item? item = null;
            (double Offset, double Span)? view = null;
            lock (gate)
            {
                while (!stopRequested && pendingView is null && queue.Count == 0)
                {
                    Monitor.Wait(gate);
                }

                if (stopRequested)
                {
                    break;
                }

                // A pending view goes ahead of queued jobs, but at most one view runs between two jobs, so a stream of
                // views (a drag-zoom) cannot starve the queue.
                if (pendingView is not null && (queue.Count == 0 || !lastWasView))
                {
                    view = pendingView;
                    pendingView = null;
                    lastWasView = true;
                }
                else
                {
                    item = queue.First!.Value;
                    queue.RemoveFirst();
                    lastWasView = false;
                    if (item is SetItem set)
                    {
                        pendingSets.Remove((set.Owner, set.Key));
                    }
                }
            }

            BeginJob();
            try
            {
                if (view is { } v)
                {
                    Note("view");
                    RunView(v.Offset, v.Span);
                }
                else
                {
                    Note(item is SetItem ? "set" : "job");
                    item!.Run(this);
                }
            }
            finally
            {
                EndJob();
            }
        }

        List<Item> dropped;
        Action? last;
        lock (gate)
        {
            dropped = [.. queue];
            queue.Clear();
            pendingSets.Clear();
            pendingView = null;
            last = finalJob;
        }

        foreach (Item d in dropped)
        {
            d.Drop(this);
        }

        BeginJob();
        try
        {
            last?.Invoke();
        }
#pragma warning disable CA1031 // The final job's failure is reported; the worker must still end.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            SafeLog("the final job failed: " + ex);
        }
        finally
        {
            EndJob();
            busyTimer.Dispose();
        }
    }

    private void Note(string kind)
    {
        try
        {
            JobRanForTest?.Invoke(kind);
        }
#pragma warning disable CA1031 // Test hook: never let it break the worker.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            SafeLog("JobRanForTest threw: " + ex.Message);
        }
    }

    private void RunView(double offset, double span)
    {
        try
        {
            ViewJob(offset, span);
        }
#pragma warning disable CA1031 // A failed view is reported; the worker carries on.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            SafeLog("view job failed: " + ex.Message);
        }
    }

    private void DefaultViewJob(double offset, double span)
    {
        ZseStatus st = ZseApi.zse_set_view(offset, span);
        if (st != ZseStatus.Ok)
        {
            SafeLog($"zse_set_view({offset}, {span}): {st} {NativeJson.LastZseError()}");
        }
    }

    private static (int Status, string Message) DefaultSetValueJob(string owner, string key, string json)
    {
        ZseStatus st = ZseApi.zse_set_value(owner, key, json);
        return ((int)st, st == ZseStatus.Ok ? "" : NativeJson.LastZseError());
    }

    private void BeginJob()
    {
        lock (busyGate)
        {
            jobRunning = true;
            jobStart = time.GetTimestamp();
        }

        busyTimer.Change(BusyThreshold, Timeout.InfiniteTimeSpan);
    }

    private void EndJob()
    {
        busyTimer.Change(Timeout.InfiniteTimeSpan, Timeout.InfiniteTimeSpan);
        lock (busyGate)
        {
            jobRunning = false;
            if (busyRaised)
            {
                busyRaised = false;
                RaiseBusy(false);
            }
        }
    }

    private void OnBusyTimer()
    {
        lock (busyGate)
        {
            // A stale tick from an earlier job's arming is ignored: the job's own start time decides.
            if (!jobRunning || busyRaised || time.GetElapsedTime(jobStart) < BusyThreshold)
            {
                return;
            }

            busyRaised = true;
            RaiseBusy(true);
        }
    }

    // Under busyGate, so true and false are raised in order.
    private void RaiseBusy(bool busy)
    {
        try
        {
            Busy?.Invoke(busy);
        }
#pragma warning disable CA1031 // A handler's failure must not break the worker or the timer.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            SafeLog("a Busy handler threw: " + ex.Message);
        }
    }

    private void SafeDone(Action<int, string> done, int status, string message)
    {
        try
        {
            done(status, message);
        }
#pragma warning disable CA1031 // A callback's failure must not break the worker.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            SafeLog("a set callback threw: " + ex.Message);
        }
    }

    private void SafeLog(string message)
    {
        try
        {
            Log(message);
        }
#pragma warning disable CA1031 // Logging must never throw into the worker.
        catch (Exception)
#pragma warning restore CA1031
        {
        }
    }

    private abstract class Item
    {
        public abstract void Run(EngineWorker w);

        public abstract void Drop(EngineWorker w);
    }

    private sealed class JobItem<T>(Func<T> job) : Item
    {
        private readonly TaskCompletionSource<T> tcs = new(TaskCreationOptions.RunContinuationsAsynchronously);

        public Task<T> Task => tcs.Task;

        public override void Run(EngineWorker w)
        {
            try
            {
                tcs.TrySetResult(job());
            }
#pragma warning disable CA1031 // Handed to the caller through the task.
            catch (Exception ex)
#pragma warning restore CA1031
            {
                tcs.TrySetException(ex);
            }
        }

        public override void Drop(EngineWorker w) => tcs.TrySetCanceled();
    }

    private sealed class SetItem(string owner, string key, string json, Action<int, string> done) : Item
    {
        public string Owner { get; } = owner;

        public string Key { get; } = key;

        public Action<int, string> Done { get; } = done;

        public List<Action<int, string>> Superseded { get; } = [];

        public override void Run(EngineWorker w)
        {
            NotifySuperseded(w);
            (int Status, string Message) r;
            try
            {
                r = w.SetValueJob(Owner, Key, json);
            }
#pragma warning disable CA1031 // Reported through done as an internal error.
            catch (Exception ex)
#pragma warning restore CA1031
            {
                r = ((int)ZseStatus.Internal, ex.Message);
            }

            w.SafeDone(Done, r.Status, r.Message);
        }

        public override void Drop(EngineWorker w)
        {
            NotifySuperseded(w);
            w.SafeDone(Done, StatusUnavailable, StoppingMessage);
        }

        private void NotifySuperseded(EngineWorker w)
        {
            foreach (Action<int, string> s in Superseded)
            {
                w.SafeDone(s, 0, "superseded");
            }
        }
    }
}
