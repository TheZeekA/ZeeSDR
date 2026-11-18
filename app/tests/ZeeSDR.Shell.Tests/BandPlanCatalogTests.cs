// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Concurrent;
using System.Globalization;
using System.Text;
using ZeeSDR.Shell.Palette;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class BandPlanCatalogTests
{
    private static readonly string[] Expected = ["ok", "ok2"];

    public TestContext TestContext { get; set; } = null!;

    private static BandPlanCatalog Make(string imported, List<string> log) =>
        new(PaletteProviderTests.ShippedDir, imported, log.Add);

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void LoadsShippedPlan()
    {
        var log = new List<string>();
        BandPlanCatalog c = Make(TestPaths.NewTempDir("bp"), log);
        CollectionAssert.Contains(c.Names.ToArray(), "General");
        BandPlan p = c.Get("General")!;
        Assert.IsGreaterThan(30, p.Bands.Count);
        Band air = p.Bands.First(b => b.Name == "Air Band Voice");
        Assert.AreEqual("aviation", air.Type);
        Assert.AreEqual(118_000_000d, air.StartHz);
        Assert.AreEqual(137_000_000d, air.EndHz);
        StringAssert.Contains(c.RawJson("General"), "Air Band Voice");
        Assert.IsNull(c.Get("Nope"));
        Assert.IsNull(c.RawJson("Nope"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void BadFilesAndEntriesAreSkippedWithLogLines()
    {
        string dir = TestPaths.NewTempDir("bp-bad");
        File.WriteAllText(Path.Combine(dir, "broken.json"), "{ not json");
        File.WriteAllText(Path.Combine(dir, "deep.json"), new string('[', 5000) + new string(']', 5000));
        File.WriteAllText(Path.Combine(dir, "notobj.json"), "[1,2,3]");
        File.WriteAllText(Path.Combine(dir, "nobands.json"), "{\"name\":\"NoBands\"}");
        File.WriteAllText(Path.Combine(dir, "mixed.json"),
            "{\"name\":\"Mixed\",\"bands\":[{\"name\":\"ok\",\"type\":\"amateur\",\"start\":1,\"end\":2},"
            + "{\"name\":\"rev\",\"type\":\"x\",\"start\":5,\"end\":2},{\"name\":7,\"start\":1,\"end\":2},"
            + "{\"name\":\"neg\",\"type\":\"x\",\"start\":-1,\"end\":2},{\"name\":\"big\",\"type\":\"x\",\"start\":1,\"end\":1e999},"
            + "{\"name\":\"str\",\"type\":\"x\",\"start\":\"1\",\"end\":2},\"junk\",null,"
            + "{\"name\":\"ok2\",\"start\":10,\"end\":20}]}");
        using (FileStream f = File.Create(Path.Combine(dir, "huge.json")))
        {
            f.SetLength((4 * 1024 * 1024) + 1);
        }

        var log = new List<string>();
        BandPlanCatalog c = Make(dir, log);

        Assert.IsNull(c.Get("broken"));
        Assert.IsNull(c.Get("huge"));
        Assert.IsNull(c.Get("NoBands"));
        BandPlan mixed = c.Get("Mixed")!;
        CollectionAssert.AreEqual(Expected, mixed.Bands.Select(b => b.Name).ToArray());
        Assert.IsGreaterThanOrEqualTo(5, log.Count);
        CollectionAssert.Contains(c.Names.ToArray(), "General");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void BandCountIsCapped()
    {
        string dir = TestPaths.NewTempDir("bp-many");
        var sb = new StringBuilder("{\"name\":\"Many\",\"bands\":[");
        for (int i = 0; i < 3000; i++)
        {
            sb.Append(i > 0 ? "," : "").Append(CultureInfo.InvariantCulture, $"{{\"name\":\"b{i}\",\"type\":\"x\",\"start\":{i},\"end\":{i + 1}}}");
        }

        File.WriteAllText(Path.Combine(dir, "many.json"), sb.Append("]}").ToString());
        BandPlan p = Make(dir, []).Get("Many")!;
        Assert.HasCount(2048, p.Bands);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ReloadSeesNewImportsAndRaisesChanged()
    {
        string dir = TestPaths.NewTempDir("bp-reload");
        BandPlanCatalog c = Make(dir, []);
        int changed = 0;
        c.Changed += () => changed++;
        Assert.IsNull(c.Get("Late"));
        File.WriteAllText(Path.Combine(dir, "late.json"), "{\"name\":\"Late\",\"bands\":[{\"name\":\"a\",\"type\":\"x\",\"start\":1,\"end\":2}]}");
        c.Reload();
        Assert.IsNotNull(c.Get("Late"));
        Assert.AreEqual(1, changed);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ReloadAsyncReadsOffTheUiThreadAndSwapsOnIt()
    {
        CancellationToken ct = TestContext.CancellationToken;
        string dir = TestPaths.NewTempDir("bp-async");
        File.WriteAllText(Path.Combine(dir, "broken.json"), "{ not json");
        File.WriteAllText(Path.Combine(dir, "late.json"), "{\"name\":\"Late\",\"bands\":[{\"name\":\"a\",\"type\":\"x\",\"start\":1,\"end\":2}]}");
        var ui = new QueueDispatcher();
        int uiThread = Environment.CurrentManagedThreadId;
        var logThreads = new ConcurrentBag<int>();
        var c = new BandPlanCatalog(PaletteProviderTests.ShippedDir, dir, _ => logThreads.Add(Environment.CurrentManagedThreadId), ui);
        int changed = 0;
        int changedOn = -1;
        c.Changed += () =>
        {
            changed++;
            changedOn = Environment.CurrentManagedThreadId;
        };

        Assert.IsEmpty(c.Names, "the dispatcher-bound catalog reads nothing in its constructor");
        Assert.IsEmpty(logThreads);

        Task reload = c.ReloadAsync();
        Bounded.Wait(() => ui.PendingCount > 0, TimeSpan.FromSeconds(5), "the loaded snapshot to be posted", ct);
        Assert.IsEmpty(c.Names, "the snapshot is swapped only on the UI thread");
        Assert.AreEqual(0, changed);
        Assert.IsFalse(reload.IsCompleted);

        ui.RunAll();
        Bounded.Wait(() => reload.IsCompleted, TimeSpan.FromSeconds(5), "ReloadAsync to complete", ct);

        CollectionAssert.Contains(c.Names.ToArray(), "General");
        Assert.IsNotNull(c.Get("Late"));
        Assert.AreEqual(1, changed);
        Assert.AreEqual(uiThread, changedOn, "Changed is raised on the UI thread");
        Assert.IsNotEmpty(logThreads, "the broken file was logged");
        Assert.IsFalse(logThreads.Contains(uiThread), "the files were read off the UI thread");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ReloadAsyncWithAClosedDispatcherCompletesWithoutSwapping()
    {
        CancellationToken ct = TestContext.CancellationToken;
        var ui = new QueueDispatcher { Closed = true };
        var c = new BandPlanCatalog(PaletteProviderTests.ShippedDir, TestPaths.NewTempDir("bp-closed"), _ => { }, ui);
        Task reload = c.ReloadAsync();
        Bounded.Wait(() => reload.IsCompleted, TimeSpan.FromSeconds(5), "ReloadAsync to complete", ct);
        Assert.IsEmpty(c.Names);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ReloadAsyncNewestLoadWins()
    {
        CancellationToken ct = TestContext.CancellationToken;
        string dir = TestPaths.NewTempDir("bp-order");
        var ui = new QueueDispatcher();
        var c = new BandPlanCatalog(PaletteProviderTests.ShippedDir, dir, _ => { }, ui);

        Task older = c.ReloadAsync();
        Bounded.Wait(() => ui.PendingCount == 1, TimeSpan.FromSeconds(5), "the first load to be posted", ct);
        File.WriteAllText(Path.Combine(dir, "late.json"), "{\"name\":\"Late\",\"bands\":[{\"name\":\"a\",\"type\":\"x\",\"start\":1,\"end\":2}]}");
        Task newer = c.ReloadAsync();
        Bounded.Wait(() => ui.PendingCount == 2, TimeSpan.FromSeconds(5), "the second load to be posted", ct);

        ui.RunNewestFirst(); // the newer snapshot lands first; the older one must not replace it
        Bounded.Wait(() => older.IsCompleted && newer.IsCompleted, TimeSpan.FromSeconds(5), "both reloads to complete", ct);

        Assert.IsNotNull(c.Get("Late"), "the snapshot of the reload started last is kept");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ReloadAsyncChangedHandlerThatThrowsIsLogged()
    {
        CancellationToken ct = TestContext.CancellationToken;
        var ui = new QueueDispatcher();
        var log = new ConcurrentQueue<string>();
        var c = new BandPlanCatalog(PaletteProviderTests.ShippedDir, TestPaths.NewTempDir("bp-throw"), log.Enqueue, ui);
        c.Changed += () => throw new InvalidOperationException("boom");

        Task reload = c.ReloadAsync();
        Bounded.Wait(() => ui.PendingCount > 0, TimeSpan.FromSeconds(5), "the load to be posted", ct);
        ui.RunAll(); // must not throw onto the dispatcher
        Bounded.Wait(() => reload.IsCompleted, TimeSpan.FromSeconds(5), "ReloadAsync to complete", ct);

        Assert.IsFalse(reload.IsFaulted);
        CollectionAssert.Contains(c.Names.ToArray(), "General");
        Assert.IsTrue(log.Any(l => l.Contains("boom", StringComparison.Ordinal)), string.Join("\n", log));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ReloadAsyncCompletesWhenThePostNeverRuns()
    {
        CancellationToken ct = TestContext.CancellationToken;
        var ui = new QueueDispatcher(); // accepts the post, never runs it (a queue that shut down)
        var c = new BandPlanCatalog(PaletteProviderTests.ShippedDir, TestPaths.NewTempDir("bp-lost"), _ => { }, ui)
        {
            PostTimeoutForTests = TimeSpan.FromMilliseconds(200),
        };

        Task reload = c.ReloadAsync();
        Bounded.Wait(() => reload.IsCompleted, TimeSpan.FromSeconds(5), "ReloadAsync to give up on the lost post", ct);
        Assert.IsEmpty(c.Names);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ShippedNamesListOnlyTheShippedPlans()
    {
        string dir = TestPaths.NewTempDir("bp-shipped");
        File.WriteAllText(Path.Combine(dir, "late.json"), "{\"name\":\"Late\",\"bands\":[{\"name\":\"a\",\"type\":\"x\",\"start\":1,\"end\":2}]}");
        BandPlanCatalog c = Make(dir, []);

        CollectionAssert.Contains(c.ShippedNames.ToArray(), "General");
        CollectionAssert.DoesNotContain(c.ShippedNames.ToArray(), "Late");
        CollectionAssert.Contains(c.Names.ToArray(), "Late");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ReloadAsyncWithoutADispatcherIsSynchronous()
    {
        string dir = TestPaths.NewTempDir("bp-sync");
        BandPlanCatalog c = Make(dir, []);
        int changed = 0;
        c.Changed += () => changed++;
        File.WriteAllText(Path.Combine(dir, "late.json"), "{\"name\":\"Late\",\"bands\":[{\"name\":\"a\",\"type\":\"x\",\"start\":1,\"end\":2}]}");
        Task reload = c.ReloadAsync();
        Assert.IsTrue(reload.IsCompleted);
        Assert.IsNotNull(c.Get("Late"));
        Assert.AreEqual(1, changed);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void MissingDirectoriesAreFine()
    {
        var c = new BandPlanCatalog(Path.Combine(Path.GetTempPath(), "zee-nope-1"), Path.Combine(Path.GetTempPath(), "zee-nope-2"), _ => { });
        Assert.IsEmpty(c.Names);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EmojiAtTheNameClipBoundaryIsKeptWhole()
    {
        string dir = TestPaths.NewTempDir("bp-emoji");
        string name = new string('a', 99) + "\U0001F600" + "zzz";
        File.WriteAllText(Path.Combine(dir, "e.json"),
            "{\"name\":\"Emoji\",\"bands\":[{\"name\":\"" + name + "\",\"type\":\"x\",\"start\":1,\"end\":2},"
            + "{\"name\":\"lone\\ud83d\",\"type\":\"x\",\"start\":3,\"end\":4}]}");
        BandPlan p = Make(dir, []).Get("Emoji")!;
        foreach (Band b in p.Bands)
        {
            _ = b.Name.Normalize(NormalizationForm.FormD); // throws on a lone surrogate
        }

        Assert.IsNotNull(FuzzyMatcher.Score("aaa", p.Bands[0].Name));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RawJsonHoldsOnlyTheAcceptedBands()
    {
        string dir = TestPaths.NewTempDir("bp-raw");
        File.WriteAllText(Path.Combine(dir, "r.json"),
            "{\"name\":\"Raw\",\"bands\":[{\"name\":\"good\",\"type\":\"amateur\",\"start\":1,\"end\":2,\"hint\":\"Hi there\"},"
            + "{\"name\":\"rev\",\"type\":\"x\",\"start\":5,\"end\":2},{\"name\":\"nostart\",\"end\":2},7]}");
        BandPlanCatalog c = Make(dir, []);
        string raw = c.RawJson("Raw")!;
        using var doc = System.Text.Json.JsonDocument.Parse(raw, new System.Text.Json.JsonDocumentOptions { MaxDepth = 16 });
        System.Text.Json.JsonElement bands = doc.RootElement.GetProperty("bands");
        Assert.AreEqual(1, bands.GetArrayLength());
        Assert.AreEqual("good", bands[0].GetProperty("name").GetString());
        Assert.AreEqual("Hi there", bands[0].GetProperty("hint").GetString());
        Assert.AreEqual(1d, bands[0].GetProperty("start").GetDouble());
        Assert.IsLessThan(1 << 20, raw.Length);
        Assert.AreEqual("Raw", doc.RootElement.GetProperty("name").GetString());
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RawJsonOfAFullPlanStaysUnderTheRendererLimit()
    {
        string dir = TestPaths.NewTempDir("bp-fat");
        var sb = new StringBuilder("{\"name\":\"Fat\",\"bands\":[");
        string hint = new string('h', 600);
        for (int i = 0; i < 2048; i++)
        {
            sb.Append(i > 0 ? "," : "").Append(CultureInfo.InvariantCulture, $"{{\"name\":\"{new string('n', 100)}{i}\",\"type\":\"{new string('t', 60)}\",\"start\":{i},\"end\":{i + 1},\"hint\":\"{hint}\"}}");
        }

        File.WriteAllText(Path.Combine(dir, "fat.json"), sb.Append("]}").ToString());
        // The file is over 1 MiB of input but under the 4 MiB read cap; the plan sent on stays under the renderer's 1 MiB.
        BandPlanCatalog c = Make(dir, []);
        Assert.IsLessThan(1 << 20, Encoding.UTF8.GetByteCount(c.RawJson("Fat")!));
        Assert.HasCount(2048, c.Get("Fat")!.Bands);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EmptyAndNoneNamedPlansAreNotListed()
    {
        string dir = TestPaths.NewTempDir("bp-names");
        File.WriteAllText(Path.Combine(dir, "empty.json"), "{\"name\":\"Empty\",\"bands\":[{\"name\":\"bad\",\"start\":9,\"end\":1}]}");
        File.WriteAllText(Path.Combine(dir, "none.json"), "{\"name\":\"nOnE\",\"bands\":[{\"name\":\"a\",\"type\":\"x\",\"start\":1,\"end\":2}]}");
        var log = new List<string>();
        BandPlanCatalog c = Make(dir, log);
        Assert.IsNull(c.Get("Empty"));
        Assert.IsNull(c.Get("none"));
        Assert.IsFalse(c.Names.Any(n => n.Equals("none", StringComparison.OrdinalIgnoreCase)));
        Assert.IsTrue(log.Any(l => l.Contains("empty.json", StringComparison.OrdinalIgnoreCase)));
        Assert.IsTrue(log.Any(l => l.Contains("none.json", StringComparison.OrdinalIgnoreCase)));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void TotalBudgetStopsFurtherReads()
    {
        string dir = TestPaths.NewTempDir("bp-budget");
        for (int i = 0; i < 12; i++)
        {
            using FileStream f = File.Create(Path.Combine(dir, $"f{i:D2}.json"));
            f.SetLength(3_900_000);
        }

        var log = new List<string>();
        _ = Make(dir, log);
        Assert.IsTrue(log.Any(l => l.Contains("too many band-plan files", StringComparison.Ordinal)), string.Join("\n", log));
        Assert.IsLessThanOrEqualTo(9, log.Count(l => l.Contains("skipped f", StringComparison.Ordinal) && !l.Contains("too many", StringComparison.Ordinal)));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NewestImportedPlanOfANameWins()
    {
        string dir = TestPaths.NewTempDir("bp-newest");
        string a = Path.Combine(dir, "MyPlan.json");
        string b = Path.Combine(dir, "MyPlan (2).json");
        File.WriteAllText(a, "{\"name\":\"MyPlan\",\"bands\":[{\"name\":\"old\",\"start\":1,\"end\":2}]}");
        File.WriteAllText(b, "{\"name\":\"MyPlan\",\"bands\":[{\"name\":\"new\",\"start\":1,\"end\":2}]}");
        File.SetLastWriteTimeUtc(a, new DateTime(2026, 1, 1, 0, 0, 0, DateTimeKind.Utc));
        File.SetLastWriteTimeUtc(b, new DateTime(2026, 6, 1, 0, 0, 0, DateTimeKind.Utc));
        var log = new List<string>();

        BandPlanCatalog c = Make(dir, log);
        Assert.AreEqual("new", c.Get("MyPlan")!.Bands[0].Name, "the newer file wins, whatever the names sort as");

        File.SetLastWriteTimeUtc(a, new DateTime(2026, 9, 1, 0, 0, 0, DateTimeKind.Utc));
        c.Reload();
        Assert.AreEqual("old", c.Get("MyPlan")!.Bands[0].Name);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void TimestampTiesFavourTheHigherSuffix()
    {
        string dir = TestPaths.NewTempDir("bp-tie");
        var when = new DateTime(2026, 3, 1, 0, 0, 0, DateTimeKind.Utc); // FAT/exFAT keep 2 s steps: copies can share a time
        foreach ((string file, string band) in new[] { ("MyPlan.json", "a"), ("MyPlan (2).json", "b"), ("MyPlan (10).json", "c"), ("MyPlan (9).json", "d") })
        {
            string path = Path.Combine(dir, file);
            File.WriteAllText(path, "{\"name\":\"MyPlan\",\"bands\":[{\"name\":\"" + band + "\",\"start\":1,\"end\":2}]}");
            File.SetLastWriteTimeUtc(path, when);
        }

        BandPlanCatalog c = Make(dir, []);

        Assert.AreEqual("c", c.Get("MyPlan")!.Bands[0].Name, "the highest (n) is the latest import");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NewestPlanSurvivesTheByteBudget()
    {
        string dir = TestPaths.NewTempDir("bp-budget-newest");
        var old = new DateTime(2026, 1, 1, 0, 0, 0, DateTimeKind.Utc);
        for (int i = 0; i < 12; i++)
        {
            string path = Path.Combine(dir, $"f{i:D2}.json");
            using (FileStream f = File.Create(path))
            {
                f.SetLength(3_900_000);
            }

            File.SetLastWriteTimeUtc(path, old.AddMinutes(i));
        }

        string fresh = Path.Combine(dir, "zz-fresh.json");
        File.WriteAllText(fresh, "{\"name\":\"Fresh\",\"bands\":[{\"name\":\"x\",\"start\":1,\"end\":2}]}");
        File.SetLastWriteTimeUtc(fresh, old.AddDays(30));

        BandPlanCatalog c = Make(dir, []);

        Assert.IsNotNull(c.Get("Fresh"), "the budget is spent newest first");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NewestPlanBeyondTheListingWindowIsLoaded()
    {
        string dir = TestPaths.NewTempDir("bp-window");
        var start = new DateTime(2026, 1, 1, 0, 0, 0, DateTimeKind.Utc);
        for (int i = 0; i < 600; i++)
        {
            string path = Path.Combine(dir, $"p{i:D3}.json");
            File.WriteAllText(path, "{\"name\":\"p" + i.ToString("D3", CultureInfo.InvariantCulture) + "\",\"bands\":[{\"name\":\"x\",\"start\":1,\"end\":2}]}");
            File.SetLastWriteTimeUtc(path, start.AddMinutes(i));
        }

        BandPlanCatalog c = Make(dir, []);

        Assert.IsNotNull(c.Get("p599"), "the newest file is kept, although its name sorts last");
        Assert.IsNull(c.Get("p000"), "the oldest files are the ones dropped");
    }
}
