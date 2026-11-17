// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Waterfall;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class BookmarkStoreTests
{
    private static AppPaths Paths() => new(TestPaths.NewTempDir("bm"));

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AddRemovePersistsAndRaisesChanged()
    {
        AppPaths p = Paths();
        var s = new BookmarkStore(p, _ => { });
        int changed = 0;
        s.Changed += () => changed++;
        s.Add(new Bookmark("FM 1", 100.1e6, 150e3, "WFM", ""));
        Assert.AreEqual(1, changed);
        Assert.AreEqual("General", s.Lists.Single().Name);
        var again = new BookmarkStore(p, _ => { });
        Bookmark b = again.Shown.Single();
        Assert.AreEqual(100.1e6, b.FrequencyHz);
        Assert.AreEqual("WFM", b.Mode);
        Assert.AreEqual("General", b.List);
        again.Remove(b);
        Assert.AreEqual(0, new BookmarkStore(p, _ => { }).Shown.Count);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void MergeDeDuplicates()
    {
        var s = new BookmarkStore(Paths(), _ => { });
        s.Add(new Bookmark("Air", 118.0e6, null, "AM", "Aviation"));
        s.MergeImported(
        [
            new BookmarkList("Aviation", true,
            [
                new Bookmark("Air", 118.0e6 + 0.5, null, "AM", "Aviation"), // duplicate within 1 Hz
                new Bookmark("Air", 118.0e6 + 5, null, "AM", "Aviation"), // different frequency, kept
                new Bookmark("Tower", 118.0e6, null, "AM", "Aviation"), // different name, kept
            ]),
            new BookmarkList("Marine", false, [new Bookmark("Ch16", 156.8e6, null, "NFM", "Marine")]),
        ]);
        Assert.AreEqual(2, s.Lists.Count);
        Assert.AreEqual(3, s.Lists.Single(l => l.Name == "Aviation").Bookmarks.Count);
        Assert.AreEqual(3, s.Shown.Count, "the Marine list is not shown");
        int n = s.Lists.Sum(l => l.Bookmarks.Count);
        s.MergeImported([new BookmarkList("Marine", false, [new Bookmark("ch16", 156.8e6, null, null, "Marine")])]);
        Assert.AreEqual(n, s.Lists.Sum(l => l.Bookmarks.Count));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ShownCapsAt4096()
    {
        AppPaths p = Paths();
        var sb = new StringBuilder("{\"version\":1,\"lists\":[{\"name\":\"Big\",\"shown\":true,\"bookmarks\":[");
        for (int i = 0; i < 5000; i++)
        {
            sb.Append(i > 0 ? "," : "").Append("{\"name\":\"b").Append(i).Append("\",\"frequency\":").Append(1000000 + (i * 10)).Append('}');
        }

        sb.Append("]}]}");
        Directory.CreateDirectory(p.Root);
        File.WriteAllText(p.BookmarksJson, sb.ToString());
        var s = new BookmarkStore(p, _ => { });
        Assert.AreEqual(4096, s.Shown.Count);
        Assert.AreEqual("b0", s.Shown[0].Name);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CorruptFileIsBackedUp()
    {
        AppPaths p = Paths();
        Directory.CreateDirectory(p.Root);
        File.WriteAllText(p.BookmarksJson, "{bad");
        var s = new BookmarkStore(p, _ => { });
        Assert.AreEqual(0, s.Shown.Count);
        Assert.AreEqual(1, Directory.GetFiles(p.Root, "bookmarks.json.corrupt-*").Length);
        s.Add(new Bookmark("x", 1e6, null, null, ""));
        Assert.AreEqual(1, new BookmarkStore(p, _ => { }).Shown.Count);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void BadItemsAreSkippedGoodOnesKept()
    {
        AppPaths p = Paths();
        Directory.CreateDirectory(p.Root);
        File.WriteAllText(p.BookmarksJson,
            "{\"version\":1,\"lists\":[{\"name\":\"L\",\"bookmarks\":[{\"name\":\"ok\",\"frequency\":7000000},{\"name\":\"neg\",\"frequency\":-5},{\"name\":1,\"frequency\":\"x\"},5,{\"name\":\"huge\",\"frequency\":1e999}]},\"junk\"]}");
        var s = new BookmarkStore(p, _ => { });
        Assert.AreEqual("ok", s.Shown.Single().Name);
        Assert.AreEqual(0, Directory.GetFiles(p.Root, "bookmarks.json.corrupt-*").Length);
    }
}
