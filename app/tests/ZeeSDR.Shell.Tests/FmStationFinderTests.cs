// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Presets;
using ZeeSDR.Shell.Scanning;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Shell.Waterfall;
using ZeeSDR.Tests.Shared;
using static ZeeSDR.Shell.Tests.MainViewModelTests;

namespace ZeeSDR.Shell.Tests;

/// <summary>"Find FM stations" against the fake engine's scripted scanner (hits method, hitSeq doorbell, ruling B2).</summary>
[TestClass]
public class FmStationFinderTests
{
    public TestContext TestContext { get; set; } = null!;

    private CancellationToken Ct => TestContext.CancellationToken;

    private static PresetCatalog Presets() =>
        PresetCatalog.LoadAsync(Path.Combine(TestPaths.RepoRoot, "presets"), TestPaths.NewTempDir("presets-user"), _ => { }).GetAwaiter().GetResult();

    /// <summary>A started rig with a scripted scanner: <see cref="Hits"/> is what the "hits" method returns.</summary>
    private sealed class FinderRig : IDisposable
    {
        private readonly object gate = new();
        private readonly CancellationToken ct;

        public FinderRig(TestContext tc)
        {
            ct = tc.CancellationToken;
            Main = new MainRig(tc);
            Main.Init();
            Main.Start();
            Main.Engine.Methods[("Scanner", "hits")] = Script;
        }

        public MainRig Main { get; }

        public List<(long Seq, double Hz, double Dbfs)> Hits { get; } = [];

        public int Count(string call) => Main.Engine.Calls.Count(c => c == call);

        public void AddHit(double hz, double dbfs)
        {
            long seq;
            lock (gate)
            {
                seq = Hits.Count + 1;
                Hits.Add((seq, hz, dbfs));
            }

            Telemetry("Scanner", "hitSeq", seq.ToString(CultureInfo.InvariantCulture));
        }

        public void Telemetry(string owner, string key, string json) =>
            Main.Engine.Emit(new EngineEvent(EngineEventType.Telemetry, owner, "{\"owner\":\"" + owner + "\",\"key\":\"" + key + "\",\"value\":" + json + "}"));

        public void WaitFor(Func<bool> cond, string what) => Bounded.Wait(cond, Bounded.Io, what, ct);

        public void Dispose() => Main.Dispose();

