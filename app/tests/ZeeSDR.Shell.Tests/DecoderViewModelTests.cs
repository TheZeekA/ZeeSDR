// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using Microsoft.Extensions.Time.Testing;
using ZeeSDR.Shell.Decoders;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

/// <summary>The decoder table, log and meter views and the output pane (Phase 4a Task 7; image views are 4b).</summary>
[TestClass]
public class DecoderViewModelTests
{
    public TestContext TestContext { get; set; } = null!;

    private static readonly TimeZoneInfo Auckland = TimeZoneInfo.FindSystemTimeZoneById("New Zealand Standard Time");

    private static DecoderView Messages(int maxRows = 500, bool sensitive = true) => DecoderProtocolTests.Pager().Views[0] with { MaxRows = maxRows, Sensitive = sensitive };

    private static DecoderView Activity(int maxRows = 200) => DecoderProtocolTests.Pager().Views[1] with { MaxRows = maxRows };

    private static DecoderRow Row(long seq, string text, double ms = 1795600000000, double address = 1234567) =>
        new(seq, DateTimeOffset.FromUnixTimeMilliseconds((long)ms), [new(null, ms), new(null, address), new(null, 0), new("Text", null), new(null, 1200), new(text, null)]);

    private static RowBatch Batch(params DecoderRow[] rows) => new(1, rows.Length > 0 ? rows[0].Seq : 0, rows.Length > 0 ? rows[^1].Seq : 0, rows);

