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
        s.Flush();
        var again = new BookmarkStore(p, _ => { });
        Bookmark b = again.Shown.Single();
        Assert.AreEqual(100.1e6, b.FrequencyHz);
        Assert.AreEqual("WFM", b.Mode);
        Assert.AreEqual("General", b.List);
        again.Remove(b);
        again.Flush();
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
        s.Flush();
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

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void LockedFileAtLoadIsNeverOverwritten()
    {
        AppPaths p = Paths();
        Directory.CreateDirectory(p.Root);
        const string original = "{\"version\":1,\"lists\":[{\"name\":\"L\",\"shown\":true,\"bookmarks\":[{\"name\":\"keep\",\"frequency\":7000000}]}]}";
        File.WriteAllText(p.BookmarksJson, original);
        BookmarkStore s;
        int failures = 0;
        using (new FileStream(p.BookmarksJson, FileMode.Open, FileAccess.ReadWrite, FileShare.None))
        {
            s = new BookmarkStore(p, _ => { });
            s.SaveFailed += _ => Interlocked.Increment(ref failures);
            s.Add(new Bookmark("new", 14e6, null, null, "L"));
            s.Flush();
            Assert.IsTrue(s.Shown.Any(b => b.Name == "new"), "the UI keeps what the user just added while the file is locked");
        }

        Assert.AreEqual(original, File.ReadAllText(p.BookmarksJson));
        Assert.IsTrue(failures >= 1);
        s.Add(new Bookmark("later", 21e6, null, null, "L"));
        s.Flush();
        var again = new BookmarkStore(p, _ => { });
        CollectionAssert.AreEquivalent((string[])["keep", "new", "later"], again.Shown.Select(b => b.Name).ToArray());
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void LoneSurrogateInFileKeepsGoodEntries()
    {
        AppPaths p = Paths();
        Directory.CreateDirectory(p.Root);
        File.WriteAllText(p.BookmarksJson,
            "{\"version\":1,\"lists\":[{\"name\":\"L\",\"bookmarks\":[{\"name\":\"bad\\ud800\",\"frequency\":1000000},{\"name\":\"ok\",\"frequency\":2000000}]}]}");
        var s = new BookmarkStore(p, _ => { });
        Assert.AreEqual(0, Directory.GetFiles(p.Root, "bookmarks.json.corrupt-*").Length, "a bad entry is not a corrupt file");
        Assert.AreEqual("ok", s.Shown.Single().Name, "the entry with the unpaired surrogate is skipped, the good one kept");
        s.Add(new Bookmark("more", 3e6, null, null, "L"));
        s.Flush();
        CollectionAssert.AreEquivalent((string[])["ok", "more"], new BookmarkStore(p, _ => { }).Shown.Select(b => b.Name).ToArray());
        Assert.AreEqual(1, Directory.GetFiles(p.Root, "bookmarks.json.corrupt-*").Length, "one backup copy of the original, kept before the first save");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FileWithoutListsIsBackedUpBeforeTheFirstSave()
    {
        // Final review M6: a newer layout or a hand edit ("Lists") loads as empty; the first save must not wipe it unbacked.
        AppPaths p = Paths();
        Directory.CreateDirectory(p.Root);
        const string original = "{\"version\":2,\"Lists\":[{\"name\":\"L\",\"bookmarks\":[{\"name\":\"keep\",\"frequency\":7000000}]}]}";
        File.WriteAllText(p.BookmarksJson, original);
        var s = new BookmarkStore(p, _ => { });
        s.Add(new Bookmark("new", 14e6, null, null, "L"));
        s.Flush();
        string[] backups = Directory.GetFiles(p.Root, "bookmarks.json.corrupt-*");
        Assert.AreEqual(1, backups.Length, "one backup copy of the original, kept before the first save");
        Assert.AreEqual(original, File.ReadAllText(backups[0]));

        AppPaths q = Paths();
        Directory.CreateDirectory(q.Root);
        File.WriteAllText(q.BookmarksJson, "{}");
        var empty = new BookmarkStore(q, _ => { });
        empty.Add(new Bookmark("new", 14e6, null, null, "L"));
        empty.Flush();
        Assert.AreEqual(0, Directory.GetFiles(q.Root, "bookmarks.json.corrupt-*").Length, "an empty object holds nothing to keep");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void PendingCapKeepsTheNewestChanges()
    {
        AppPaths p = Paths();
        Directory.CreateDirectory(p.Root);
        File.WriteAllText(p.BookmarksJson, "{\"version\":1,\"lists\":[{\"name\":\"L\",\"bookmarks\":[{\"name\":\"keep\",\"frequency\":7000000}]}]}");
        BookmarkStore s;
        using (new FileStream(p.BookmarksJson, FileMode.Open, FileAccess.ReadWrite, FileShare.None))
        {
            s = new BookmarkStore(p, _ => { });
            for (int i = 0; i < 1100; i++)
            {
                s.Add(new Bookmark("n" + i, 1e6 + (i * 10), null, null, "L"));
            }
        }

        s.Flush();
        string[] names = new BookmarkStore(p, _ => { }).Shown.Select(b => b.Name).ToArray();
        CollectionAssert.Contains(names, "keep");
        CollectionAssert.Contains(names, "n1099", "the newest change is never dropped");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void LoneSurrogateThroughAddIsSanitised()
    {
        AppPaths p = Paths();
        var s = new BookmarkStore(p, _ => { });
        s.Add(new Bookmark("a\ud800b", 5e6, null, "x\udc00", "L\ud800"));
        s.Flush();
        Bookmark b = new BookmarkStore(p, _ => { }).Shown.Single();
        Assert.AreEqual("a\ufffdb", b.Name);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FailedSaveStillRaisesChangedAndSaveFailed()
    {
        AppPaths p = Paths();
        var s = new BookmarkStore(p, _ => { });
        s.Add(new Bookmark("first", 1e6, null, null, ""));
        s.Flush();
        int changed = 0;
        int failed = 0;
        s.Changed += () => changed++;
        s.SaveFailed += _ => Interlocked.Increment(ref failed);
        using (new FileStream(p.BookmarksJson, FileMode.Open, FileAccess.ReadWrite, FileShare.None))
        {
            s.Add(new Bookmark("second", 2e6, null, null, ""));
            s.Flush();
        }

        Assert.AreEqual(1, changed);
        Assert.IsTrue(failed >= 1);
        s.Flush();
        Assert.AreEqual(2, new BookmarkStore(p, _ => { }).Shown.Count, "the final Flush retries the failed save");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ThrowingChangedSubscriberDoesNotBreakTheStore()
    {
        var s = new BookmarkStore(Paths(), _ => { });
        s.Changed += () => throw new InvalidOperationException("boom");
        s.Add(new Bookmark("x", 1e6, null, null, ""));
        s.Flush();
        Assert.AreEqual(1, s.Shown.Count);
    }
}
