// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text;
using ZeeSDR.Shell.Palette;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class BandPlanCatalogTests
{
    private static readonly string[] Expected = ["ok", "ok2"];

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
    public void MissingDirectoriesAreFine()
    {
        var c = new BandPlanCatalog(Path.Combine(Path.GetTempPath(), "zee-nope-1"), Path.Combine(Path.GetTempPath(), "zee-nope-2"), _ => { });
        Assert.IsEmpty(c.Names);
    }
}
