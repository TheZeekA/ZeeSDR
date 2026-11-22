// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Concurrent;
using System.Globalization;
using System.Text;
using System.Text.Json;
using Microsoft.Extensions.Time.Testing;
using ZeeSDR.Shell.Decoders;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

/// <summary>The decoder output client over the fake engine's scripted protocol-1 methods (Phase 4a Task 6, ruling B3).</summary>
[TestClass]
public class DecoderOutputClientTests
{
    private const string Owner = "Pager Decoder";

    public TestContext TestContext { get; set; } = null!;

    /// <summary>A scripted pager decoder: rows are added with <see cref="Add"/>; the activity log stays empty.</summary>
    private sealed class Rig : IDisposable
    {
        private readonly object gate = new();
        private readonly List<(long Seq, string Text)> rows = [];
        private readonly CancellationToken ct;

        public Rig(TestContext tc, string? describe = null)
        {
            ct = tc.CancellationToken;
            Engine.Methods[(Owner, "describe")] = _ => Ok(describe ?? DecoderProtocolTests.Fixture("describe-pager.json"));
            Engine.Methods[(Owner, "rows")] = Rows;
            Client = new DecoderOutputClient(Engine, Owner, Ui, Log.Add, Time);
        }

        public FakeTimeProvider Time { get; } = new(new DateTimeOffset(2026, 11, 20, 1, 0, 0, TimeSpan.Zero));

        public FakeEngine Engine { get; } = new();

        public QueueDispatcher Ui { get; } = new();

        public ConcurrentBag<string> Log { get; } = [];

        public DecoderOutputClient Client { get; }

        public long Generation { get; set; } = 1;

        public long FirstSeq { get; set; } = -1;

        public ConcurrentQueue<long> RowsSince { get; } = new();

        public void Add(string text)
        {
            lock (gate)
            {
                rows.Add((rows.Count + 1, text));
            }
        }

        public void ClearRows()
        {
            lock (gate)
            {
                rows.Clear();
            }
        }

        public void Ring(long seq) => Client.OnTelemetry("outSeq", JsonDocument.Parse(seq.ToString(CultureInfo.InvariantCulture)).RootElement.Clone());

        public void Start() => Assert.IsTrue(Bounded.RunAsync(() => Client.StartAsync(ct), Bounded.Io, "start", ct).GetAwaiter().GetResult());

        public void WaitFor(Func<bool> cond, string what) => Bounded.Wait(() =>
        {
            Ui.RunAll();
            return cond();
        }, Bounded.Io, what, ct);

        public void Dispose()
        {
            Client.Dispose();
            Engine.CallGate = null;
        }

        private static EngineResult<string> Ok(string json) => new(EngineStatus.Ok, "", json);