        private EngineResult<string> Script(string? paramsJson)
        {
            long since = 0;
            if (paramsJson is not null)
            {
                using var doc = System.Text.Json.JsonDocument.Parse(paramsJson);
                since = doc.RootElement.GetProperty("sinceSeq").GetInt64();
            }

            var sb = new StringBuilder("{\"hits\":[");
            long last = 0;
            lock (gate)
            {
                bool first = true;
                foreach ((long seq, double hz, double db) in Hits)
                {
                    last = seq;
                    if (seq <= since)
                    {
                        continue;
                    }

                    sb.Append(first ? "" : ",").Append(CultureInfo.InvariantCulture,
                        $"{{\"seq\":{seq},\"hz\":{hz.ToString("R", CultureInfo.InvariantCulture)},\"dbfs\":{db.ToString("R", CultureInfo.InvariantCulture)},\"index\":0,\"whenMs\":0}}");
                    first = false;
                }
            }

            sb.Append(CultureInfo.InvariantCulture, $"],\"firstSeq\":{(last > 0 ? 1 : 0)},\"lastSeq\":{last}}}");
            return new EngineResult<string>(EngineStatus.Ok, "", sb.ToString());
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void BandFollowsTheRegion()
    {
        using var rig = new FinderRig(TestContext);
        PresetCatalog p = Presets();
        (double start, double stop, double step) = new FmStationFinder(rig.Main.Engine, rig.Main.Main, p, "NZ", rig.Main.Time).Band();
        Assert.AreEqual((87_500_000d, 108_000_000d, 100_000d), (start, stop, step), "the FM band, 100 kHz steps");
        Assert.AreEqual(200_000d, new FmStationFinder(rig.Main.Engine, rig.Main.Main, p, "US", rig.Main.Time).Band().StepHz, "200 kHz in the US (ruling I8)");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void CollectsRdsNamesAndFallsBack()
    {
        using var rig = new FinderRig(TestContext);
        var finder = new FmStationFinder(rig.Main.Engine, rig.Main.Main, Presets(), "NZ", rig.Main.Time);
        var progress = new List<FinderProgress>();
        Task<FinderResult> run = finder.RunAsync(new SyncProgress<FinderProgress>(progress.Add), Ct);
        rig.WaitFor(() => rig.Count("InvokeActionAsync(Scanner, start)") == 1, "the scan to start");
        CollectionAssert.IsSubsetOf(
            (string[])["SetValueAsync(Radio, mode, \"WFM\")", "SetValueAsync(Radio, rds, true)", "SetValueAsync(Scanner, target, \"range\")",
                "SetValueAsync(Scanner, startHz, 87500000)", "SetValueAsync(Scanner, stopHz, 108000000)", "SetValueAsync(Scanner, stepHz, 100000)",
                "SetValueAsync(Scanner, levelMode, \"auto\")"],
            rig.Main.Engine.Calls.ToArray());

        rig.Telemetry("Scanner", "state", "\"scanning\"");
        rig.AddHit(99_000_000, -30);
        rig.Telemetry("Radio", "rdsPS", "\" HAURAKI \"");
        rig.WaitFor(() => rig.Count("InvokeActionAsync(Scanner, skip)") == 1, "a skip after the first station");

        rig.AddHit(90_200_000, -35);
        rig.Telemetry("Radio", "rdsPS", "\"ROCK\"");
        rig.WaitFor(() => rig.Count("InvokeActionAsync(Scanner, skip)") == 2, "a skip after the second station");

        rig.AddHit(100_400_000, -40); // no RDS: named after its frequency once the 6 s are up
        rig.WaitFor(() =>
        {
            if (rig.Count("InvokeActionAsync(Scanner, skip)") == 3)
            {
                return true;
            }

            rig.Main.Time.Advance(TimeSpan.FromSeconds(1));
            return false;
        }, "a skip after the station without a name");

        rig.Telemetry("Scanner", "passes", "1");
        rig.WaitFor(() => run.IsCompleted, "the finder to end after one pass");
        FinderResult r = run.GetAwaiter().GetResult();
        Assert.IsNull(r.Problem);
        CollectionAssert.AreEqual(
            (string[])["ROCK", "HAURAKI", "100.4 MHz FM"], r.Stations.Select(s => s.Name).ToArray(), "by frequency");
        CollectionAssert.AreEqual((bool[])[true, true, false], r.Stations.Select(s => s.FromRds).ToArray());
        Assert.AreEqual(1, rig.Count("InvokeActionAsync(Scanner, stop)"));
        Assert.AreEqual(3, progress[^1].Found);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void EndsAfterOnePassAndRestores()
    {
        using var rig = new FinderRig(TestContext);
        Assert.IsTrue(rig.Main.Complete(rig.Main.Engine.SetValueAsync("Scanner", "startHz", "118000000")).Ok);
        Assert.IsTrue(rig.Main.Complete(rig.Main.Engine.SetValueAsync("Scanner", "stopHz", "137000000")).Ok);
        Assert.IsTrue(rig.Main.Complete(rig.Main.Engine.SetValueAsync("Radio", "mode", "\"NFM\"")).Ok);
        Assert.IsTrue(rig.Main.Complete(rig.Main.Main.TuneAsync(100_300_000)).Ok);
        var finder = new FmStationFinder(rig.Main.Engine, rig.Main.Main, Presets(), "NZ", rig.Main.Time);
        Task<FinderResult> run = finder.RunAsync(null, Ct);
        rig.WaitFor(() => rig.Count("InvokeActionAsync(Scanner, start)") == 1, "the scan to start");
        Assert.AreEqual("87500000", Value(rig, "Scanner", "startHz"), "the FM band during the sweep");
        Assert.IsTrue(rig.Main.Complete(rig.Main.Engine.TuneVfoAsync("Radio", 95_000_000)).Ok, "the scanner tunes the radio as it goes");

        rig.Telemetry("Scanner", "passes", "1");
        rig.WaitFor(() => run.IsCompleted, "the finder to end");
        Assert.IsEmpty(run.GetAwaiter().GetResult().Stations);
        Assert.AreEqual("118000000", Value(rig, "Scanner", "startHz"), "the scanner's range is back");
        Assert.AreEqual("137000000", Value(rig, "Scanner", "stopHz"));
        Assert.AreEqual("\"NFM\"", Value(rig, "Radio", "mode"), "and the radio's mode");
        Assert.AreEqual(100_300_000d, rig.Main.Main.TunedHz, "and the frequency the user was on");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void CancelStopsScanAndRestores()
    {
        using var rig = new FinderRig(TestContext);
        using var cts = CancellationTokenSource.CreateLinkedTokenSource(Ct);
        var finder = new FmStationFinder(rig.Main.Engine, rig.Main.Main, Presets(), "NZ", rig.Main.Time);
        Task<FinderResult> run = finder.RunAsync(null, cts.Token);
        rig.WaitFor(() => rig.Count("InvokeActionAsync(Scanner, start)") == 1, "the scan to start");
        rig.AddHit(99_000_000, -30); // waiting for a name when the user cancels
        var sw = System.Diagnostics.Stopwatch.StartNew();
        cts.Cancel();
        rig.WaitFor(() => run.IsCompleted, "the finder to end on cancel");
        Assert.IsLessThan(5_000, sw.ElapsedMilliseconds, "fast");
        Assert.AreEqual(1, rig.Count("InvokeActionAsync(Scanner, stop)"));
        Assert.AreEqual("88000000", Value(rig, "Scanner", "startHz"), "the scanner's own start is back");
        Assert.AreEqual("\"WFM\"", Value(rig, "Radio", "mode"));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SourceStoppedEndsTheSweep()
    {
        using var rig = new FinderRig(TestContext);
        var finder = new FmStationFinder(rig.Main.Engine, rig.Main.Main, Presets(), "NZ", rig.Main.Time);
        Task<FinderResult> run = finder.RunAsync(null, Ct);
        rig.WaitFor(() => rig.Count("InvokeActionAsync(Scanner, start)") == 1, "the scan to start");
        rig.Telemetry("Scanner", "state", "\"scanning\"");
        rig.Telemetry("Scanner", "state", "\"idle\""); // the scan ended by itself
        rig.WaitFor(() => run.IsCompleted, "the finder to end");
        Assert.IsNull(run.GetAwaiter().GetResult().Problem);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void RefusedWhileStopped()
    {
        using var rig = new MainRig(TestContext);
        rig.Init();
        FinderResult r = rig.Complete(new FmStationFinder(rig.Engine, rig.Main, Presets(), "NZ", rig.Time).RunAsync(null, Ct));
        StringAssert.Contains(r.Problem, "Start");
        Assert.AreEqual(0, rig.Engine.Calls.Count(c => c.StartsWith("InvokeActionAsync(Scanner", StringComparison.Ordinal)));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void MergesNearDuplicates()
    {
        IReadOnlyList<FoundStation> merged = FmStationFinder.Merge(
        [
            new FoundStation(99_000_000, "A", false, -40),
            new FoundStation(99_050_000, "A strong", true, -30), // 50 kHz away: the same station, stronger
            new FoundStation(99_100_000, "B", false, -45), // 50 kHz from the kept one, but 100 kHz from the first
            new FoundStation(100_400_000, "C", false, -50),
        ]);
        CollectionAssert.AreEqual((string[])["A strong", "C"], merged.Select(s => s.Name).ToArray());
        Assert.HasCount(2, FmStationFinder.Merge([new FoundStation(1e8, "x", false, -1), new FoundStation(1e8 + 75_000, "y", false, -1)]),
            "75 kHz apart: two stations");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SaveFoundStationsReplacesAfterConfirm()
    {
        using var rig = new MainRig(TestContext);
        rig.Bookmarks.Add(new Bookmark("First", 1e6, null, null, "Other"));
        BookmarksViewModel b = rig.Main.Bookmarks;
        Assert.IsFalse(b.HasFoundStationsList);
        FoundStation[] one = [new(99_000_000, "HAURAKI", true, -30)];
        Assert.AreEqual(1, b.SaveFoundStations(one, replace: false));
        BookmarkList fm = rig.Bookmarks.GetList(FmStationFinder.ListName)!;
        Assert.AreEqual("#22D3EE", fm.Color);
        Assert.IsTrue(fm.Shown);
        Assert.AreEqual("WFM", fm.Bookmarks[0].Mode);
        Assert.IsTrue(b.HasFoundStationsList);

        rig.Bookmarks.Add(new Bookmark("Last", 2e6, null, null, "After"));
        b.SaveFoundStations([new(90_200_000, "ROCK", true, -30)], replace: false);
        CollectionAssert.AreEqual((string[])["HAURAKI", "ROCK"], rig.Bookmarks.GetList(FmStationFinder.ListName)!.Bookmarks.Select(x => x.Name).ToArray(), "merged");

        b.SaveFoundStations([new(100_400_000, "100.4 MHz FM", false, -40)], replace: true);
        CollectionAssert.AreEqual((string[])["100.4 MHz FM"], rig.Bookmarks.GetList(FmStationFinder.ListName)!.Bookmarks.Select(x => x.Name).ToArray(), "replaced");
        CollectionAssert.AreEqual((string[])["Other", FmStationFinder.ListName, "After"], rig.Bookmarks.Lists.Select(l => l.Name).ToArray(), "its place kept");
    }

    /// <summary>A value as JSON, numbers written plainly (88000000.0 → 88000000).</summary>
    private static string Value(FinderRig rig, string owner, string key)
    {
        string raw = rig.Main.Complete(rig.Main.Engine.GetValueJsonAsync(owner, key)).Value!;
        using var doc = System.Text.Json.JsonDocument.Parse(raw);
        return doc.RootElement.ValueKind == System.Text.Json.JsonValueKind.Number
            ? doc.RootElement.GetDouble().ToString("R", CultureInfo.InvariantCulture)
            : raw;
    }

    /// <summary>An IProgress that reports on the calling thread (Progress&lt;T&gt; would post to a pool thread here).</summary>
    private sealed class SyncProgress<T>(Action<T> report) : IProgress<T>
    {
        public void Report(T value)
        {
            lock (this)
            {
                report(value);
            }
        }
    }
}
