// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class EventPumpTests
{
    public TestContext TestContext { get; set; } = null!;

    private static EngineEvent Setting(string owner, string key, int value) =>
        new(EngineEventType.SettingChanged, owner, $"{{\"key\":\"{key}\",\"value\":{value}}}");

    private static EngineEvent Telemetry(string owner, string key, double value) =>
        new(EngineEventType.Telemetry, owner, $"{{\"owner\":\"{owner}\",\"key\":\"{key}\",\"value\":{value}}}");

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void DeliversInOrder()
    {
        var ui = new QueueDispatcher();
        var got = new List<EngineEvent>();
        var pump = new EventPump(ui, batch => got.AddRange(batch));
        var sent = new List<EngineEvent>();
        for (int i = 0; i < 1500; i++)
        {
            var e = i % 3 == 0
                ? new EngineEvent(EngineEventType.VfoChanged, "Radio", $"{{\"n\":{i}}}")
                : Setting("core", "k" + i, i);
            sent.Add(e);
            pump.Enqueue(e);
        }

        Assert.AreEqual(1, ui.PendingCount, "one outstanding post");
        ui.RunAll();
        CollectionAssert.AreEqual(sent, got);
        Assert.AreEqual(0, ui.PendingCount);

        // After the queue drained, a new event posts again.
        pump.Enqueue(Setting("core", "late", 1));
        Assert.AreEqual(1, ui.PendingCount);
        ui.RunAll();
        Assert.HasCount(1501, got);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void FloodIsBatched()
    {
        const int Threads = 4;
        const int PerThread = 25000;
        var ui = new QueueDispatcher();
        var batches = new List<int>();
        var got = new List<EngineEvent>();
        long enqueued = 0, delivered = 0;
        var pump = new EventPump(ui, batch =>
        {
            batches.Add(batch.Count);
            got.AddRange(batch);
            Interlocked.Add(ref delivered, batch.Count);
        });

        using var go = new ManualResetEventSlim(false);
        var producers = new Thread[Threads];
        CancellationToken ct = TestContext.CancellationToken;
        for (int t = 0; t < Threads; t++)
        {
            string owner = "owner" + t;
            producers[t] = new Thread(() =>
            {
                go.Wait(ct);
                for (int i = 0; i < PerThread; i++)
                {
                    // Stay well under EventPump.MaxPending (65 536): this test is about batching, not overflow
                    // (OverflowBecomesOneEventsDropped covers that).
                    while (Interlocked.Read(ref enqueued) - Interlocked.Read(ref delivered) > 40_000 &&
                           !ct.IsCancellationRequested)
                    {
                        Thread.Yield();
                    }

                    Interlocked.Increment(ref enqueued);
                    pump.Enqueue(Setting(owner, "gain", i));
                }
            })
            { IsBackground = true };
            producers[t].Start();
        }

        go.Set();
        Bounded.Wait(() =>
        {
            ui.RunAll();
            return got.Count == Threads * PerThread;
        }, TimeSpan.FromSeconds(8), "all 100 000 events delivered", TestContext.CancellationToken);

        Assert.IsLessThanOrEqualTo(1, ui.MaxPending, "at most one outstanding post");
        Assert.IsFalse(got.Exists(e => e.Type == EngineEventType.EventsDropped), "nothing dropped");
        Assert.IsGreaterThanOrEqualTo(196, batches.Count, "batches of at most 512");
        Assert.IsTrue(batches.TrueForAll(n => n is > 0 and <= 512), "every batch holds 1..512 events");
        for (int t = 0; t < Threads; t++)
        {
            string owner = "owner" + t;
            var mine = got.Where(e => e.Owner == owner).Select(ValueOf).ToList();
            CollectionAssert.AreEqual(Enumerable.Range(0, PerThread).ToList(), mine, $"{owner} in its own order");
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void TelemetryCoalescedPerKey()
    {
        var ui = new QueueDispatcher();
        var got = new List<EngineEvent>();
        var pump = new EventPump(ui, batch => got.AddRange(batch));
        var setting = Setting("Radio", "volume", 1);
        pump.Enqueue(Telemetry("Radio", "snrDb", 1));
        pump.Enqueue(setting);
        pump.Enqueue(Telemetry("Radio", "snrDb", 2));
        pump.Enqueue(Telemetry("Radio", "snrDb", 3));
        ui.RunAll();

        Assert.HasCount(2, got, "one telemetry event plus the SettingChanged");
        Assert.AreEqual(EngineEventType.Telemetry, got[0].Type, "telemetry keeps the position of the first");
        using (var doc = JsonDocument.Parse(got[0].PayloadJson))
        {
            Assert.AreEqual("snrDb", doc.RootElement.GetProperty("key").GetString());
            Assert.AreEqual(3, doc.RootElement.GetProperty("value").GetDouble(), "and the value of the last");
        }

        Assert.AreSame(setting, got[1]);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void TelemetryKeysAndOwnersAreSeparate()
    {
        var ui = new QueueDispatcher();
        var got = new List<EngineEvent>();
        var pump = new EventPump(ui, batch => got.AddRange(batch));
        pump.Enqueue(Telemetry("Radio", "snrDb", 1));
        pump.Enqueue(Telemetry("Radio", "signalDbfs", -40));
        pump.Enqueue(Telemetry("Other", "snrDb", 7));
        pump.Enqueue(new EngineEvent(EngineEventType.Telemetry, "Radio", "not json"));
        pump.Enqueue(new EngineEvent(EngineEventType.Telemetry, "Radio", "not json"));
        pump.Enqueue(Telemetry("Radio", "snrDb", 2));
        ui.RunAll();
        Assert.HasCount(5, got, "different keys and owners are kept; malformed payloads are never merged");
        Assert.Contains("2", got[0].PayloadJson);

        // Telemetry already delivered is not merged with later values.
        pump.Enqueue(Telemetry("Radio", "snrDb", 4));
        ui.RunAll();
        Assert.HasCount(6, got);
        Assert.AreEqual(4, ValueOf(got[5]));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ClosedDispatcherDropsAndRecovers()
    {
        var ui = new QueueDispatcher { Closed = true };
        var got = new List<EngineEvent>();
        var pump = new EventPump(ui, batch => got.AddRange(batch));
        pump.Enqueue(Setting("core", "a", 1));
        ui.Closed = false;
        pump.Enqueue(Setting("core", "b", 2));
        ui.RunAll();
        Assert.HasCount(1, got);
        Assert.Contains("\"b\"", got[0].PayloadJson);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void OverflowBecomesOneEventsDropped()
    {
        var ui = new QueueDispatcher();
        var got = new List<EngineEvent>();
        var pump = new EventPump(ui, batch => got.AddRange(batch));
        Assert.AreEqual(65536, EventPump.MaxPending);

        // The UI thread is stalled: fill the queue to the cap, then one more.
        for (int i = 0; i < EventPump.MaxPending; i++)
        {
            pump.Enqueue(Setting("core", "k", i));
        }

        var last = Setting("core", "after", 1);
        pump.Enqueue(last);
        ui.RunAll();

        Assert.HasCount(2, got, "the waiting events are replaced by one EventsDropped");
        Assert.AreEqual(EngineEventType.EventsDropped, got[0].Type);
        Assert.AreEqual("core", got[0].Owner);
        using (var doc = JsonDocument.Parse(got[0].PayloadJson))
        {
            Assert.AreEqual(65536, doc.RootElement.GetProperty("dropped").GetInt32());
        }

        Assert.AreSame(last, got[1], "the event that overflowed is kept, after the marker");

        // A second overflow before the UI drains adds to the waiting marker's count.
        got.Clear();
        for (int i = 0; i < EventPump.MaxPending + 1; i++)
        {
            pump.Enqueue(Setting("core", "k", i));
        }

        for (int i = 0; i < EventPump.MaxPending; i++)
        {
            pump.Enqueue(Setting("core", "k", i));
        }

        ui.RunAll();
        Assert.AreEqual(EngineEventType.EventsDropped, got[0].Type);
        using (var doc = JsonDocument.Parse(got[0].PayloadJson))
        {
            Assert.AreEqual(65536 + 65535, doc.RootElement.GetProperty("dropped").GetInt32(),
                "every discarded event is counted once");
        }

        Assert.AreEqual(1, got.Count(e => e.Type == EngineEventType.EventsDropped), "one marker");
        Assert.HasCount(3, got, "the marker plus the two events queued after the second overflow");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void TelemetryNeverMergesAcrossSourceStateChanges()
    {
        foreach (EngineEventType barrier in new[] { EngineEventType.SourceStopped, EngineEventType.SourceStarted,
                     EngineEventType.DeviceLost, EngineEventType.EventsDropped })
        {
            var ui = new QueueDispatcher();
            var got = new List<EngineEvent>();
            var pump = new EventPump(ui, batch => got.AddRange(batch));
            pump.Enqueue(Telemetry("Radio", "snrDb", 1));
            var stop = new EngineEvent(barrier, "File", "{}");
            pump.Enqueue(stop);
            pump.Enqueue(Telemetry("Radio", "snrDb", 2));
            pump.Enqueue(Telemetry("Radio", "snrDb", 3));
            ui.RunAll();

            Assert.HasCount(3, got, barrier.ToString());
            Assert.AreEqual(1, ValueOf(got[0]), $"{barrier}: the value before is not overwritten by a later one");
            Assert.AreSame(stop, got[1]);
            Assert.AreEqual(3, ValueOf(got[2]), $"{barrier}: values after merge among themselves, after the barrier");
        }
    }

    private static int ValueOf(EngineEvent e)
    {
        using var doc = JsonDocument.Parse(e.PayloadJson);
        return (int)doc.RootElement.GetProperty("value").GetDouble();
    }
}