        private EngineResult<string> Rows(string? p)
        {
            using JsonDocument d = JsonDocument.Parse(p!);
            long since = d.RootElement.GetProperty("sinceSeq").GetInt64();
            string view = d.RootElement.GetProperty("view").GetString()!;
            if (view == "messages")
            {
                RowsSince.Enqueue(since);
            }

            var sb = new StringBuilder();
            long first, last;
            lock (gate)
            {
                var list = view == "messages" ? rows.Where(r => r.Seq > since).Take(500).ToList() : [];
                first = FirstSeq >= 0 ? FirstSeq : (rows.Count > 0 ? rows[0].Seq : 0);
                last = rows.Count > 0 ? rows[^1].Seq : 0;
                sb.Append(string.Join(",", list.Select(r =>
                    $"{{\"seq\":{r.Seq},\"whenMs\":1795600000000,\"cells\":[1795600000000,1234567,0,\"Text\",1200,{JsonSerializer.Serialize(r.Text)}]}}")));
            }

            return Ok($"{{\"generation\":{Generation},\"firstSeq\":{(view == "messages" ? first : 0)},\"lastSeq\":{(view == "messages" ? last : 0)},\"rows\":[{sb}]}}");
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FetchesOnDoorbellFromLastSeq()
    {
        using var rig = new Rig(TestContext);
        var got = new List<string>();
        rig.Client.RowsArrived += (v, b, _) => got.AddRange(b.Rows.Select(r => r.Cells[5].Text!));
        rig.Start();
        rig.WaitFor(() => !rig.RowsSince.IsEmpty, "the first round");
        for (int i = 1; i <= 57; i++)
        {
            rig.Add("TEST MESSAGE " + i);
        }

        rig.Ring(57);
        rig.WaitFor(() => got.Count == 57, "57 rows");
        rig.Add("TEST MESSAGE 58");
        rig.Ring(58);
        rig.WaitFor(() => got.Count == 58, "the 58th row");
        CollectionAssert.AreEqual((long[])[0, 0, 57], rig.RowsSince.ToArray(), "from 0, then from the last seq read");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CoalescesDoorbells()
    {
        using var rig = new Rig(TestContext);
        rig.Start();
        rig.WaitFor(() => rig.Client.Rounds == 1 && rig.RowsSince.Count == 1, "the first round");
        Thread.Sleep(0);
        var gateTcs = new TaskCompletionSource();
        rig.Engine.CallGate = gateTcs.Task;
        rig.Ring(1);
        Bounded.Wait(() => rig.Client.Rounds == 2, Bounded.Io, "a round blocked in the engine", TestContext.CancellationToken);
        for (int i = 2; i <= 51; i++)
        {
            rig.Ring(i);
        }

        rig.Engine.CallGate = null;
        gateTcs.SetResult();
        rig.WaitFor(() => rig.RowsSince.Count >= 3, "the follow-up round");
        Bounded.Wait(() => !IsRunning(rig.Client), Bounded.Io, "the rounds to finish", TestContext.CancellationToken);
        Assert.IsLessThanOrEqualTo(3, rig.Client.Rounds, "the blocked round plus at most one more for 50 doorbells");
    }

    private static bool IsRunning(DecoderOutputClient c) =>
        (bool)typeof(DecoderOutputClient).GetField("running", System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Instance)!.GetValue(c)!;

    /// <summary>Ruling B3: a doorbell in the gap between a round's end and the "ring again" check still gets its round.</summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void DoorbellDuringRoundEndNotLost()
    {
        using var rig = new Rig(TestContext);
        rig.Start();
        rig.WaitFor(() => rig.RowsSince.Count == 1, "the first round");
        bool rang = false;
        rig.Client.RoundEndedForTest = () =>
        {
            if (!rang)
            {
                rang = true;
                rig.Add("IN THE GAP");
                rig.Client.Ring(); // as an outSeq arriving right then
            }
        };
        rig.Ring(1);
        rig.WaitFor(() => rig.RowsSince.Count >= 3, "a round after the one the doorbell interrupted");
    }
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void GapRaisesNotice()
    {
        using var rig = new Rig(TestContext);
        var gaps = new List<bool>();
        rig.Client.RowsArrived += (_, _, gap) => gaps.Add(gap);
        rig.Start();
        rig.WaitFor(() => !rig.RowsSince.IsEmpty, "the first round");
        rig.Add("A");
        rig.Ring(1);
        rig.WaitFor(() => gaps.Count == 1, "the first row");
        for (int i = 0; i < 5; i++)
        {
            rig.Add("B");
        }

        rig.FirstSeq = 4; // rows 2 and 3 fell out of the decoder's ring before this read
        rig.Ring(6);
        rig.WaitFor(() => gaps.Count == 2, "the next rows");
        CollectionAssert.AreEqual((bool[])[false, true], gaps.ToArray());
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void GenerationResetsView()
    {
        using var rig = new Rig(TestContext);
        var events = new List<string>();
        rig.Client.ViewReset += v => events.Add("reset " + v.Id);
        rig.Client.RowsArrived += (v, b, _) => events.AddRange(b.Rows.Select(r => "row " + r.Cells[5].Text));
        rig.Start();
        rig.Add("OLD");
        rig.Ring(1);
        rig.WaitFor(() => events.Contains("row OLD"), "the old row");
        rig.ClearRows();
        rig.Generation = 2;
        rig.Add("NEW");
        rig.Ring(2);
        rig.WaitFor(() => events.Contains("row NEW"), "the new row");
        int reset = events.IndexOf("reset messages");
        Assert.IsGreaterThanOrEqualTo(0, reset);
        Assert.IsLessThan(events.IndexOf("row NEW"), reset, string.Join(" | ", events));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ImageChunksAppendInOrder()
    {
        using var rig = new Rig(TestContext, "{\"protocol\":1,\"title\":\"Pictures\",\"views\":[{\"id\":\"ch1\",\"kind\":\"image\",\"title\":\"Channel 1\",\"width\":4,\"format\":\"gray8\"}]}");
        int height = 600; // 600 rows of 4 bytes, served 256 at a time
        var froms = new ConcurrentQueue<int>();
        rig.Engine.Methods[(Owner, "image")] = p =>
        {
            using JsonDocument d = JsonDocument.Parse(p!);
            int from = d.RootElement.GetProperty("fromRow").GetInt32();
            froms.Enqueue(from);
            int count = Math.Max(0, Math.Min(256, height - from));
            byte[] px = Enumerable.Range(from, count).SelectMany(r => Enumerable.Repeat((byte)(r % 251), 4)).ToArray();
            return new EngineResult<string>(EngineStatus.Ok, "",
                $"{{\"generation\":1,\"width\":4,\"height\":{height},\"format\":\"gray8\",\"fromRow\":{from},\"rowCount\":{count},\"data\":\"{Convert.ToBase64String(px)}\"}}");
        };
        var chunks = new List<ImageChunk>();
        rig.Client.ImageArrived += (_, c) => chunks.Add(c);
        rig.Start();
        rig.WaitFor(() => chunks.Sum(c => c.RowCount) == 600, "the whole picture");
        CollectionAssert.AreEqual((int[])[0, 256, 512], chunks.Select(c => c.FromRow).ToArray());
        Assert.AreEqual((byte)(300 % 251), chunks[1].Pixels[(300 - 256) * 4]);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void DrainFetchesTheRowsFlushedAtTheEnd()
    {
        using var rig = new Rig(TestContext, "{\"protocol\":1,\"title\":\"Pictures\",\"views\":[{\"id\":\"ch1\",\"kind\":\"image\",\"title\":\"Channel 1\",\"width\":4,\"format\":\"gray8\"}]}");
        int height = 10;
        rig.Engine.Methods[(Owner, "image")] = p =>
        {
            using JsonDocument d = JsonDocument.Parse(p!);
            int from = d.RootElement.GetProperty("fromRow").GetInt32();
            int count = Math.Max(0, height - from);
            byte[] px = new byte[count * 4];
            return new EngineResult<string>(EngineStatus.Ok, "",
                $"{{\"generation\":1,\"width\":4,\"height\":{height},\"format\":\"gray8\",\"fromRow\":{from},\"rowCount\":{count},\"data\":\"{Convert.ToBase64String(px)}\"}}");
        };
        int rows = 0;
        rig.Client.ImageArrived += (_, c) => rows += c.RowCount;
        rig.Start();
        rig.WaitFor(() => rows == 10, "the first rows");

        height = 25; // the module flushes 15 more rows while it turns off; no doorbell is heard
        Task drain = rig.Client.DrainAsync(TimeSpan.FromSeconds(5));
        rig.WaitFor(() => drain.IsCompleted, "the drain");
        Assert.AreEqual(25, rows, "the drain delivered the flushed rows before it returned");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ProtocolMismatchStartsFalse()
    {
        using var rig = new Rig(TestContext, DecoderProtocolTests.Fixture("describe-pager.json").Replace("\"protocol\": 1", "\"protocol\": 2", StringComparison.Ordinal));
        Assert.IsFalse(Bounded.RunAsync(() => rig.Client.StartAsync(TestContext.CancellationToken), Bounded.Io, "start", TestContext.CancellationToken).GetAwaiter().GetResult());
        Assert.IsTrue(rig.Log.Any(l => l.Contains(Owner, StringComparison.Ordinal) && l.Contains("protocol 2", StringComparison.Ordinal)), string.Join(" | ", rig.Log));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NeverLogsSensitiveRows()
    {
        using var rig = new Rig(TestContext);
        int n = 0;
        rig.Client.RowsArrived += (_, b, _) => n += b.Rows.Count;
        rig.Start();
        rig.Add("SECRET 42");
        rig.Ring(1);
        rig.WaitFor(() => n == 1, "the row");
        rig.Engine.FailNext("CallAsync", EngineStatus.Internal, "SECRET in an error");
        rig.Ring(2);
        rig.WaitFor(() => rig.Log.Any(l => l.Contains("failed", StringComparison.Ordinal)), "a failed fetch logged");
        Assert.IsFalse(rig.Log.Any(l => l.Contains("SECRET", StringComparison.Ordinal)), string.Join(" | ", rig.Log));
    }

    /// <summary>Phase 4b: APRS callsigns, positions and comments are as private as pager text (never in the log or a row's text form).</summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NeverLogsSensitiveAprsRows()
    {
        using var rig = new Rig(TestContext);
        var seen = new List<string>();
        rig.Client.RowsArrived += (_, b, _) => seen.AddRange(b.Rows.Select(r => r.ToString() + " " + b));
        rig.Start();
        rig.Add("N0CALL-9>APRS,WIDE1-1:!4903.50N/07201.75W-APRSCOMMENT test");
        rig.Add("ZL0TST>N0CALL::ZL0TST   :APRSMESSAGE hello{1");
        rig.Ring(2);
        rig.WaitFor(() => seen.Count == 2, "the rows");
        rig.Engine.FailNext("CallAsync", EngineStatus.Internal, "N0CALL APRSCOMMENT in an error");
        rig.Ring(3);
        rig.WaitFor(() => rig.Log.Any(l => l.Contains("failed", StringComparison.Ordinal)), "a failed fetch logged");
        foreach (string secret in new[] { "N0CALL", "ZL0TST", "APRSCOMMENT", "APRSMESSAGE", "4903", "07201" })
        {
            Assert.IsFalse(rig.Log.Any(l => l.Contains(secret, StringComparison.Ordinal)), secret + " in the log: " + string.Join(" | ", rig.Log));
            Assert.IsFalse(seen.Any(s => s.Contains(secret, StringComparison.Ordinal)), secret + " in a row's text form");
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NullOutSeqIgnoredAndSourceEventsFetch()
    {
        using var rig = new Rig(TestContext);
        rig.Start();
        rig.WaitFor(() => rig.RowsSince.Count == 1, "the first round");
        rig.Client.OnTelemetry("outSeq", JsonDocument.Parse("null").RootElement.Clone());
        rig.Ui.RunAll();
        Thread.Sleep(50);
        Assert.HasCount(1, rig.RowsSince, "a null doorbell rings nothing");

        // B3: the last message after the source stopped is still fetched.
        rig.Add("LAST");
        rig.Client.OnEngineEvent(EngineEventType.SourceStopped);
        rig.WaitFor(() => rig.RowsSince.Count == 2, "a round on SOURCE_STOPPED");

        // And the 2 s backstop poll runs a round without any doorbell.
        rig.Time.Advance(TimeSpan.FromSeconds(2));
        rig.WaitFor(() => rig.RowsSince.Count == 3, "the backstop round");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void DisposeDuringFetchReturnsFast()
    {
        using var rig = new Rig(TestContext);
        rig.Start();
        rig.WaitFor(() => rig.Client.Rounds == 1, "the first round");
        var never = new TaskCompletionSource();
        rig.Engine.CallGate = never.Task;
        rig.Ring(1);
        Bounded.Wait(() => rig.Client.Rounds == 2, Bounded.Io, "a blocked round", TestContext.CancellationToken);
        var sw = System.Diagnostics.Stopwatch.StartNew();
        rig.Client.Dispose();
        Assert.IsLessThan(1000, sw.ElapsedMilliseconds);
        never.SetResult();
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EngineClientListsAndEnablesInstances()
    {
        var engine = new FakeEngine();
        engine.Instances["Pager Decoder"] = ("pager_decoder", false);
        IReadOnlyList<ModuleInstanceInfo> list = engine.ListInstancesAsync().GetAwaiter().GetResult().Value!;
        CollectionAssert.Contains(list.ToList(), new ModuleInstanceInfo("pager_decoder", "Pager Decoder", false));
        CollectionAssert.Contains(list.ToList(), new ModuleInstanceInfo("radio", "Radio", true));

        Assert.IsTrue(engine.EnableInstanceAsync("Pager Decoder", true).GetAwaiter().GetResult().Ok);
        Assert.IsTrue(engine.ListInstancesAsync().GetAwaiter().GetResult().Value!.Single(i => i.Instance == "Pager Decoder").Enabled);
        StringAssert.Contains(engine.ListVfosJson, "\"Pager Decoder\"", "its VFO appears");
        Assert.IsTrue(engine.EnableInstanceAsync("Pager Decoder", false).GetAwaiter().GetResult().Ok);
        Assert.IsFalse(engine.ListVfosJson.Contains("Pager Decoder", StringComparison.Ordinal), "and goes");
        Assert.AreEqual(EngineStatus.NotFound, engine.EnableInstanceAsync("Nobody", true).GetAwaiter().GetResult().Status);

        Assert.IsNull(ModuleInstanceInfo.Parse("{", out string? problem));
        Assert.IsNotNull(problem);
        CollectionAssert.AreEqual(new[] { new ModuleInstanceInfo("old", "A", true) },
            ModuleInstanceInfo.Parse("[{\"name\":\"old\",\"instances\":[\"A\"]}]", out _)!.ToArray(), "the ABI v1 shape: listed means on");
    }
}
