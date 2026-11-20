// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Concurrent;
using System.Diagnostics;
using System.Text.Json;
using ZeeSDR.Native.Engine;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Native.Tests;

/// <summary>EngineHost on the shared engine (<see cref="EngineFixture"/>): File source running, audio "None".</summary>
[TestClass]
public class EngineHostTests
{
    private static readonly TimeSpan Wait = TimeSpan.FromSeconds(5);

    public TestContext TestContext { get; set; } = null!;

    private CancellationToken Ct => TestContext.CancellationToken;

    private static EngineHost Host => EngineFixture.Host;

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void NonAsciiConfigDirWorks()
    {
        Assert.IsTrue(EngineFixture.InitResult.Ok, EngineFixture.InitResult.Message);
        Assert.IsTrue(Host.IsInitialised);
        StringAssert.Contains(EngineFixture.ConfigDir, "tëst-ζ");
        Assert.IsTrue(File.Exists(Path.Combine(EngineFixture.ConfigDir, "config.json")), "config.json written");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task InitTwiceIsRefused()
    {
        EngineResult r = await Step(() => Host.InitAsync(EngineFixture.ConfigDir, "x"), "second init");
        Assert.AreEqual(EngineStatus.AlreadyInitialized, r.Status);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task OwnersIncludeCoreRadioAndSources()
    {
        EngineResult<IReadOnlyList<string>> r = await Step(() => Host.ListOwnersAsync(), "owners");
        Assert.IsTrue(r.Ok, r.Message);
        foreach (string owner in new[] { "core", "Radio", "source.File", "source.RTL-SDR", "source.RTL-TCP" })
        {
            Assert.Contains(owner, r.Value!, $"{owner} in [{string.Join(", ", r.Value!)}]");
        }

        // The audio sink owns settings only while it is the stream's sink: the fixture listed the owners right after
        // zse_init (sink "Audio"), before switching the sink to "None" so the tests never play sound.
        Assert.Contains("sink.Radio.Audio", EngineFixture.OwnersAfterInit,
            $"sink.Radio.Audio in [{string.Join(", ", EngineFixture.OwnersAfterInit)}]");
        Assert.DoesNotContain("sink.Radio.Audio", r.Value!, "gone while the sink is None");

        EngineResult<IReadOnlyList<string>> sources = await Step(() => Host.ListSourcesAsync(), "sources");
        Assert.Contains("File", sources.Value!);
        EngineResult<string?> selected = await Step(() => Host.GetSelectedSourceAsync(), "selected");
        Assert.AreEqual("File", selected.Value, "RTL-TCP never becomes the default source (R2)");
    }

    /// <summary>ABI 3 zse_call on the real scanner's "hits" method (ruling B2).</summary>
    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task CallRunsAModuleMethod()
    {
        EngineResult<string> r = await Step(() => Host.CallAsync("Scanner", "hits", "{\"sinceSeq\":0}"), "hits");
        Assert.IsTrue(r.Ok, r.Message);
        using var doc = JsonDocument.Parse(r.Value!);
        Assert.AreEqual(JsonValueKind.Array, doc.RootElement.GetProperty("hits").ValueKind);
        Assert.IsTrue(doc.RootElement.TryGetProperty("lastSeq", out _));

        Assert.AreEqual(EngineStatus.NotFound, (await Step(() => Host.CallAsync("Nobody", "hits", null), "no owner")).Status);
        Assert.AreEqual(EngineStatus.NotFound, (await Step(() => Host.CallAsync("Scanner", "nope", null), "no method")).Status);
        EngineResult<string> bad = await Step(() => Host.CallAsync("Scanner", "hits", "{"), "bad json");
        Assert.AreEqual(EngineStatus.InvalidArg, bad.Status);
        Assert.IsFalse(string.IsNullOrEmpty(bad.Message), "the engine says why");
    }

    /// <summary>
    /// A result bigger than the first buffer: zse_call reports BUFFER_TOO_SMALL after running once, and the host fetches
    /// the kept result with zse_last_call_result instead of calling the method again.
    /// </summary>
    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task CallFetchesTheKeptResultWhenTheBufferIsTooSmall()
    {
        EngineResult<string> big = await Step(() => Host.CallAsync("Scanner", "hits", "{\"sinceSeq\":0}"), "hits");
        int saved = EngineHost.CallInitialCapacity;
        EngineHost.CallInitialCapacity = 8;
        try
        {
            EngineResult<string> small = await Step(() => Host.CallAsync("Scanner", "hits", "{\"sinceSeq\":0}"), "hits, tiny buffer");
            Assert.IsTrue(small.Ok, small.Message);
            Assert.AreEqual(big.Value, small.Value);
        }
        finally
        {
            EngineHost.CallInitialCapacity = saved;
        }
    }

    /// <summary>
    /// The method runs exactly once whatever the result size: counted through the zse_call seam, with a result that
    /// doesn't fit the first buffer (the kept result is read instead), one that fits, and a refusal.
    /// </summary>
    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public unsafe void CallRunsTheMethodOnce()
    {
        const string Result = "{\"hits\":[],\"firstSeq\":0,\"lastSeq\":42}";
        byte[] utf8 = System.Text.Encoding.UTF8.GetBytes(Result + "\0");
        int calls = 0, reads = 0;
        ZeeSDR.Native.Interop.ZseStatus status = ZeeSDR.Native.Interop.ZseStatus.Ok;
        EngineHost.CallFn call = (string owner, string method, string? p, byte* buf, nuint cap, out nuint needed) =>
        {
            calls++;
            needed = (nuint)utf8.Length;
            if (status != ZeeSDR.Native.Interop.ZseStatus.Ok)
            {
                return status;
            }

            if (cap < (nuint)utf8.Length)
            {
                return ZeeSDR.Native.Interop.ZseStatus.BufferTooSmall;
            }

            utf8.CopyTo(new Span<byte>(buf, (int)cap));
            return ZeeSDR.Native.Interop.ZseStatus.Ok;
        };
        ZeeSDR.Native.Interop.FetchFn last = (byte* buf, nuint cap, out nuint needed) =>
        {
            reads++;
            needed = (nuint)utf8.Length;
            if (cap < (nuint)utf8.Length)
            {
                return (int)ZeeSDR.Native.Interop.ZseStatus.BufferTooSmall;
            }

            utf8.CopyTo(new Span<byte>(buf, (int)cap));
            return 0;
        };

        var small = EngineHost.CallOnce(call, last, "Scanner", "hits", null, 8);
        Assert.AreEqual((ZeeSDR.Native.Interop.ZseStatus.Ok, Result), small);
        Assert.AreEqual(1, calls, "the method ran once; its kept result was read");
        Assert.IsGreaterThanOrEqualTo(1, reads);

        calls = reads = 0;
        Assert.AreEqual((ZeeSDR.Native.Interop.ZseStatus.Ok, Result), EngineHost.CallOnce(call, last, "Scanner", "hits", null, 4096));
        Assert.AreEqual((1, 0), (calls, reads), "a result that fits needs no second read");

        calls = 0;
        status = ZeeSDR.Native.Interop.ZseStatus.Rejected;
        Assert.AreEqual(ZeeSDR.Native.Interop.ZseStatus.Rejected, EngineHost.CallOnce(call, last, "Scanner", "hits", null, 8).Status);
        Assert.AreEqual(1, calls, "a refusal is not retried");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task SchemaIsJsonWithOwner()
    {
        EngineResult<string> r = await Step(() => Host.GetSchemaJsonAsync("core"), "schema");
        Assert.IsTrue(r.Ok, r.Message);
        using var doc = JsonDocument.Parse(r.Value!);
        Assert.AreEqual("core", doc.RootElement.GetProperty("owner").GetString());
        Assert.IsGreaterThan(0, doc.RootElement.GetProperty("settings").GetArrayLength());
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task SetValueRoundTripsAndEmitsSettingChanged()
    {
        try
        {
            int mark = EngineFixture.Events.Mark;
            EngineResult set = await Step(() => Host.SetValueAsync("core", "fft.rate", "25"), "set fft.rate");
            Assert.IsTrue(set.Ok, set.Message);
            EngineResult<string> get = await Step(() => Host.GetValueJsonAsync("core", "fft.rate"), "get fft.rate");
            Assert.IsTrue(get.Ok, get.Message);
            using (var doc = JsonDocument.Parse(get.Value!))
            {
                Assert.AreEqual(25.0, doc.RootElement.GetDouble());
            }

            EngineEvent e = EngineFixture.Events.WaitFor(ev => IsFftRate(ev, 25), Wait, mark, Ct);
            Assert.AreEqual("core", e.Owner);
        }
        finally
        {
            await RestoreFftRate();
        }
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task SetValueCoalescedReportsOnUiDispatcher()
    {
        try
        {
            var results = new ConcurrentQueue<EngineResult>();
            Host.SetValueCoalesced("core", "fft.rate", "26", results.Enqueue);
            Host.SetValueCoalesced("nope", "x", "1", results.Enqueue);
            Bounded.Wait(() => results.Count == 2, Wait, "both done callbacks", Ct);
            EngineResult[] all = results.ToArray();
            Assert.IsTrue(all.Any(r => r.Ok));
            Assert.IsTrue(all.Any(r => r.Status == EngineStatus.NotFound && r.Message.Contains("nope", StringComparison.Ordinal)));
        }
        finally
        {
            await RestoreFftRate();
        }
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task ErrorsCarryEngineMessage()
    {
        EngineResult r = await Step(() => Host.SetValueAsync("nope", "x", "1"), "set nope/x");
        Assert.AreEqual(EngineStatus.NotFound, r.Status);
        Assert.Contains("nope", r.Message);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task RunningFileSourceTunesVfo()
    {
        EngineResult<bool> running = await Step(() => Host.IsRunningAsync(), "is running");
        Assert.IsTrue(running.Ok, running.Message);
        Assert.IsTrue(running.Value, "the File source runs");
        EngineResult<(double Hz, bool Locked)> centre = await Step(() => Host.GetCenterFrequencyAsync(), "centre");
        Assert.AreEqual(100_000_000.0, centre.Value.Hz, 1.0);
        Assert.IsTrue(centre.Value.Locked, "the File source has a fixed centre");

        await EngineFixture.ResetVfoAsync(Ct);
        int mark = EngineFixture.Events.Mark;
        EngineResult r = await Step(() => Host.TuneVfoAsync("Radio", 100_200_000), "tune Radio");
        Assert.IsTrue(r.Ok, r.Message);
        EngineFixture.Events.WaitFor(e =>
        {
            if (e.Type != EngineEventType.VfoChanged || e.Owner != "Radio")
            {
                return false;
            }

            using var doc = JsonDocument.Parse(e.PayloadJson);
            return doc.RootElement.TryGetProperty("offsetHz", out JsonElement off) &&
                   Math.Abs(off.GetDouble() - 200_000) <= 1;
        }, Wait, mark, Ct);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task TapsRunBeforePump()
    {
        int workerId = await Step(() => Host.Worker.Invoke(() => Environment.CurrentManagedThreadId), "worker id");
        long seq = 0, tapOrder = 0, pumpOrder = 0;
        int tapThread = 0;
        void OnBatch(IReadOnlyList<EngineEvent> batch)
        {
            foreach (EngineEvent e in batch)
            {
                if (IsFftRate(e, 23) && Interlocked.Read(ref pumpOrder) == 0)
                {
                    Interlocked.Exchange(ref pumpOrder, Interlocked.Increment(ref seq));
                }
            }
        }

        Host.EventsReceived += OnBatch;
        try
        {
            using (Host.AddTap(e =>
            {
                if (IsFftRate(e, 23) && Interlocked.Read(ref tapOrder) == 0)
                {
                    tapThread = Environment.CurrentManagedThreadId;
                    Interlocked.Exchange(ref tapOrder, Interlocked.Increment(ref seq));
                }
            }))
            {
                EngineResult r = await Step(() => Host.SetValueAsync("core", "fft.rate", "23"), "set fft.rate");
                Assert.IsTrue(r.Ok, r.Message);
                Bounded.Wait(() => Interlocked.Read(ref pumpOrder) != 0, Wait, "the pump delivered the event", Ct);
            }

            Assert.AreNotEqual(0L, Interlocked.Read(ref tapOrder), "the tap saw the event");
            Assert.IsLessThan(Interlocked.Read(ref pumpOrder), Interlocked.Read(ref tapOrder), "tap before pump");
            Assert.AreNotEqual(workerId, tapThread, "not the worker thread");
            Assert.AreNotEqual(Environment.CurrentManagedThreadId, tapThread, "not the test thread");
        }
        finally
        {
            Host.EventsReceived -= OnBatch;
            await RestoreFftRate();
        }
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task CallbackNeverThrowsAcrossNative()
    {
        var logs = new ConcurrentQueue<string>();
        Action<string> oldLog = Host.Log;
        Host.Log = logs.Enqueue;
        try
        {
            using (Host.AddTap(_ => throw new InvalidOperationException("tap exploded")))
            {
                int mark = EngineFixture.Events.Mark;
                EngineResult r = await Step(() => Host.SetValueAsync("core", "fft.rate", "24"), "set fft.rate");
                Assert.IsTrue(r.Ok, r.Message);
                EngineFixture.Events.WaitFor(e => IsFftRate(e, 24), Wait, mark, Ct);
                Bounded.Wait(() => logs.Any(l => l.Contains("tap exploded", StringComparison.Ordinal)), Wait,
                    "the tap's exception was logged", Ct);
            }

            int mark2 = EngineFixture.Events.Mark;
            await RestoreFftRate();
            EngineFixture.Events.WaitFor(e => IsFftRate(e, 20), Wait, mark2, Ct);
        }
        finally
        {
            Host.Log = oldLog;
            await RestoreFftRate();
        }
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task RemovedTapIsNeverCalledAgain()
    {
        int before = Host.TapCountForTest;
        int calls = 0;
        int callsAfterDispose = 0;
        int disposedReturned = 0;
        using var stop = new CancellationTokenSource();
        try
        {
            IDisposable reg = Host.AddTap(_ =>
            {
                if (Volatile.Read(ref disposedReturned) != 0)
                {
                    Interlocked.Increment(ref callsAfterDispose);
                }

                Interlocked.Increment(ref calls);
                Thread.SpinWait(2000); // widen the window in which Dispose races a running tap
            });
            Assert.AreEqual(before + 1, Host.TapCountForTest);

            Task emitter = Task.Run(async () =>
            {
                int i = 0;
                while (!stop.IsCancellationRequested)
                {
                    string v = (i++ % 2 == 0) ? "21" : "22";
                    await Host.SetValueAsync("core", "fft.rate", v).ConfigureAwait(false);
                }
            }, CancellationToken.None);

            Bounded.Wait(() => Volatile.Read(ref calls) >= 20, Wait, "the tap is being called", Ct);
            reg.Dispose();
            Volatile.Write(ref disposedReturned, 1);
            int callsAtDispose = Volatile.Read(ref calls);
            int markAtDispose = EngineFixture.Events.Mark;
            Bounded.Wait(() => EngineFixture.Events.Mark >= markAtDispose + 20, Wait,
                "events kept arriving after Dispose (else the check below is vacuous)", Ct);
            await stop.CancelAsync();
            await Bounded.RunAsync(async () => { await emitter.ConfigureAwait(false); return 0; }, Wait, "emitter", Ct);

            Assert.AreEqual(0, Volatile.Read(ref callsAfterDispose), "no call after Dispose returned");
            Assert.AreEqual(callsAtDispose, Volatile.Read(ref calls));
            Assert.AreEqual(before, Host.TapCountForTest);
            reg.Dispose(); // idempotent
            Assert.AreEqual(before, Host.TapCountForTest);
        }
        finally
        {
            await stop.CancelAsync();
            await RestoreFftRate();
        }
    }

    private static bool IsFftRate(EngineEvent e, double value)
    {
        if (e.Type != EngineEventType.SettingChanged || e.Owner != "core")
        {
            return false;
        }

        using var doc = JsonDocument.Parse(e.PayloadJson);
        return doc.RootElement.TryGetProperty("key", out JsonElement k) && k.GetString() == "fft.rate" &&
               doc.RootElement.TryGetProperty("value", out JsonElement v) && v.ValueKind == JsonValueKind.Number &&
               v.GetDouble() == value;
    }

    private async Task RestoreFftRate()
    {
        EngineResult r = await Step(() => Host.SetValueAsync("core", "fft.rate", "20"), "restore fft.rate");
        Assert.IsTrue(r.Ok, r.Message);
    }

    private Task<T> Step<T>(Func<Task<T>> f, string what) => Bounded.RunAsync(f, Wait, what, Ct);
}

/// <summary>Shutdown on a separate host that never calls zse_init, with a fake final job (the shared engine stays up).</summary>
[TestClass]
public class EngineShutdownTests
{
    public TestContext TestContext { get; set; } = null!;

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task ShutdownDoesNotBlockCaller()
    {
        using var release = new ManualResetEventSlim(false);
        var host = new EngineHost(new ImmediateDispatcher(), null, () => release.Wait(TimeSpan.FromSeconds(10)));
        try
        {
            var sw = Stopwatch.StartNew();
            Task<EngineResult> t = host.ShutdownAsync(TimeSpan.FromSeconds(5));
            sw.Stop();
            Assert.IsLessThan(TimeSpan.FromSeconds(1), sw.Elapsed, "returns at once");
            Assert.IsFalse(t.IsCompleted, "still stopping");
            Bounded.Wait(() => host.IsStopping, TimeSpan.FromSeconds(5), "IsStopping", TestContext.CancellationToken);
            Assert.AreSame(t, host.ShutdownAsync(TimeSpan.FromSeconds(5)), "a second call returns the same task");
            release.Set();
            EngineResult r = await Bounded.RunAsync(() => t, TimeSpan.FromSeconds(5), "shutdown", TestContext.CancellationToken);
            Assert.AreEqual(EngineStatus.Ok, r.Status, r.Message);

            EngineResult<bool> late = await Bounded.RunAsync(() => host.IsRunningAsync(), TimeSpan.FromSeconds(5),
                "a call after shutdown", TestContext.CancellationToken);
            Assert.AreEqual(EngineStatus.Unavailable, late.Status);
        }
        finally
        {
            release.Set();
        }
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task ShutdownTimeoutReportsTimeout()
    {
        using var release = new ManualResetEventSlim(false);
        var host = new EngineHost(new ImmediateDispatcher(), null, () => release.Wait(TimeSpan.FromSeconds(10)));
        try
        {
            EngineResult r = await Bounded.RunAsync(() => host.ShutdownAsync(TimeSpan.FromMilliseconds(200)),
                TimeSpan.FromSeconds(3), "shutdown", TestContext.CancellationToken);
            Assert.AreEqual(EngineStatus.Timeout, r.Status);
            Assert.IsFalse(string.IsNullOrEmpty(r.Message));
        }
        finally
        {
            release.Set();
        }
    }
}
