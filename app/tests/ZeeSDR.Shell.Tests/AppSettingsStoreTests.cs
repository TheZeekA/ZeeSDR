// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using System.Text.Json;
using Microsoft.Extensions.Time.Testing;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class AppSettingsStoreTests
{
    public TestContext TestContext { get; set; } = null!;

    private sealed class Rig
    {
        // Real file I/O budget for one rig (one test), shared by all its Settle calls. A background save is a real
        // write (temp file, fsync, rename; 350 ms of rename retries when the file is locked) and on a loaded hosted CI
        // runner one such write has taken over 5 s (CI run 44021409263: a 5 MB unflushed write took 8 s, three small
        // flushed bookmark saves 16 s; both < 100 ms locally). A fixed per-Settle bound is either too tight for that
        // or, summed over a test's Settles, too loose for the test timeout; each Settle instead waits on the real
        // condition (the write chain is idle) until this deadline. Tests that Settle run with a 45 s timeout (the budget plus a synchronous Flush and file reads).
        // CI run 44280326090 lost ~20 s to a runner-wide stall (its console output and the concurrent Native suite's
        // engine log froze too) while three locked-file writes ran; a failed write costs ~370 ms locally (350 ms of
        // rename retries). Each Settle's duration is kept so a timeout shows where the budget went.
        private readonly TimeSpan ioBudget;
        private readonly Stopwatch age = Stopwatch.StartNew();
        private readonly List<string> logs = [];
        private readonly List<long> settleMs = [];

        public Rig(string? root = null, TimeSpan? ioBudget = null)
        {
            this.ioBudget = ioBudget ?? Bounded.Io;
            Paths = new AppPaths(root ?? TestPaths.NewTempDir("shell"));
            Ui = new QueueDispatcher();
            Time = new FakeTimeProvider(new DateTimeOffset(2026, 11, 17, 8, 0, 0, TimeSpan.Zero));
            Store = new AppSettingsStore(Paths, Ui, Time, AddLog);
        }

        public AppPaths Paths { get; }

        public QueueDispatcher Ui { get; }

        public FakeTimeProvider Time { get; }

        public AppSettingsStore Store { get; }

        /// <summary>A snapshot of the store's log lines (the store logs from the thread pool too).</summary>
        public string[] Logs
        {
            get
            {
                lock (logs)
                {
                    return [.. logs];
                }
            }
        }

        public void Seed(string json)
        {
            Directory.CreateDirectory(Paths.Root);
            File.WriteAllText(Paths.ShellJson, json);
        }

        public string[] Backups() => Directory.GetFiles(Paths.Root, "shell.json.corrupt-*");

        /// <summary>Runs the UI posts (the timer's save), waits for the queued writes, then runs the posts they made.</summary>
        public void Settle(CancellationToken ct)
        {
            Ui.RunAll();
            TimeSpan left = ioBudget - age.Elapsed;
            var sw = Stopwatch.StartNew();
            try
            {
                Bounded.Wait(() => Store.IdleTask.IsCompleted, left > TimeSpan.Zero ? left : TimeSpan.Zero, "save to finish", ct);
            }
            catch (AssertFailedException ex)
            {
                Assert.Fail($"{ex.Message} | waited {sw.ElapsedMilliseconds} ms, rig age {age.ElapsedMilliseconds} ms "
                    + $"(budget {ioBudget.TotalSeconds:0} s), earlier settles [{string.Join(", ", settleMs)}] ms, write "
                    + $"attempts {Store.WriteAttempts}, write chain {Store.IdleTask.Status}, log: [{string.Join(" | ", Logs)}]");
            }

            settleMs.Add(sw.ElapsedMilliseconds);
            Ui.RunAll();
        }

        private void AddLog(string line)
        {
            lock (logs)
            {
                logs.Add(line);
            }
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void RoundTripsDefaults()
    {
        var r = new Rig();
        r.Store.Load();
        r.Store.Update(a => a.TipsSeen.Add("tip1"));
        r.Store.Flush();
        string first = File.ReadAllText(r.Paths.ShellJson);
        var r2 = new Rig(r.Paths.Root);
        r2.Store.Load();
        CollectionAssert.AreEqual((string[])["tip1"], r2.Store.Current.TipsSeen);
        Assert.AreEqual(DisplayPrefs.Default, r2.Store.Current.Display);
        Assert.AreEqual(320, r2.Store.Current.SidePanelWidth);
        Assert.IsTrue(r2.Store.Current.SidePanelOpen);
        Assert.IsFalse(r2.Store.Current.FirstRunCompleted);
        r2.Store.Update(_ => { });
        r2.Store.Flush();
        Assert.AreEqual(first, File.ReadAllText(r.Paths.ShellJson));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void CorruptFileIsBackedUpAndDefaultsUsed()
    {
        var r = new Rig();
        r.Seed("{bad");
        r.Store.Load();
        Assert.AreEqual(1, r.Backups().Length);
        Assert.IsFalse(File.Exists(r.Paths.ShellJson));
        Assert.AreEqual(320, r.Store.Current.SidePanelWidth);
        for (int i = 0; i < 4; i++)
        {
            r.Time.Advance(TimeSpan.FromSeconds(1));
            r.Seed("{bad");
            r.Store.Load();
        }

        Assert.AreEqual(3, r.Backups().Length);
        string newest = r.Backups().Select(f => Path.GetFileName(f)).Order().Last();
        StringAssert.EndsWith(newest, "20261117-080004");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SameSecondBackupsDoNotCollide()
    {
        var r = new Rig();
        r.Seed("{bad");
        r.Store.Load();
        r.Seed("{bad2");
        r.Store.Load();
        Assert.AreEqual(2, r.Backups().Length);
        Assert.IsTrue(r.Backups().Any(n => n.EndsWith("-2", StringComparison.Ordinal)));
        r.Seed("{bad3");
        r.Store.Load();
        Assert.AreEqual(3, r.Backups().Length);
        Assert.IsTrue(r.Backups().Any(n => n.EndsWith("-3", StringComparison.Ordinal)));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ClampsUntrustedValues()
    {
        var r = new Rig();
        r.Seed("{\"display\":{\"contrast\":1e9},\"sidePanelWidth\":-5,\"window\":{\"x\":1,\"y\":1,\"width\":100,\"height\":100,\"maximized\":false}}");
        r.Store.Load();
        Assert.AreEqual(4, r.Store.Current.Display.Contrast);
        Assert.AreEqual(240, r.Store.Current.SidePanelWidth);
        Assert.IsNull(r.Store.Current.Window, "too small");
        Assert.AreEqual(0, r.Backups().Length);
        r.Seed("{\"sidePanelWidth\":9999,\"window\":{\"x\":10,\"y\":20,\"width\":900,\"height\":700,\"maximized\":true}}");
        r.Store.Load();
        Assert.AreEqual(520, r.Store.Current.SidePanelWidth);
        Assert.AreEqual(new WindowPlacementData(10, 20, 900, 700, true), r.Store.Current.Window);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void LastPresetSanitized()
    {
        var r = new Rig();
        r.Seed("{\"lastPreset\":\"../x\"}");
        r.Store.Load();
        Assert.IsNull(r.Store.Current.LastPreset);
        r.Seed("{\"lastPreset\":\"airband\"}");
        r.Store.Load();
        Assert.AreEqual("airband", r.Store.Current.LastPreset);
        r.Store.Update(a => a.LastPreset = "Airband");
        Assert.IsNull(r.Store.Current.LastPreset, "upper case is not a preset id");
        r.Store.Update(a => a.LastPreset = "fm-broadcast\n");
        Assert.IsNull(r.Store.Current.LastPreset, "a trailing newline is refused");
        r.Store.Update(a => a.LastPreset = new string('a', 65));
        Assert.IsNull(r.Store.Current.LastPreset);
        r.Store.Update(a => a.LastPreset = "pmr446-frs");
        Assert.AreEqual("pmr446-frs", r.Store.Current.LastPreset);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void CoachingMutedSanitized()
    {
        var r = new Rig();
        string many = string.Join(",", Enumerable.Range(0, 20).Select(i => "\"rule" + i + "\""));
        r.Seed("{\"coaching\":false,\"coachingMuted\":[\"overload\",\"overload\",\"\",null," + many + "]}");
        r.Store.Load();
        Assert.IsFalse(r.Store.Current.Coaching);
        List<string> muted = r.Store.Current.CoachingMuted;
        Assert.HasCount(AppSettings.MaxCoachingMuted, muted, string.Join(",", muted));
        Assert.AreEqual("overload", muted[0]);
        Assert.AreEqual(muted.Count, muted.Distinct(StringComparer.Ordinal).Count(), "duplicates are dropped");
        Assert.IsFalse(muted.Any(string.IsNullOrEmpty));

        r.Store.Update(a => a.CoachingMuted.Add("overload"));
        Assert.HasCount(AppSettings.MaxCoachingMuted, r.Store.Current.CoachingMuted, "an update is sanitised too");

        // A wrong-typed field elsewhere costs only that field: the coaching keys still load (field by field).
        r.Seed("{\"sidePanelWidth\":\"wide\",\"coaching\":false,\"coachingMuted\":[\"squelch-closed\"],\"lastPreset\":\"../x\"}");
        r.Store.Load();
        Assert.IsFalse(r.Store.Current.Coaching);
        CollectionAssert.AreEqual((string[])["squelch-closed"], r.Store.Current.CoachingMuted);
        Assert.IsNull(r.Store.Current.LastPreset);
        Assert.IsTrue(r.Store.Current.Extra is null || !r.Store.Current.Extra.ContainsKey("lastPreset"), "not kept raw as an unknown key");
        Assert.IsTrue(new AppSettings().Coaching, "coaching is on by default");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void StarterListsOfferedLoadsFieldByField()
    {
        var r = new Rig();
        Assert.IsFalse(new AppSettings().StarterListsOffered, "offered once, by default not yet");
        r.Seed("{\"sidePanelWidth\":\"wide\",\"starterListsOffered\":true}");
        r.Store.Load();
        Assert.IsTrue(r.Store.Current.StarterListsOffered, "a wrong-typed neighbour costs only itself");
        r.Seed("{\"starterListsOffered\":\"yes\"}");
        r.Store.Load();
        Assert.IsFalse(r.Store.Current.StarterListsOffered);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NonFiniteValuesAreRepairedOnUpdate()
    {
        var r = new Rig();
        r.Store.Load();
        r.Store.Update(a =>
        {
            a.SidePanelWidth = double.NaN;
            a.Window = new WindowPlacementData(double.PositiveInfinity, 0, 800, 600, false);
        });
        Assert.AreEqual(320, r.Store.Current.SidePanelWidth);
        Assert.IsNull(r.Store.Current.Window);
        r.Store.Flush();
        Assert.IsTrue(File.Exists(r.Paths.ShellJson));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void WrongTypedFieldKeepsTheOtherData()
    {
        var r = new Rig();
        r.Seed("{\"sidePanelWidth\":\"wide\",\"sidePanelOpen\":false,\"tipsSeen\":[\"a\",null,\"b\"],\"pins\":[{\"owner\":\"Radio\",\"key\":\"snap\"},{\"owner\":null,\"key\":\"x\"}]}");
        r.Store.Load();
        Assert.AreEqual(320, r.Store.Current.SidePanelWidth);
        Assert.IsFalse(r.Store.Current.SidePanelOpen);
        CollectionAssert.AreEqual((string[])["a", "b"], r.Store.Current.TipsSeen);
        Assert.IsTrue(r.Store.IsPinned(new SettingId("Radio", "snap")));
        Assert.AreEqual(1, r.Store.Current.Pins.Count);
        Assert.AreEqual(0, r.Backups().Length);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void PartialDisplayKeepsDefaultsAndIsNotLossy()
    {
        // A shell.json written before a display key existed must load that key's default, not zero or false (P15).
        var r = new Rig();
        r.Seed("{\"display\":{\"theme\":\"dark\"}}");
        r.Store.Load();
        Assert.AreEqual(DisplayPrefs.Default with { Theme = "dark" }, r.Store.Current.Display);
        r.Store.Update(a => a.FirstRunCompleted = true);
        r.Store.Flush();
        r.Store.Update(a => a.FirstRunCompleted = false);
        r.Store.Flush();
        Assert.AreEqual(0, r.Backups().Length, "a partial display object is not damage");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void PartialDisplayKeepsDefaultsInFieldByFieldLoad()
    {
        var r = new Rig();
        r.Seed("{\"sidePanelWidth\":\"wide\",\"display\":{\"autoLevels\":false,\"contrast\":2}}");
        r.Store.Load();
        Assert.AreEqual(DisplayPrefs.Default with { AutoLevels = false, Contrast = 2 }, r.Store.Current.Display);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void TimerSaveRunsOnUiThread()
    {
        var r = new Rig();
        r.Store.Load();
        r.Store.Update(a => a.FirstRunCompleted = true);
        r.Time.Advance(TimeSpan.FromMilliseconds(600));
        Assert.IsFalse(File.Exists(r.Paths.ShellJson), "nothing is written before the UI thread runs the timer post");
        Assert.AreEqual(1, r.Ui.PendingCount);
        r.Settle(TestContext.CancellationToken);
        Assert.IsTrue(File.Exists(r.Paths.ShellJson));
        StringAssert.Contains(File.ReadAllText(r.Paths.ShellJson), "\"firstRunCompleted\": true");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SaveIsDebounced()
    {
        var r = new Rig();
        r.Store.Load();
        for (int i = 0; i < 10; i++)
        {
            int w = 300 + i;
            r.Store.Update(a => a.SidePanelWidth = w);
            r.Time.Advance(TimeSpan.FromMilliseconds(10));
        }

        r.Time.Advance(TimeSpan.FromMilliseconds(489));
        Assert.AreEqual(0, r.Ui.PendingCount, "still inside the debounce window");
        r.Time.Advance(TimeSpan.FromMilliseconds(12));
        r.Settle(TestContext.CancellationToken);
        Assert.AreEqual(1, r.Store.WriteAttempts);
        StringAssert.Contains(File.ReadAllText(r.Paths.ShellJson), "309");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void DeepNestingTreatedAsCorrupt()
    {
        var r = new Rig();
        r.Seed(string.Concat(Enumerable.Repeat("{\"a\":", 100)) + "1" + new string('}', 100));
        r.Store.Load();
        Assert.AreEqual(1, r.Backups().Length);
        Assert.AreEqual(320, r.Store.Current.SidePanelWidth);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void OversizeFileTreatedAsCorrupt()
    {
        var r = new Rig();
        Directory.CreateDirectory(r.Paths.Root);
        File.WriteAllBytes(r.Paths.ShellJson, new byte[(4 << 20) + 1]);
        r.Store.Load();
        Assert.AreEqual(1, r.Backups().Length);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void UnknownKeysSurviveSave()
    {
        var r = new Rig();
        r.Seed("{\"version\":2,\"future\":{\"x\":1},\"display\":{\"bandPlan\":\"Germany\"}}");
        r.Store.Load();
        Assert.AreEqual("Germany", r.Store.Current.Display.BandPlan);
        r.Store.Update(a => a.SidePanelOpen = false);
        r.Store.Flush();
        using JsonDocument doc = JsonDocument.Parse(File.ReadAllText(r.Paths.ShellJson));
        Assert.AreEqual(1, doc.RootElement.GetProperty("future").GetProperty("x").GetInt32());
        Assert.AreEqual("Germany", doc.RootElement.GetProperty("display").GetProperty("bandPlan").GetString());
        Assert.AreEqual(2, doc.RootElement.GetProperty("version").GetInt32(), "a newer version is not downgraded");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SaveFailureRaisesOnceAndKeepsRunning()
    {
        // Two failed writes are enough to show the streak is reported once; each is a real fsynced write, so a third
        // only spent more of the shared budget (CI run 44280326090). This test has no synchronous Flush, so it takes
        // a larger share of its 45 s timeout for Settles than the default budget.
        var r = new Rig(ioBudget: TimeSpan.FromSeconds(35));
        Directory.CreateDirectory(r.Paths.Root);
        File.WriteAllText(r.Paths.ShellJson, "{}");
        r.Store.Load();
        int failures = 0;
        r.Store.SaveFailed += m =>
        {
            Assert.IsFalse(string.IsNullOrWhiteSpace(m));
            failures++;
        };
        using (new FileStream(r.Paths.ShellJson, FileMode.Open, FileAccess.ReadWrite, FileShare.None))
        {
            for (int i = 0; i < 2; i++)
            {
                int w = 300 + i;
                r.Store.Update(a => a.SidePanelWidth = w);
                r.Time.Advance(TimeSpan.FromMilliseconds(600));
                r.Settle(TestContext.CancellationToken);
            }

            Assert.AreEqual(2, r.Store.WriteAttempts, "both saves were attempted while the file was locked");
            Assert.AreEqual(1, failures);
        }

        Assert.AreEqual(0, Directory.GetFiles(r.Paths.Root, "*.tmp-*").Length);
        r.Store.Update(a => a.SidePanelWidth = 400);
        r.Time.Advance(TimeSpan.FromMilliseconds(600));
        r.Settle(TestContext.CancellationToken);
        Assert.AreEqual(1, failures);
        StringAssert.Contains(File.ReadAllText(r.Paths.ShellJson), "400");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NonAsciiRootRoundTrips()
    {
        string root = Path.Combine(TestPaths.NewTempDir("shell"), "Zo\u00eb-\u03b6", "ZeeSDR");
        var r = new Rig(root);
        r.Store.Load();
        r.Store.Update(a =>
        {
            a.SectionOrder.Add("\u00c9coute-\u03b6");
            a.Display = a.Display with { BandPlan = "\u00d6sterreich" };
        });
        r.Store.Flush();
        var r2 = new Rig(root);
        r2.Store.Load();
        Assert.AreEqual("\u00c9coute-\u03b6", r2.Store.Current.SectionOrder.Single());
        Assert.AreEqual("\u00d6sterreich", r2.Store.Current.Display.BandPlan);
        StringAssert.Contains(r2.Paths.EngineConfigDir, "Zo\u00eb-\u03b6");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void PinsPersistAcrossInstances()
    {
        var r = new Rig();
        r.Store.Load();
        var id = new SettingId("Radio", "snapInterval");
        Assert.IsFalse(r.Store.IsPinned(id));
        r.Store.SetPinned(id, true);
        r.Store.SetPinned(id, true);
        Assert.AreEqual(1, r.Store.Current.Pins.Count);
        r.Store.Flush();
        var r2 = new Rig(r.Paths.Root);
        r2.Store.Load();
        Assert.IsTrue(r2.Store.IsPinned(id));
        r2.Store.SetPinned(id, false);
        r2.Store.Flush();
        var r3 = new Rig(r.Paths.Root);
        r3.Store.Load();
        Assert.IsFalse(r3.Store.IsPinned(id));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void LockedFileAtLoadIsNeverOverwritten()
    {
        var r = new Rig();
        const string original = "{\"sidePanelWidth\":400,\"tipsSeen\":[\"a\"]}";
        r.Seed(original);
        int failures = 0;
        r.Store.SaveFailed += _ => failures++;
        using (new FileStream(r.Paths.ShellJson, FileMode.Open, FileAccess.ReadWrite, FileShare.None))
        {
            r.Store.Load();
            r.Store.Update(a => a.TipsSeen.Add("b"));
            r.Store.Flush();
            Assert.AreEqual(1, failures, "Flush could not recover the load, so it reports and does not write");
        }

        Assert.AreEqual(original, File.ReadAllText(r.Paths.ShellJson));
        Assert.AreEqual(0, r.Backups().Length);
        r.Store.Update(a => a.TipsSeen.Add("c"));
        r.Store.Flush();
        Assert.AreEqual(400, r.Store.Current.SidePanelWidth);
        using JsonDocument doc = JsonDocument.Parse(File.ReadAllText(r.Paths.ShellJson));
        Assert.AreEqual(400, doc.RootElement.GetProperty("sidePanelWidth").GetDouble());
        Assert.AreEqual(3, doc.RootElement.GetProperty("tipsSeen").GetArrayLength());
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void FlushRetriesEvenIfFailureReportHasNotRunYet()
    {
        var r = new Rig();
        Directory.CreateDirectory(r.Paths.Root);
        File.WriteAllText(r.Paths.ShellJson, "{}");
        r.Store.Load();
        using (new FileStream(r.Paths.ShellJson, FileMode.Open, FileAccess.ReadWrite, FileShare.None))
        {
            r.Store.Update(a => a.SidePanelWidth = 455);
            r.Time.Advance(TimeSpan.FromMilliseconds(600));
            r.Ui.RunAll(); // runs the timer post, which queues the write
            Bounded.Wait(() => r.Store.IdleTask.IsCompleted, Bounded.Io, "failed write", TestContext.CancellationToken);
            Assert.AreEqual(1, r.Ui.PendingCount, "the failure report is queued but has not run");
        }

        r.Store.Flush();
        StringAssert.Contains(File.ReadAllText(r.Paths.ShellJson), "455");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void PendingCapKeepsTheNewestChanges()
    {
        var r = new Rig();
        r.Seed("{\"tipsSeen\":[\"a\"]}");
        using (new FileStream(r.Paths.ShellJson, FileMode.Open, FileAccess.ReadWrite, FileShare.None))
        {
            r.Store.Load();
            for (int i = 0; i < 1100; i++)
            {
                int x = i;
                r.Store.Update(a => a.Window = new WindowPlacementData(x, 0, 800, 600, false));
            }
        }

        r.Store.Flush();
        Assert.AreEqual(1099, r.Store.Current.Window!.X);
        using JsonDocument doc = JsonDocument.Parse(File.ReadAllText(r.Paths.ShellJson));
        Assert.AreEqual(1099, doc.RootElement.GetProperty("window").GetProperty("x").GetDouble());
        Assert.AreEqual(1, doc.RootElement.GetProperty("tipsSeen").GetArrayLength());
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void UpdateBeforeLoadNeverWrites()
    {
        var r = new Rig();
        r.Store.Update(a => a.FirstRunCompleted = true);
        r.Time.Advance(TimeSpan.FromMilliseconds(600));
        r.Settle(TestContext.CancellationToken);
        r.Store.Flush();
        Assert.IsFalse(File.Exists(r.Paths.ShellJson));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void FailedWriteIsRetriedByFinalFlush()
    {
        var r = new Rig();
        Directory.CreateDirectory(r.Paths.Root);
        File.WriteAllText(r.Paths.ShellJson, "{}");
        r.Store.Load();
        using (new FileStream(r.Paths.ShellJson, FileMode.Open, FileAccess.ReadWrite, FileShare.None))
        {
            r.Store.Update(a => a.SidePanelWidth = 444);
            r.Time.Advance(TimeSpan.FromMilliseconds(600));
            r.Settle(TestContext.CancellationToken);
        }

        r.Store.Flush();
        StringAssert.Contains(File.ReadAllText(r.Paths.ShellJson), "444");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void StaleTempFilesAreSweptAtLoad()
    {
        var r = new Rig();
        Directory.CreateDirectory(r.Paths.Root);
        string stale = r.Paths.ShellJson + ".tmp-123";
        File.WriteAllText(stale, "x");
        File.SetLastWriteTimeUtc(stale, new DateTime(2000, 1, 1, 0, 0, 0, DateTimeKind.Utc));
        r.Store.Load();
        Assert.IsFalse(File.Exists(stale));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void LossyLoadKeepsOneBackupCopyBeforeFirstSave()
    {
        var r = new Rig();
        const string original = "{\"sidePanelWidth\":\"wide\",\"sidePanelOpen\":false}";
        r.Seed(original);
        r.Store.Load();
        Assert.AreEqual(0, r.Backups().Length);
        r.Store.Update(a => a.FirstRunCompleted = true);
        r.Store.Flush();
        r.Store.Update(a => a.FirstRunCompleted = false);
        r.Store.Flush();
        Assert.AreEqual(1, r.Backups().Length);
        Assert.AreEqual(original, File.ReadAllText(r.Backups()[0]));
        Assert.IsTrue(File.Exists(r.Paths.ShellJson));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void AppPathsLayout()
    {
        var p = new AppPaths(@"C:\x\ZeeSDR");
        Assert.AreEqual(@"C:\x\ZeeSDR\engine", p.EngineConfigDir);
        Assert.AreEqual(@"C:\x\ZeeSDR\shell.json", p.ShellJson);
        Assert.AreEqual(@"C:\x\ZeeSDR\bookmarks.json", p.BookmarksJson);
        Assert.AreEqual(@"C:\x\ZeeSDR\palettes", p.PalettesDir);
        Assert.AreEqual(@"C:\x\ZeeSDR\bandplans", p.BandPlansDir);
        Assert.AreEqual(@"C:\x\ZeeSDR\logs", AppPaths.FromCommandLine(@"C:\x\ZeeSDR").LogsDir);
        AppPaths d = AppPaths.FromCommandLine(null);
        StringAssert.EndsWith(d.Root, "ZeeSDR");
        StringAssert.EndsWith(d.LogsDir, @"ZeeSDR\logs");
        Assert.AreNotEqual(Path.Combine(d.Root, "logs"), d.LogsDir);
    }
}
