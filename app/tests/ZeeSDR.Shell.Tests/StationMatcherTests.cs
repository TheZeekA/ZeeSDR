// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using ZeeSDR.Shell.Bookmarks;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class StationMatcherTests
{
    private static BookmarkList List(string name, bool shown, params Bookmark[] items) => new(name, shown, items);

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NearestWithinTolerance()
    {
        var m = new StationMatcher([List("FM", true,
            new Bookmark("A", 100.0e6, null, "WFM", "FM"),
            new Bookmark("B", 100.4e6, null, "WFM", "FM"))]);
        Assert.AreEqual("A", m.Match(100.03e6, "WFM")?.Bookmark.Name);
        Assert.AreEqual(30_000, m.Match(100.03e6, "WFM")!.DistanceHz, 0.01);
        Assert.AreEqual("B", m.Match(100.38e6, "WFM")?.Bookmark.Name);
        Assert.AreEqual("A", m.Match(99.95e6, "NFM")?.Bookmark.Name, "the bookmark's own mode sets its tolerance");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NothingBetweenStations()
    {
        var m = new StationMatcher([List("FM", true,
            new Bookmark("A", 100.0e6, null, "WFM", "FM"),
            new Bookmark("B", 100.4e6, null, "WFM", "FM"))]);
        Assert.IsNull(m.Match(100.2e6, "WFM"));
        Assert.IsNull(new StationMatcher([]).Match(100e6, "WFM"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ToleranceTable()
    {
        static Bookmark B(string? mode, double? bw = null) => new("x", 1e8, bw, mode, "L");
        Assert.AreEqual(50_000, StationMatcher.ToleranceHz(B("WFM"), null));
        Assert.AreEqual(6_250, StationMatcher.ToleranceHz(B("NFM"), null));
        Assert.AreEqual(5_000, StationMatcher.ToleranceHz(B("AM"), null));
        Assert.AreEqual(2_500, StationMatcher.ToleranceHz(B("DSB"), null));
        Assert.AreEqual(1_500, StationMatcher.ToleranceHz(B("USB"), null));
        Assert.AreEqual(1_500, StationMatcher.ToleranceHz(B("LSB"), null));
        Assert.AreEqual(500, StationMatcher.ToleranceHz(B("CW"), null));
        Assert.AreEqual(0, StationMatcher.ToleranceHz(B("RAW"), null));
        Assert.AreEqual(6_250, StationMatcher.ToleranceHz(B(null), "NFM"), "no mode: the radio's");
        Assert.AreEqual(50_000, StationMatcher.ToleranceHz(B("WFM"), "NFM"), "the bookmark's mode wins");
        Assert.AreEqual(100_000, StationMatcher.ToleranceHz(B("NFM", 200_000), null), "bandwidth halved");
        Assert.AreEqual(100_000, StationMatcher.ToleranceHz(B("NFM", 1_000_000), null), "capped at 100 kHz");
        Assert.AreEqual(6_000, StationMatcher.ToleranceHz(B("WFM", 12_000), null));

        var raw = new StationMatcher([List("L", true, new Bookmark("raw", 1e8, null, "RAW", "L"))]);
        Assert.IsNotNull(raw.Match(1e8 + 1, "RAW"), "RAW: exact within 1 Hz");
        Assert.IsNull(raw.Match(1e8 + 2, "RAW"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ShownListsWinTies()
    {
        var m = new StationMatcher(
        [
            List("A", false, new Bookmark("hidden", 100e6, null, "WFM", "A")),
            List("B", true, new Bookmark("shown", 100e6, null, "WFM", "B")),
            List("C", true, new Bookmark("later list", 100e6, null, "WFM", "C")),
        ]);
        Assert.AreEqual("shown", m.Match(100e6, "WFM")!.Bookmark.Name);
        var order = new StationMatcher([List("C", true, new Bookmark("first", 100e6, null, "WFM", "C"), new Bookmark("second", 100e6, 150e3, "WFM", "C"))]);
        Assert.AreEqual("first", order.Match(100e6, "WFM")!.Bookmark.Name, "then bookmark order");
        var nearest = new StationMatcher(
        [
            List("B", true, new Bookmark("far", 100.02e6, null, "WFM", "B")),
            List("A", false, new Bookmark("near", 100.001e6, null, "WFM", "A")),
        ]);
        Assert.AreEqual("near", nearest.Match(100e6, "WFM")!.Bookmark.Name, "nearest first, even in a hidden list");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ManyBookmarksFast()
    {
        var items = new Bookmark[16384];
        for (int i = 0; i < items.Length; i++)
        {
            items[i] = new Bookmark("b" + i, 50e6 + (i * 25_000.0), null, i % 2 == 0 ? "NFM" : "WFM", "L");
        }

        var m = new StationMatcher([List("L", true, items)]);
        var sw = Stopwatch.StartNew();
        int hits = 0;
        for (int i = 0; i < 10_000; i++)
        {
            if (m.Match(50e6 + (i * 37_123.0 % 400e6), "WFM") is not null)
            {
                hits++;
            }
        }

        sw.Stop();
        Assert.IsGreaterThan(0, hits);
        Assert.IsLessThan(1000, sw.ElapsedMilliseconds, $"10 000 matches took {sw.ElapsedMilliseconds} ms");
    }
}
