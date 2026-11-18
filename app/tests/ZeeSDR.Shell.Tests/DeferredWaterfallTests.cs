// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class DeferredWaterfallTests
{
    private static string[] A(params string[] items) => items;

    private const string P1 = "{\"name\":\"Mine\",\"stops\":[]}";
    private const string P2 = "{\"name\":\"Theirs\",\"stops\":[]}";

    private static DisplaySettings Display(int palette) =>
        new(palette, true, -110, -30, 1, 0, 0.3f, 0x3E7, 0.3f, 10, 0, 0);

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ReplaysOnAttach()
    {
        var d = new DeferredWaterfall();
        Bookmark[] early = [new("A", 1e6, null, null, "General")];
        Bookmark[] late = [new("A", 1e6, null, null, "General"), new("B", 2e6, 12500, "NFM", "General")];
        d.ApplyDisplay(Display(1));
        d.ApplyDisplay(Display(8));
        d.SetBookmarks(early);
        d.SetBookmarks(late);
        d.SetBandPlan("{\"old\":1}");
        d.SetBandPlan("{\"bands\":[]}");
        d.AddPersistedPalette(P1);
        Assert.AreEqual(8, d.ImportPalette(P2), "the index it will have");
        Assert.IsFalse(d.IsAttached);

        var real = new FakeWaterfall();
        d.Attach(real);

        Assert.IsTrue(d.IsAttached);
        CollectionAssert.AreEqual(
            A("ImportPalette(" + P1 + ")", "ImportPalette(" + P2 + ")", "ApplyDisplay", "SetBookmarks(2)", "SetBandPlan({\"bands\":[]})"),
            real.Calls);
        Assert.AreEqual(Display(8), real.Displays.Single(), "the latest display");
        CollectionAssert.AreEqual(late, real.BookmarkSets.Single().ToArray());

        // Attached: every call is forwarded.
        real.Calls.Clear();
        d.ApplyDisplay(Display(2));
        d.ResetView();
        CollectionAssert.AreEqual(A("ApplyDisplay", "ResetView"), real.Calls);
        CollectionAssert.AreEqual(real.PaletteNames.ToArray(), d.PaletteNames.ToArray());

        // Detached: nothing reaches the old renderer, and the latest state replays on the next attach.
        d.Detach();
        Assert.IsFalse(d.IsAttached);
        real.Calls.Clear();
        d.ApplyDisplay(Display(3));
        d.ResetView();
        Assert.IsEmpty(real.Calls);

        var next = new FakeWaterfall();
        d.Attach(next);
        Assert.AreEqual("ApplyDisplay", next.Calls[2]);
        Assert.AreEqual(Display(3), next.Displays.Single());
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void DetachedDefaults()
    {
        var d = new DeferredWaterfall();
        CollectionAssert.AreEqual(FakeWaterfall.BuiltIns, d.PaletteNames.ToArray(), "the 7 built-ins");

        d.AddPersistedPalette(P1);
        d.ImportPalette(P2);
        Assert.AreEqual(-1, d.ImportPalette("{\"no name\":1}"), "a palette without a name is refused");
        Assert.AreEqual(-1, d.ImportPalette("not json"));
        CollectionAssert.AreEqual(FakeWaterfall.BuiltIns.Concat(["Mine", "Theirs"]).ToArray(), d.PaletteNames.ToArray());

        EngineResult r = d.SnapshotAsync("x.png").GetAwaiter().GetResult();
        Assert.AreEqual(EngineStatus.Unavailable, r.Status);
        d.ResetView(); // nothing to do, and no throw
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AttachedImportIsRememberedOnlyWhenAccepted()
    {
        var d = new DeferredWaterfall();
        var real = new FakeWaterfall();
        d.Attach(real);
        Assert.AreEqual(7, d.ImportPalette(P1));
        Assert.AreEqual(-1, d.ImportPalette("{\"refused\":true}"));
        d.Detach();

        var next = new FakeWaterfall();
        d.Attach(next);
        CollectionAssert.AreEqual(A("ImportPalette(" + P1 + ")"), next.Calls.Where(c => c.StartsWith("ImportPalette", StringComparison.Ordinal)).ToArray());
    }
}
