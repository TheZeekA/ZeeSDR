// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Concurrent;
using System.Diagnostics;
using Microsoft.Extensions.Time.Testing;
using ZeeSDR.Native.Engine;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Native.Tests;

[TestClass]
public class EngineWorkerTests
{
    private static readonly TimeSpan Wait = TimeSpan.FromSeconds(5);

    public TestContext TestContext { get; set; } = null!;

    private CancellationToken Ct => TestContext.CancellationToken;

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public async Task RunsJobsFifoOnOneThread()
    {
        var w = new EngineWorker("test worker");
        try
        {
            var order = new ConcurrentQueue<int>();
            var tasks = new List<Task<int>>();
            for (int i = 0; i < 200; i++)
            {
                int n = i;
                tasks.Add(w.Invoke(() =>
                {
                    order.Enqueue(n);
                    return Environment.CurrentManagedThreadId;
                }));
            }

            int[] ids = await Bounded.RunAsync(() => Task.WhenAll(tasks), Wait, "200 jobs", Ct);
            Assert.HasCount(1, ids.Distinct().ToList(), "one thread");
            Assert.AreNotEqual(Environment.CurrentManagedThreadId, ids[0]);
            CollectionAssert.AreEqual(Enumerable.Range(0, 200).ToList(), order.ToList(), "FIFO");
        }
        finally
        {
            StopQuietly(w);
        }
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public async Task JobExceptionFaultsItsTaskOnly()
    {
        var w = new EngineWorker("test worker");
        try
        {
            Task<int> bad = w.Invoke<int>(() => throw new InvalidOperationException("boom"));
            int ok = await Bounded.RunAsync(() => w.Invoke(() => 7), Wait, "a job after a throwing one", Ct);
            Assert.AreEqual(7, ok);
            await Assert.ThrowsExactlyAsync<InvalidOperationException>(() => bad);
        }
        finally
        {
            StopQuietly(w);
        }
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public async Task ViewIsCoalesced()
    {
        var w = new EngineWorker("test worker");
        try
        {
            var views = new ConcurrentQueue<(double, double)>();
            var ran = new ConcurrentQueue<string>();
            w.ViewJob = (o, s) => views.Enqueue((o, s));
            w.JobRanForTest = ran.Enqueue;
            using var started = new ManualResetEventSlim(false);
            Task<int> block = w.Invoke(() =>
            {
                started.Set();
                Thread.Sleep(300);
                return 0;
            });
            Bounded.Wait(() => started.IsSet, Wait, "the blocking job started", Ct);
            for (int i = 0; i < 100; i++)
            {
                w.PostView(i, 1000 + i);
            }

            await Bounded.RunAsync(() => block, Wait, "the blocking job", Ct);
            await Bounded.RunAsync(() => w.Invoke(() => 0), Wait, "a job after the views", Ct);
            Assert.HasCount(1, views, "exactly one view ran");
            Assert.AreEqual((99.0, 1099.0), views.Single(), "the last one");
            Assert.AreEqual(1, ran.Count(r => r == "view"));
        }
        finally
        {
            StopQuietly(w);
        }
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public async Task ViewsDoNotStarveJobs()
    {
        var w = new EngineWorker("test worker");
        using var stop = new CancellationTokenSource();
        Thread? poster = null;
        try
        {
            var kinds = new ConcurrentQueue<string>();
            w.JobRanForTest = kinds.Enqueue;
            w.ViewJob = (_, _) => Thread.Sleep(1);
            using var started = new ManualResetEventSlim(false);
            using var release = new ManualResetEventSlim(false);
            Task<int> block = w.Invoke(() =>
            {
                started.Set();
                release.Wait(TimeSpan.FromSeconds(10));
                return 0;
            });
            Bounded.Wait(() => started.IsSet, Wait, "the blocking job started", Ct);
            Task<int> queued = w.Invoke(() => 42);

            // Views arrive continuously (a drag-zoom), so a view is almost always pending.
            int posted = 0;
            CancellationToken stopToken = stop.Token;
            poster = new Thread(() =>
            {
                double i = 0;
                while (!stopToken.IsCancellationRequested)
                {
                    w.PostView(i++, 1000);
                    Interlocked.Increment(ref posted);
                    Thread.SpinWait(50);
                }
            })
            { IsBackground = true };
            poster.Start();
            Bounded.Wait(() => Volatile.Read(ref posted) > 0, Wait, "views are arriving", Ct);
            release.Set();

            Assert.AreEqual(42, await Bounded.RunAsync(() => queued, TimeSpan.FromSeconds(3),
                "a queued job runs while views keep arriving", Ct));
            Assert.IsGreaterThanOrEqualTo(1, kinds.Count(k => k == "view"), "views ran too");
            await block;
        }
        finally
        {
            await stop.CancelAsync();
            poster?.Join(TimeSpan.FromSeconds(2));
            StopQuietly(w);
        }
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public async Task SetValueCoalescedPerKey()
    {
        var w = new EngineWorker("test worker");
        try
        {
            var sets = new ConcurrentQueue<(string Owner, string Key, string Json)>();
            w.SetValueJob = (o, k, j) =>
            {
                sets.Enqueue((o, k, j));
                return (0, "");
            };
            int workerId = await Bounded.RunAsync(() => w.Invoke(() => Environment.CurrentManagedThreadId), Wait, "id", Ct);
            using var started = new ManualResetEventSlim(false);
            using var release = new ManualResetEventSlim(false);
            Task<int> block = w.Invoke(() =>
            {
                started.Set();
                release.Wait(TimeSpan.FromSeconds(10));
                return 0;
            });
            Bounded.Wait(() => started.IsSet, Wait, "the blocking job started", Ct);

            var doneA = new ConcurrentQueue<(int Index, int Status, string Message, int Thread)>();
            var doneB = new ConcurrentQueue<(int Status, string Message)>();
            for (int i = 0; i < 50; i++)
            {
                int n = i;
                w.PostSetValue("Radio", "A", n.ToString(System.Globalization.CultureInfo.InvariantCulture),
                    (st, msg) => doneA.Enqueue((n, st, msg, Environment.CurrentManagedThreadId)));
            }

            w.PostSetValue("Radio", "B", "true", (st, msg) => doneB.Enqueue((st, msg)));
            release.Set();
            await Bounded.RunAsync(() => block, Wait, "the blocking job", Ct);
            await Bounded.RunAsync(() => w.Invoke(() => 0), Wait, "a job after the sets", Ct);

            CollectionAssert.AreEqual(new[] { ("Radio", "A", "49"), ("Radio", "B", "true") }, sets.ToArray(),
                "A's last value and B ran");
            Assert.HasCount(50, doneA, "every done callback ran");
            Assert.IsTrue(doneA.All(d => d.Status == 0), "all Ok");
            Assert.IsTrue(doneA.Where(d => d.Index < 49).All(d => d.Message == "superseded"), "superseded");
            Assert.AreEqual("", doneA.Single(d => d.Index == 49).Message);
            Assert.IsTrue(doneA.All(d => d.Thread == workerId), "done runs on the worker");
            Assert.AreEqual((0, ""), doneB.Single());
        }
        finally
        {
            StopQuietly(w);
        }
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public async Task LongJobRaisesBusy()
    {
        var time = new FakeTimeProvider();
        var w = new EngineWorker("test worker", time);
        try
        {
            var busy = new ConcurrentQueue<bool>();
            w.Busy += busy.Enqueue;
            await Bounded.RunAsync(() => w.Invoke(() => 0), Wait, "a short job", Ct);
            Bounded.Wait(() => w.IsIdleForTest, Wait, "the worker is idle (the short job has fully ended)", Ct);
            time.Advance(TimeSpan.FromSeconds(20));
            Assert.IsEmpty(busy, "a short job never raises Busy");

            using var started = new ManualResetEventSlim(false);
            using var release = new ManualResetEventSlim(false);
            Task<int> block = w.Invoke(() =>
            {
                started.Set();
                release.Wait(TimeSpan.FromSeconds(10));
                return 0;
            });
            Bounded.Wait(() => started.IsSet, Wait, "the long job started", Ct);
            time.Advance(TimeSpan.FromSeconds(14));
            Assert.IsEmpty(busy, "not before 15 s");
            time.Advance(TimeSpan.FromSeconds(2));
            Bounded.Wait(() => busy.Count == 1, Wait, "Busy(true)", Ct);
            Assert.IsTrue(busy.Single());
            release.Set();
            await Bounded.RunAsync(() => block, Wait, "the long job", Ct);
            Bounded.Wait(() => busy.Count == 2, Wait, "Busy(false)", Ct);
            CollectionAssert.AreEqual(new List<bool> { true, false }, busy.ToList());
            Assert.AreEqual(EngineWorker.BusyThreshold, TimeSpan.FromSeconds(15));
        }
        finally
        {
            StopQuietly(w);
        }
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public async Task StopRunsFinalJobOnWorkerThread()
    {
        var w = new EngineWorker("test worker");
        int workerId = await Bounded.RunAsync(() => w.Invoke(() => Environment.CurrentManagedThreadId), Wait, "id", Ct);
        int finalId = 0;
        bool joined = Bounded.Run(() => w.Stop(() => finalId = Environment.CurrentManagedThreadId, Wait), Wait, "Stop", Ct);
        Assert.IsTrue(joined);
        Assert.AreEqual(workerId, finalId);

        Task<int> late = w.Invoke(() => 1);
        Assert.IsTrue(late.IsCanceled, "work after Stop is refused");
        int lateStatus = -1;
        w.PostSetValue("core", "x", "1", (st, _) => lateStatus = st);
        Assert.AreEqual(100, lateStatus, "a refused set reports Unavailable");
        w.PostView(0, 1); // ignored, never throws
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public async Task StopDropsPendingWork()
    {
        var w = new EngineWorker("test worker");
        using var started = new ManualResetEventSlim(false);
        using var release = new ManualResetEventSlim(false);
        Task<int> block = w.Invoke(() =>
        {
            started.Set();
            release.Wait(TimeSpan.FromSeconds(10));
            return 1;
        });
        Bounded.Wait(() => started.IsSet, Wait, "the blocking job started", Ct);
        Task<int> pending = w.Invoke(() => 2);
        var setDone = new ConcurrentQueue<int>();
        w.PostSetValue("core", "x", "1", (st, _) => setDone.Enqueue(st));
        bool finalRan = false;
        Task<bool> stop = Task.Run(() => w.Stop(() => finalRan = true, Wait), Ct);
        Bounded.Wait(() => w.StopRequested, Wait, "Stop requested", Ct);
        release.Set();
        Assert.IsTrue(await Bounded.RunAsync(() => stop, Wait, "Stop", Ct));
        Assert.AreEqual(1, await block, "the current job finishes");
        Assert.IsTrue(pending.IsCanceled, "pending jobs are cancelled");
        CollectionAssert.AreEqual(new List<int> { 100 }, setDone.ToList(), "pending sets report Unavailable");
        Assert.IsTrue(finalRan);
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void StopTimesOutOnStuckJob()
    {
        var w = new EngineWorker("test worker");
        using var started = new ManualResetEventSlim(false);
        using var release = new ManualResetEventSlim(false);
        try
        {
            _ = w.Invoke(() =>
            {
                started.Set();
                release.Wait(TimeSpan.FromSeconds(15));
                return 0;
            });
            Bounded.Wait(() => started.IsSet, Wait, "the stuck job started", Ct);
            var sw = Stopwatch.StartNew();
            bool joined = Bounded.Run(() => w.Stop(() => { }, TimeSpan.FromMilliseconds(200)),
                TimeSpan.FromSeconds(2), "Stop on a stuck job", Ct);
            Assert.IsFalse(joined, "the join timed out");
            Assert.IsLessThan(TimeSpan.FromSeconds(2), sw.Elapsed);
        }
        finally
        {
            release.Set();
        }
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public async Task ApartmentIsMta()
    {
        var w = new EngineWorker("test worker");
        try
        {
            var (apartment, background, name) = await Bounded.RunAsync(() => w.Invoke(() =>
                (Thread.CurrentThread.GetApartmentState(), Thread.CurrentThread.IsBackground, Thread.CurrentThread.Name)),
                Wait, "apartment", Ct);
            Assert.AreEqual(ApartmentState.MTA, apartment);
            Assert.IsTrue(background);
            Assert.AreEqual("test worker", name);
        }
        finally
        {
            StopQuietly(w);
        }
    }

    private void StopQuietly(EngineWorker w) =>
        Assert.IsTrue(Bounded.Run(() => w.Stop(() => { }, Wait), TimeSpan.FromSeconds(8), "Stop", Ct), "worker joined");
}