    private static DecoderTableViewModel Table(DecoderView view, FakeTimeProvider time, QueueDispatcher ui) =>
        new(view, HelpPack.Embedded, time, ui, Auckland);

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void TableNewestFirstAndCapped()
    {
        var time = new FakeTimeProvider();
        var ui = new QueueDispatcher();
        using DecoderTableViewModel t = Table(Messages(maxRows: 3), time, ui);
        Assert.IsTrue(t.IsEmpty);
        Assert.AreEqual("Nothing yet.", t.EmptyText);
        t.Add(Batch(Row(1, "ONE"), Row(2, "TWO")), gap: false);
        t.Add(Batch(Row(3, "THREE"), Row(4, "FOUR")), gap: false);
        CollectionAssert.AreEqual((string[])["FOUR", "THREE", "TWO"], t.Rows.Select(r => r.Cells[5]).ToArray(), "newest first, at most 3");

        // 4a M5: a batch bigger than the table inserts only its newest rows.
        t.Add(Batch([.. Enumerable.Range(5, 10).Select(i => Row(i, "R" + i))]), gap: false);
        CollectionAssert.AreEqual((string[])["R14", "R13", "R12"], t.Rows.Select(r => r.Cells[5]).ToArray());
        Assert.IsTrue(t.ShowGapNotice, "rows were skipped");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void TableFormatsCellsByKind()
    {
        using DecoderTableViewModel t = Table(Messages(), new FakeTimeProvider(), new QueueDispatcher());
        double ms = new DateTimeOffset(2026, 11, 20, 1, 2, 3, TimeSpan.Zero).ToUnixTimeMilliseconds();
        t.Add(Batch(Row(1, "HI", ms, 1234567)), gap: false);
        DecoderTableRow r = t.Rows[0];
        Assert.AreEqual("14:02:03", r.Cells[0], "Pacific/Auckland in November (NZDT)");
        Assert.AreEqual("1234567", r.Cells[1], "no grouping");
        Assert.AreEqual("1200", r.Cells[4]);
        Assert.AreEqual("Time 14:02:03, Pager number 1234567, Function 0, Kind Text, Speed 1200, Message HI", r.Spoken);
        Assert.AreEqual("1.5", DecoderTableViewModel.Number(1.5));
        Assert.AreEqual("100.3 MHz", t.FormatCell(CellKind.Frequency, new DecoderCell(null, 100_300_000)));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void TableGapNoticeShowsThenHides()
    {
        var time = new FakeTimeProvider();
        var ui = new QueueDispatcher();
        using DecoderTableViewModel t = Table(Messages(), time, ui);
        t.Add(Batch(Row(5, "A")), gap: true);
        Assert.IsTrue(t.ShowGapNotice);
        Assert.AreEqual("Some messages arrived too fast to show.", t.GapNoticeText);
        time.Advance(TimeSpan.FromSeconds(9));
        ui.RunAll();
        Assert.IsTrue(t.ShowGapNotice);
        time.Advance(TimeSpan.FromSeconds(2));
        ui.RunAll();
        Assert.IsFalse(t.ShowGapNotice);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void TableSensitiveCannotCopyOrSaveAndResetClears()
    {
        using DecoderTableViewModel secret = Table(Messages(), new FakeTimeProvider(), new QueueDispatcher());
        Assert.IsFalse(secret.CanCopy);
        Assert.IsFalse(secret.CanSave);
        using DecoderTableViewModel open = Table(Messages(sensitive: false), new FakeTimeProvider(), new QueueDispatcher());
        Assert.IsTrue(open.CanCopy && open.CanSave);

        secret.Add(Batch(Row(1, "SECRET")), gap: false);
        secret.Clear();
        Assert.IsTrue(secret.IsEmpty);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void TableDisposeClearsRowsAndRowsAreRedacted()
    {
        DecoderTableViewModel t = Table(Messages(), new FakeTimeProvider(), new QueueDispatcher());
        t.Add(Batch(Row(1, "SYNTHETIC SECRET")), gap: false);
        StringAssert.DoesNotMatch(t.Rows[0].ToString(), new System.Text.RegularExpressions.Regex("SECRET"));
        StringAssert.DoesNotMatch(Row(1, "SYNTHETIC SECRET").ToString(), new System.Text.RegularExpressions.Regex("SECRET"));
        StringAssert.DoesNotMatch(Batch(Row(1, "SYNTHETIC SECRET")).ToString(), new System.Text.RegularExpressions.Regex("SECRET"));
        t.Dispose();
        Assert.IsTrue(t.IsEmpty, "disposing forgets every row");
    }
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void LogCappedAndFollowsTail()
    {
        var log = new DecoderLogViewModel(Activity(maxRows: 3));
        RowBatch Lines(params string[] s) => new(1, 1, s.Length, [.. s.Select((x, i) => new DecoderRow(i + 1, DateTimeOffset.UnixEpoch, [new DecoderCell(x, null)]))]);
        log.Add(Lines("a", "b"));
        log.Add(Lines("c", "d"));
        CollectionAssert.AreEqual((string[])["b", "c", "d"], log.Lines.ToArray(), "oldest first, at most 3");
        Assert.IsTrue(log.FollowTail);
        log.OnScrolled(atBottom: false);
        Assert.IsFalse(log.FollowTail);
        log.OnScrolled(atBottom: true);
        Assert.IsTrue(log.FollowTail);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void MeterReadsNamedKeys()
    {
        DecoderView compass = DecoderProtocol.ParseDescription(DecoderProtocolTests.Fixture("describe-all-kinds.json"))!.Views[3];
        var m = new DecoderMeterViewModel(compass);
        Assert.AreEqual("compass", m.Style);
        m.OnTelemetry("bearingDeg", JsonDocument.Parse("123.5").RootElement.Clone());
        m.OnTelemetry("qualityPct", JsonDocument.Parse("80").RootElement.Clone());
        m.OnTelemetry("otherKey", JsonDocument.Parse("1").RootElement.Clone());
        Assert.AreEqual((123.5, 80d), (m.Value!.Value, m.Quality!.Value));
        m.OnTelemetry("bearingDeg", JsonDocument.Parse("null").RootElement.Clone());
        Assert.IsNull(m.Value);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CompassHasNoBearingWithoutLockAndKeepsQuality()
    {
        DecoderView compass = DecoderProtocol.ParseDescription(DecoderProtocolTests.Fixture("describe-all-kinds.json"))!.Views[3];
        var m = new DecoderMeterViewModel(compass);
        m.OnTelemetry("locked", JsonDocument.Parse("true").RootElement.Clone());
        m.OnTelemetry("bearingDeg", JsonDocument.Parse("200").RootElement.Clone());
        m.OnTelemetry("qualityPct", JsonDocument.Parse("70").RootElement.Clone());
        Assert.AreEqual(200d, m.Value);
        // the engine clears the bearing (null) when the lock is lost: no needle, quality stays
        m.OnTelemetry("bearingDeg", JsonDocument.Parse("null").RootElement.Clone());
        m.OnTelemetry("qualityPct", JsonDocument.Parse("16").RootElement.Clone());
        Assert.IsNull(m.Value);
        Assert.AreEqual(16d, m.Quality);
        // even if a stale bearing arrives after, locked=false never keeps it
        m.OnTelemetry("bearingDeg", JsonDocument.Parse("10").RootElement.Clone());
        m.OnTelemetry("locked", JsonDocument.Parse("false").RootElement.Clone());
        Assert.IsNull(m.Value);
        Assert.AreEqual(16d, m.Quality);
        m.OnTelemetry("locked", JsonDocument.Parse("null").RootElement.Clone());
        Assert.IsNull(m.Value);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void OutputPaneTabsFollowEnabledDecodersAndHeightClamped()
    {
        var ui = new QueueDispatcher();
        var time = new FakeTimeProvider();
        var store = new AppSettingsStore(new AppPaths(TestPaths.NewTempDir("pane")), ui, time, _ => { });
        var pane = new DecoderOutputPaneViewModel(store);
        Assert.IsFalse(pane.IsVisible);
        Assert.AreEqual(240d, pane.Height);

        var engine = new FakeEngine();
        engine.Methods[("Pager Decoder", "describe")] = _ => new(Engine.EngineStatus.Ok, "", DecoderProtocolTests.Fixture("describe-pager.json"));
        engine.Methods[("Pager Decoder", "rows")] = _ => new(Engine.EngineStatus.Ok, "", "{\"generation\":1,\"firstSeq\":0,\"lastSeq\":0,\"rows\":[]}");
        using var client = new DecoderOutputClient(engine, "Pager Decoder", ui, _ => { }, time);
        Assert.IsTrue(Bounded.RunAsync(() => client.StartAsync(TestContext.CancellationToken), Bounded.Io, "start", TestContext.CancellationToken).GetAwaiter().GetResult());
        var tab = new DecoderTabViewModel(DecoderCatalog.Known[0], client, HelpPack.Embedded, time, ui, Auckland);
        pane.Add(tab);
        Assert.IsTrue(pane.IsVisible);
        Assert.AreSame(tab, pane.SelectedTab);
        Assert.IsNotNull(tab.Table("messages"));
        Assert.IsNotNull(tab.Log("activity"));
        tab.Table("messages")!.Add(Batch(Row(1, "SECRET")), gap: false);

        pane.Remove("Pager Decoder");
        Assert.IsFalse(pane.IsVisible);
        Assert.IsNull(pane.SelectedTab);
        Assert.IsTrue(tab.Table("messages")!.IsEmpty, "the rows go with the tab");

        pane.Height = 50;
        Assert.AreEqual(120d, pane.Height);
        pane.Height = 5000;
        Assert.AreEqual(600d, pane.Height);
        pane.Height = double.NaN;
        Assert.AreEqual(240d, pane.Height);
        Assert.AreEqual(240d, store.Current.DecoderPaneHeight, "saved");
        var hostile = new AppSettings { DecoderPaneHeight = -3 };
        hostile.Sanitize();
        Assert.AreEqual(120d, hostile.DecoderPaneHeight);
    }
}
