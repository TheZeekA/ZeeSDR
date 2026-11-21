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

        /// <summary>What the finder logged.</summary>
        public List<string> Log { get; } = [];

        /// <summary>The next seq a hit gets (set lower to act as a scanner created again).</summary>
        public long NextSeq { get; set; } = 1;

        /// <summary>When set, the "hits" method reports this first seq (hits before it were dropped).</summary>
        public long? FirstSeq { get; set; }

        /// <summary>How many of the next "hits" calls fail.</summary>
        public int FailCalls { get; set; }

        public int HitCalls { get; private set; }

        public FmStationFinder Finder() =>
            new(Main.Engine, Main.Main, Presets(), "NZ", Main.Time) { Log = s => { lock (Log) { Log.Add(s); } } };

        public void AddHit(double hz, double dbfs, bool ring = true)
        {
            long seq;
            lock (gate)
            {
                seq = NextSeq++;
                Hits.Add((seq, hz, dbfs));
            }

            if (ring)
            {
                Ring(seq);
            }
        }

        public void ClearHits()
        {
            lock (gate)
            {
                Hits.Clear();
            }
        }

        public void Ring(long seq) => Telemetry("Scanner", "hitSeq", seq.ToString(CultureInfo.InvariantCulture));

        /// <summary>Waits for <paramref name="cond"/>, moving the clock on 100 ms at a time.</summary>
        public void Pump(Func<bool> cond, string what) => WaitFor(() =>
        {
            if (cond())
            {
                return true;
            }

            Main.Time.Advance(TimeSpan.FromMilliseconds(100));
            return false;
        }, what);

        public int Skips => Count("InvokeActionAsync(Scanner, skip)");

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
                HitCalls++;
                if (FailCalls > 0)
                {
                    FailCalls--;
                    return new EngineResult<string>(EngineStatus.Internal, "busy", null);
                }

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

            long firstSeq = FirstSeq ?? (Hits.Count > 0 ? Hits[0].Seq : 0);
            sb.Append(CultureInfo.InvariantCulture, $"],\"firstSeq\":{firstSeq},\"lastSeq\":{last}}}");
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

    /// <summary>Owner bug (0.2.0-beta.4): the progress line says what the scanner is doing (its <c>activity</c>), not only where it is tuned.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ProgressCarriesTheScannersActivity()
    {
        using var rig = new FinderRig(TestContext);
        var finder = new FmStationFinder(rig.Main.Engine, rig.Main.Main, Presets(), "NZ", rig.Main.Time);
        var progress = new List<FinderProgress>();
        using var cts = CancellationTokenSource.CreateLinkedTokenSource(Ct);
        Task<FinderResult> run = finder.RunAsync(new SyncProgress<FinderProgress>(progress.Add), cts.Token);
        rig.WaitFor(() => rig.Count("InvokeActionAsync(Scanner, start)") == 1, "the scan to start");
        rig.Telemetry("Scanner", "state", "\"scanning\"");
        rig.Telemetry("Scanner", "currentHz", "88000000");
        rig.Telemetry("Scanner", "activity", "\"Checking 87.500–89.500 MHz for signals…\"");
        rig.Pump(() => progress.Any(p => p.Activity is not null), "the activity in the progress");
        FinderProgress last = progress[^1];
        Assert.AreEqual("Checking 87.500–89.500 MHz for signals…", last.Activity);
        Assert.AreEqual(88_000_000d, last.Hz, "the frequency still drives the bar");

        StringAssert.StartsWith(FmStationFinder.ProgressLine(rig.Main.Main.Help, last), "Checking 87.500–89.500 MHz for signals… · ");
        StringAssert.StartsWith(FmStationFinder.ProgressLine(rig.Main.Main.Help, last with { Activity = null }), "Checking 88 MHz", "the frequency when the scanner says nothing");

        rig.Telemetry("Scanner", "activity", "\"\"");
        rig.Pump(() => progress[^1].Activity is null, "an empty activity clears it");
        cts.Cancel();
        rig.WaitFor(() => run.IsCompleted, "the finder to stop");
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
            (string[])["SetValueAsync(Radio, mode, \"WFM\")", "SetValueAsync(Radio, rds, true)", "SetValueAsync(Radio, rdsIncremental, false)",
                "SetValueAsync(Scanner, target, \"range\")", "SetValueAsync(Scanner, vfo, \"Radio\")", "SetValueAsync(Scanner, lingerMs, 7000)",
                "SetValueAsync(Scanner, startHz, 87500000)", "SetValueAsync(Scanner, stopHz, 108000000)", "SetValueAsync(Scanner, stepHz, 100000)",
                "SetValueAsync(Scanner, levelMode, \"auto\")"],
            rig.Main.Engine.Calls.ToArray());

        rig.Telemetry("Scanner", "state", "\"scanning\"");
        rig.AddHit(99_000_000, -30);
        rig.Telemetry("Radio", "rdsPI", "\"C201\"");
        rig.Telemetry("Radio", "rdsPS", "\" HAURAKI \"");
        rig.Pump(() => rig.Skips == 1, "a skip after the first station");

        rig.AddHit(90_200_000, -35);
        rig.Telemetry("Radio", "rdsPI", "\"C202\"");
        rig.Telemetry("Radio", "rdsPS", "\"ROCK\"");
        rig.Pump(() => rig.Skips == 2, "a skip after the second station");

        rig.AddHit(100_400_000, -40); // no RDS: named after its frequency once the 6 s are up
        rig.Pump(() => rig.Skips == 3, "a skip after the station without a name");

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

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void PassEndingWhileNamingEndsTheSweep()
    {
        // I1: the name wait handles every event: the pass ending while a station is being named ends the sweep at once.
        using var rig = new FinderRig(TestContext);
        Task<FinderResult> run = rig.Finder().RunAsync(null, Ct);
        rig.WaitFor(() => rig.Count("InvokeActionAsync(Scanner, start)") == 1, "the scan to start");
        rig.AddHit(99_000_000, -30);
        rig.WaitFor(() => rig.HitCalls >= 2, "the hit to be read");
        rig.Telemetry("Scanner", "passes", "1");
        rig.WaitFor(() => run.IsCompleted, "the finder to end without waiting out the name");
        FinderResult r = run.GetAwaiter().GetResult();
        CollectionAssert.AreEqual((string[])["99 MHz FM"], r.Stations.Select(s => s.Name).ToArray(), "the station still counts");
        Assert.AreEqual(0, rig.Skips, "no skip after the scan ended");
        Assert.IsFalse(r.Cancelled);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void LeavingTheStationEndsTheNameWait()
    {
        // I1: the scanner moving on (its linger ran out) ends the wait with no skip; the next hit is read and named.
        using var rig = new FinderRig(TestContext);
        Task<FinderResult> run = rig.Finder().RunAsync(null, Ct);
        rig.WaitFor(() => rig.Count("InvokeActionAsync(Scanner, start)") == 1, "the scan to start");
        rig.Telemetry("Scanner", "state", "\"scanning\"");
        rig.AddHit(99_000_000, -30);
        rig.WaitFor(() => rig.HitCalls >= 2, "the first hit to be read");
        rig.Telemetry("Scanner", "state", "\"listening\"");
        rig.Telemetry("Scanner", "state", "\"scanning\"");
        rig.AddHit(100_400_000, -35);
        rig.Telemetry("Radio", "rdsPI", "\"C201\"");
        rig.Telemetry("Radio", "rdsPS", "\"BREEZE\"");
        rig.Pump(() => rig.Skips == 1, "a skip after the named station");
        rig.Telemetry("Scanner", "passes", "1");
        rig.WaitFor(() => run.IsCompleted, "the finder to end");
        CollectionAssert.AreEqual((string[])["99 MHz FM", "BREEZE"], run.GetAwaiter().GetResult().Stations.Select(s => s.Name).ToArray());
        Assert.AreEqual(1, rig.Skips, "only the station it waited on");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void LingerAndRdsPieceByPieceAreSetAndPutBack()
    {
        using var rig = new FinderRig(TestContext);
        Assert.IsTrue(rig.Main.Complete(rig.Main.Engine.SetValueAsync("Radio", "rdsIncremental", "true")).Ok);
        Task<FinderResult> run = rig.Finder().RunAsync(null, Ct);
        rig.WaitFor(() => rig.Count("InvokeActionAsync(Scanner, start)") == 1, "the scan to start");
        Assert.AreEqual("7000", Value(rig, "Scanner", "lingerMs"), "the scanner stays at least as long as the name wait");
        Assert.AreEqual("false", Value(rig, "Radio", "rdsIncremental"), "only complete names during the sweep");
        Assert.AreEqual("\"Radio\"", Value(rig, "Scanner", "vfo"), "this receiver, by name (M1)");
        rig.Telemetry("Scanner", "passes", "1");
        rig.WaitFor(() => run.IsCompleted, "the finder to end");
        Assert.AreEqual("2000", Value(rig, "Scanner", "lingerMs"));
        Assert.AreEqual("true", Value(rig, "Radio", "rdsIncremental"));
        Assert.AreEqual("\"\"", Value(rig, "Scanner", "vfo"));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void EveryDoorbellMovesTheScanOn()
    {
        // I2: a hit from before the sweep is not new; a doorbell that brings no new hit, or a failed read, still skips.
        using var rig = new FinderRig(TestContext);
        rig.AddHit(120_000_000, -20, ring: false);
        Task<FinderResult> run = rig.Finder().RunAsync(null, Ct);
        rig.WaitFor(() => rig.Count("InvokeActionAsync(Scanner, start)") == 1, "the scan to start");
        rig.Ring(1);
        rig.WaitFor(() => rig.Skips == 1, "a skip for a doorbell with nothing new");
        rig.FailCalls = 1;
        rig.AddHit(99_000_000, -30);
        rig.WaitFor(() => rig.Skips == 2, "a skip when the read failed");
        rig.AddHit(100_400_000, -35); // the next doorbell reads both
        rig.Pump(() => rig.Skips == 3, "a skip after the station");
        rig.Telemetry("Scanner", "passes", "1");
        rig.WaitFor(() => run.IsCompleted, "the finder to end");
        CollectionAssert.AreEqual((double[])[99_000_000, 100_400_000], run.GetAwaiter().GetResult().Stations.Select(s => s.Hz).ToArray());
        Assert.IsTrue(rig.Log.Exists(l => l.Contains("failed", StringComparison.Ordinal)), "the failed read is logged");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ResetAndGapRules()
    {
        using var rig = new FinderRig(TestContext);
        Task<FinderResult> run = rig.Finder().RunAsync(null, Ct);
        rig.WaitFor(() => rig.Count("InvokeActionAsync(Scanner, start)") == 1, "the scan to start");
        rig.AddHit(90_000_000, -30, ring: false);
        rig.AddHit(91_000_000, -30);
        rig.Pump(() => rig.Skips == 1, "the first two");

        rig.NextSeq = 5; // seqs 3 and 4 were dropped before they were read
        rig.FirstSeq = 5;
        rig.AddHit(92_000_000, -30);
        rig.Pump(() => rig.Skips == 2, "the one after the gap");
        Assert.IsTrue(rig.Log.Exists(l => l.Contains("2 hit(s) were dropped", StringComparison.Ordinal)), string.Join(" | ", rig.Log));

        rig.ClearHits(); // the scanner was created again: its seqs start over
        rig.FirstSeq = null;
        rig.NextSeq = 1;
        rig.AddHit(93_000_000, -30);
        rig.Pump(() => rig.Skips == 3, "the one after the reset");
        Assert.IsTrue(rig.Log.Exists(l => l.Contains("restarted", StringComparison.Ordinal)));
        rig.Telemetry("Scanner", "passes", "1");
        rig.WaitFor(() => run.IsCompleted, "the finder to end");
        CollectionAssert.AreEqual((double[])[90_000_000, 91_000_000, 92_000_000, 93_000_000], run.GetAwaiter().GetResult().Stations.Select(s => s.Hz).ToArray());
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void TakesOnlyTheStationsOwnSettledName()
    {
        // I3: the last station's name is not taken (no new PI); a name being sent is taken once it has settled.
        using var rig = new FinderRig(TestContext);
        Task<FinderResult> run = rig.Finder().RunAsync(null, Ct);
        rig.WaitFor(() => rig.Count("InvokeActionAsync(Scanner, start)") == 1, "the scan to start");
        rig.Telemetry("Radio", "rdsPI", "\"C201\""); // before the doorbell: kept
        rig.Telemetry("Radio", "rdsPS", "\"FIRST\"");
        rig.AddHit(90_000_000, -30);
        rig.Pump(() => rig.Skips == 1, "the first station");

        rig.AddHit(95_000_000, -30); // the radio still shows the first station's name
        rig.Pump(() => rig.Skips == 2, "the second station, after the name wait");

        rig.AddHit(100_000_000, -30);
        rig.Telemetry("Radio", "rdsPI", "\"C303\"");
        rig.Telemetry("Radio", "rdsPS", "\"TH\"");
        rig.Main.Time.Advance(TimeSpan.FromMilliseconds(500));
        rig.Telemetry("Radio", "rdsPS", "\"THIRD\"");
        rig.Pump(() => rig.Skips == 3, "the third station");
        rig.Telemetry("Scanner", "passes", "1");
        rig.WaitFor(() => run.IsCompleted, "the finder to end");
        CollectionAssert.AreEqual((string[])["FIRST", "95 MHz FM", "THIRD"], run.GetAwaiter().GetResult().Stations.Select(s => s.Name).ToArray());
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void RestoresRdsBeforeTheModeFromNfm()
    {
        // I4: the radio refuses RDS settings outside WFM, so they go back before the mode does.
        using var rig = new FinderRig(TestContext);
        Assert.IsTrue(rig.Main.Complete(rig.Main.Engine.SetValueAsync("Radio", "rds", "false")).Ok);
        Assert.IsTrue(rig.Main.Complete(rig.Main.Engine.SetValueAsync("Radio", "mode", "\"NFM\"")).Ok);
        Assert.IsFalse(rig.Main.Complete(rig.Main.Engine.SetValueAsync("Radio", "rds", "true")).Ok, "the fake refuses RDS outside WFM");
        Task<FinderResult> run = rig.Finder().RunAsync(null, Ct);
        rig.WaitFor(() => rig.Count("InvokeActionAsync(Scanner, start)") == 1, "the scan to start");
        Assert.AreEqual("true", Value(rig, "Radio", "rds"));
        rig.Telemetry("Scanner", "passes", "1");
        rig.WaitFor(() => run.IsCompleted, "the finder to end");
        Assert.AreEqual("false", Value(rig, "Radio", "rds"), "RDS is off again");
        Assert.AreEqual("\"NFM\"", Value(rig, "Radio", "mode"));
        Assert.IsEmpty(rig.Log, string.Join(" | ", rig.Log));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void RefusedWhileAScanRuns()
    {
        // I6: a scan the user started is left alone: nothing set, nothing stopped.
        using var rig = new FinderRig(TestContext);
        rig.Main.Engine.SetTelemetry("Scanner", "state", "\"listening\"");
        FinderResult r = rig.Main.Complete(rig.Finder().RunAsync(null, Ct));
        StringAssert.StartsWith(r.Problem, "Stop the scan first");
        Assert.AreEqual(0, rig.Main.Engine.Calls.Count(c => c.StartsWith("SetValueAsync", StringComparison.Ordinal) || c.StartsWith("InvokeActionAsync", StringComparison.Ordinal)),
            string.Join(" | ", rig.Main.Engine.Calls));
    }

    /// <summary>F2: two stations sending the same PI are told apart by the RDS reset of the retune between them.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SamePiOnTwoStationsAfterResets()
    {
        using var rig = new FinderRig(TestContext);
        Task<FinderResult> run = rig.Finder().RunAsync(null, Ct);
        rig.WaitFor(() => rig.Count("InvokeActionAsync(Scanner, start)") == 1, "the scan to start");
        foreach ((double hz, string name) in new[] { (90_000_000d, "ONE"), (95_000_000d, "TWO") })
        {
            rig.Telemetry("Radio", "rdsPI", "null"); // the retune's reset
            rig.Telemetry("Radio", "rdsPS", "null");
            rig.AddHit(hz, -30);
            rig.Telemetry("Radio", "rdsPI", "\"C201\""); // a network: the same PI on both
            rig.Telemetry("Radio", "rdsPS", "\"" + name + "\"");
            int skips = rig.Skips;
            rig.Pump(() => rig.Skips == skips + 1, "the station " + name);
        }

        rig.Telemetry("Scanner", "passes", "1");
        rig.WaitFor(() => run.IsCompleted, "the finder to end");
        CollectionAssert.AreEqual((string[])["ONE", "TWO"], run.GetAwaiter().GetResult().Stations.Select(s => s.Name).ToArray());
    }

    /// <summary>Noise decoded as a one-letter or unprintable name is no name: the station keeps its frequency name, never "b" or "N".</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void GarbageNamesAreNotSavedAsStationNames()
    {
        using var rig = new FinderRig(TestContext);
        Task<FinderResult> run = rig.Finder().RunAsync(null, Ct);
        rig.WaitFor(() => rig.Count("InvokeActionAsync(Scanner, start)") == 1, "the scan to start");
        foreach ((double hz, string junk) in new[] { (90_000_000d, "b"), (95_000_000d, "N       "), (100_000_000d, "aaaaaaaa") })
        {
            rig.Telemetry("Radio", "rdsPI", "null");
            rig.Telemetry("Radio", "rdsPS", "null");
            rig.AddHit(hz, -30);
            rig.Telemetry("Radio", "rdsPI", "\"C201\"");
            rig.Telemetry("Radio", "rdsPS", "\"" + junk + "\"");
            int skips = rig.Skips;
            rig.Pump(() => rig.Skips == skips + 1, "the station " + junk);
        }

        rig.Telemetry("Scanner", "passes", "1");
        rig.WaitFor(() => run.IsCompleted, "the finder to end");
        FoundStation[] found = [.. run.GetAwaiter().GetResult().Stations];
        CollectionAssert.AreEqual((string[])["90 MHz FM", "95 MHz FM", "100 MHz FM"], found.Select(s => s.Name).ToArray());
        Assert.IsFalse(found.Any(s => s.FromRds));
    }

    [TestMethod]
    public void StationNameRules()
    {
        Assert.AreEqual("MORE FM", RdsStationName.Clean(" MORE FM "));
        Assert.AreEqual("ZM", RdsStationName.Clean("ZM      "));
        Assert.AreEqual("2DAY FM", RdsStationName.Clean("2DAY FM"));
        foreach (string? bad in new string?[] { null, "", "        ", "b", " N      ", "aaaaaaaa", "..", "ABCDEFGHI", "AB\u0001CD", "ABéCD", "-- -- --" })
        {
            Assert.IsNull(RdsStationName.Clean(bad), "[" + bad + "]");
        }
    }

    /// <summary>F1: a value that can't be read (so couldn't be put back) means nothing is changed and no scan starts.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void UnreadableValueChangesNothing()
    {
        using var rig = new FinderRig(TestContext);
        rig.Main.Engine.FailNext("GetValueJsonAsync", EngineStatus.Internal, "busy"); // lingerMs: a default is fine
        rig.Main.Engine.FailNext("GetValueJsonAsync", EngineStatus.Internal, "busy"); // the radio's mode: refuse
        FinderResult r = rig.Main.Complete(rig.Finder().RunAsync(null, Ct));
        Assert.IsNotNull(r.Problem);
        Assert.AreEqual(0, rig.Main.Engine.Calls.Count(c => c.StartsWith("SetValueAsync", StringComparison.Ordinal) || c.StartsWith("InvokeActionAsync", StringComparison.Ordinal)),
            string.Join(" | ", rig.Main.Engine.Calls));
    }

    /// <summary>F3: a sweep cancelled before it starts sends no start and changes nothing.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void CancelledBeforeStartSendsNothing()
    {
        using var rig = new FinderRig(TestContext);
        using var cts = new CancellationTokenSource();
        cts.Cancel();
        FinderResult r = rig.Main.Complete(rig.Finder().RunAsync(null, cts.Token));
        Assert.IsTrue(r.Cancelled);
        Assert.AreEqual(0, rig.Main.Engine.Calls.Count(c => c.StartsWith("SetValueAsync", StringComparison.Ordinal) || c.StartsWith("InvokeActionAsync", StringComparison.Ordinal)));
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

        // M3: the anchor moves with the stronger station, so a rising chain 70 kHz apart is one station (140 kHz across).
        IReadOnlyList<FoundStation> chain = FmStationFinder.Merge(
            [new FoundStation(99_000_000, "a", false, -40), new FoundStation(99_070_000, "b", false, -30), new FoundStation(99_140_000, "c", false, -20)]);
        CollectionAssert.AreEqual((string[])["c"], chain.Select(s => s.Name).ToArray());
        IReadOnlyList<FoundStation> falling = FmStationFinder.Merge(
            [new FoundStation(99_000_000, "a", false, -20), new FoundStation(99_070_000, "b", false, -30), new FoundStation(99_140_000, "c", false, -40)]);
        CollectionAssert.AreEqual((string[])["a", "c"], falling.Select(s => s.Name).ToArray(), "a falling chain keeps its anchor: c is 140 kHz from a");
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

    /// <summary>A value as JSON, numbers written plainly (88000000.0 â†’ 88000000).</summary>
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
