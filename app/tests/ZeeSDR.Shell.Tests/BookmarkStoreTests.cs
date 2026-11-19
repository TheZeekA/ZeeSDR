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

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CreateRenameDeleteList()
    {
        AppPaths p = Paths();
        var s = new BookmarkStore(p, _ => { });
        Assert.IsTrue(s.CreateList("Marine", "#F59E0B"));
        BookmarkList m = s.Lists.Single();
        Assert.AreEqual("Marine", m.Name);
        Assert.IsTrue(m.Shown);
        Assert.AreEqual("#F59E0B", m.Color);
        Assert.IsFalse(s.CreateList("marine", null), "names compare case-insensitively");
        s.Add(new Bookmark("Ch16", 156.8e6, null, "NFM", "Marine"));
        s.CreateList("Air", null);
        Assert.IsTrue(s.RenameList("Marine", "Boats"));
        Assert.IsNull(s.GetList("Marine"));
        BookmarkList boats = s.GetList("boats")!;
        Assert.AreEqual("Boats", boats.Name);
        Assert.AreEqual("Boats", boats.Bookmarks.Single().List, "the bookmarks move with their list");
        Assert.AreEqual("#F59E0B", boats.Color);
        Assert.IsFalse(s.RenameList("Boats", "air"), "no implicit merge");
        Assert.IsFalse(s.RenameList("Nope", "Other"));
        Assert.IsFalse(s.RenameList("Boats", "  "));
        Assert.IsTrue(s.RenameList("Boats", "BOATS"), "a change of case only is a rename");
        Assert.AreEqual(1, s.Shown.Count);
        Assert.IsTrue(s.DeleteList("boats"));
        Assert.AreEqual(0, s.Shown.Count);
        Assert.AreEqual("Air", s.Lists.Single().Name);
        Assert.IsFalse(s.DeleteList("boats"));
        s.Flush();
        Assert.AreEqual("Air", new BookmarkStore(p, _ => { }).Lists.Single().Name);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SetListShownHidesFromShown()
    {
        AppPaths p = Paths();
        var s = new BookmarkStore(p, _ => { });
        s.Add(new Bookmark("a", 1e6, null, null, "A"));
        s.Add(new Bookmark("b", 2e6, null, null, "B"));
        Assert.IsTrue(s.SetListShown("A", false));
        Assert.AreEqual("b", s.Shown.Single().Name);
        Assert.AreEqual(2, s.Lists.Sum(l => l.Bookmarks.Count));
        Assert.IsFalse(s.SetListShown("missing", false));
        s.Flush();
        var again = new BookmarkStore(p, _ => { });
        Assert.IsFalse(again.GetList("A")!.Shown);
        Assert.AreEqual("b", again.Shown.Single().Name);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void UpdateKeepsPositionAndMovesLists()
    {
        var s = new BookmarkStore(Paths(), _ => { });
        s.Add(new Bookmark("one", 1e6, null, null, "L"));
        s.Add(new Bookmark("two", 2e6, null, null, "L"));
        s.Add(new Bookmark("three", 3e6, null, null, "L"));
        Bookmark two = s.GetList("L")!.Bookmarks[1];
        Assert.IsTrue(s.Update(two, new Bookmark("deux", 2.5e6, 12500, "NFM", "L", "a note")));
        IReadOnlyList<Bookmark> l = s.GetList("L")!.Bookmarks;
        Assert.AreEqual("deux", l[1].Name);
        Assert.AreEqual(2.5e6, l[1].FrequencyHz);
        Assert.AreEqual("a note", l[1].Notes);
        Assert.AreEqual(3, l.Count);

        s.Add(new Bookmark("first", 9e6, null, null, "Other"));
        Assert.IsFalse(s.Update(l[0], new Bookmark("three", 3e6 + 0.5, null, null, "L")), "would duplicate three");
        Assert.IsFalse(s.Update(l[0], new Bookmark("one", -1, null, null, "L")), "invalid frequency");
        Assert.IsFalse(s.Update(new Bookmark("ghost", 5e6, null, null, "L"), new Bookmark("x", 5e6, null, null, "L")));
        Assert.AreEqual("one", s.GetList("L")!.Bookmarks[0].Name, "nothing changed");

        Assert.IsTrue(s.Update(l[1], l[1] with { List = "Other" }));
        Assert.AreEqual(2, s.GetList("L")!.Bookmarks.Count);
        Assert.AreEqual("deux", s.GetList("Other")!.Bookmarks[^1].Name, "moved to the end of the other list");
        Assert.AreEqual("Other", s.GetList("Other")!.Bookmarks[^1].List);

        Assert.IsTrue(s.Update(s.GetList("L")!.Bookmarks[0], new Bookmark("one", 1e6, null, null, "New list")));
        Assert.IsNotNull(s.GetList("New list"), "the target list is created");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AddListReplaceKeepsPosition()
    {
        var s = new BookmarkStore(Paths(), _ => { });
        s.Add(new Bookmark("a", 1e6, null, null, "A"));
        s.Add(new Bookmark("b1", 2e6, null, null, "B"));
        s.Add(new Bookmark("b2", 2.1e6, null, null, "B"));
        s.Add(new Bookmark("c", 3e6, null, null, "C"));
        int added = s.AddList(new BookmarkList("b", false, [new Bookmark("new b", 4e6, null, "WFM", "ignored")], "#22D3EE"), true);
        Assert.AreEqual(1, added);
        CollectionAssert.AreEqual((string[])["A", "B", "C"], s.Lists.Select(l => l.Name).ToArray());
        BookmarkList b = s.GetList("B")!;
        Assert.AreEqual("new b", b.Bookmarks.Single().Name);
        Assert.AreEqual("B", b.Bookmarks.Single().List);
        Assert.AreEqual("#22D3EE", b.Color);
        Assert.IsFalse(b.Shown);

        Assert.AreEqual(2, s.AddList(new BookmarkList("D", true, [new Bookmark("d1", 5e6, null, null, "D"), new Bookmark("d2", 6e6, null, null, "D")], "#22C55E"), false));
        CollectionAssert.AreEqual((string[])["A", "B", "C", "D"], s.Lists.Select(l => l.Name).ToArray());
        Assert.AreEqual("#22C55E", s.GetList("D")!.Color);
        Assert.AreEqual(0, s.AddList(new BookmarkList("D", true, [new Bookmark("d1", 5e6, null, null, "D")]), false), "merge drops duplicates");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void Version2RoundTrips()
    {
        AppPaths p = Paths();
        var s = new BookmarkStore(p, _ => { });
        s.CreateList("Marine", "#F59E0B");
        s.Add(new Bookmark("Ch16", 156.8e6, 12500, "NFM", "Marine", "Distress and calling"));
        s.Add(new Bookmark("Long", 156.85e6, null, null, "Marine", new string('n', 600)));
        s.Flush();
        StringAssert.Contains(File.ReadAllText(p.BookmarksJson), "\"version\": 2");
        var again = new BookmarkStore(p, _ => { });
        BookmarkList m = again.GetList("Marine")!;
        Assert.AreEqual("#F59E0B", m.Color);
        Assert.AreEqual("Distress and calling", m.Bookmarks[0].Notes);
        Assert.AreEqual(500, m.Bookmarks[1].Notes!.Length, "notes are clipped to 500 characters");
        Assert.AreEqual(0, Directory.GetFiles(p.Root, "bookmarks.json.corrupt-*").Length);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void Version1StillLoads()
    {
        AppPaths p = Paths();
        Directory.CreateDirectory(p.Root);
        // As written by 1c/1d.
        File.WriteAllText(p.BookmarksJson,
            "{\n  \"version\": 1,\n  \"lists\": [\n    {\n      \"name\": \"General\",\n      \"shown\": true,\n      \"bookmarks\": [\n        {\n          \"name\": \"100.3 MHz WFM\",\n          \"frequency\": 100300000,\n          \"bandwidth\": 150000,\n          \"mode\": \"WFM\"\n        }\n      ]\n    }\n  ]\n}");
        var s = new BookmarkStore(p, _ => { });
        BookmarkList g = s.Lists.Single();
        Assert.IsNull(g.Color);
        Bookmark b = g.Bookmarks.Single();
        Assert.AreEqual(100.3e6, b.FrequencyHz);
        Assert.AreEqual(150000.0, b.BandwidthHz);
        Assert.IsNull(b.Notes);
        s.Add(new Bookmark("x", 1e6, null, null, ""));
        s.Flush();
        Assert.AreEqual(0, Directory.GetFiles(p.Root, "bookmarks.json.corrupt-*").Length, "a v1 file needs no backup");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NewerVersionBacksUpBeforeSave()
    {
        AppPaths p = Paths();
        Directory.CreateDirectory(p.Root);
        const string original = "{\"version\":3,\"lists\":[{\"name\":\"L\",\"shown\":true,\"icon\":\"star\",\"bookmarks\":[{\"name\":\"keep\",\"frequency\":7000000,\"rating\":5}]}]}";
        File.WriteAllText(p.BookmarksJson, original);
        var s = new BookmarkStore(p, _ => { });
        Assert.AreEqual("keep", s.Shown.Single().Name, "what it understands is read");
        s.Add(new Bookmark("new", 14e6, null, null, "L"));
        s.Flush();
        string[] backups = Directory.GetFiles(p.Root, "bookmarks.json.corrupt-*");
        Assert.AreEqual(1, backups.Length, "a newer file is copied aside before the first save");
        Assert.AreEqual(original, File.ReadAllText(backups[0]));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void StringVersionCountsAsNewer()
    {
        AppPaths p = Paths();
        Directory.CreateDirectory(p.Root);
        const string original = "{\"version\":\"3.0\",\"lists\":[{\"name\":\"L\",\"bookmarks\":[{\"name\":\"keep\",\"frequency\":7000000}]}]}";
        File.WriteAllText(p.BookmarksJson, original);
        var s = new BookmarkStore(p, _ => { });
        Assert.AreEqual("keep", s.Shown.Single().Name);
        s.Add(new Bookmark("new", 14e6, null, null, "L"));
        s.Flush();
        Assert.AreEqual(original, File.ReadAllText(Directory.GetFiles(p.Root, "bookmarks.json.corrupt-*").Single()), "copied aside before the first save");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AddingManyToOneListIsFastAndStillDeDuplicates()
    {
        var s = new BookmarkStore(Paths(), _ => { });
        var items = new Bookmark[16384];
        for (int i = 0; i < items.Length; i++)
        {
            items[i] = new Bookmark("b" + i, 1e6 + (i * 0.5), null, null, "Big"); // neighbours within 1 Hz, different names
        }

        var sw = System.Diagnostics.Stopwatch.StartNew();
        Assert.AreEqual(16384, s.AddList(new BookmarkList("Big", true, items), false));
        sw.Stop();
        Assert.IsLessThan(2000, sw.ElapsedMilliseconds, $"16 384 adds took {sw.ElapsedMilliseconds} ms");
        Assert.AreEqual(0, s.AddList(new BookmarkList("Big", true, [new Bookmark("B5", 1e6 + 2.5 + 0.9, null, null, "Big")]), false),
            "same name (any case) within 1 Hz of b5 is a duplicate");
        Bookmark b10 = s.GetList("Big")!.Bookmarks[10];
        Assert.IsTrue(s.Update(b10, b10 with { Notes = "n" }), "an update in place doesn't collide with itself");
        Assert.IsFalse(s.Update(b10, b10 with { Name = "b11", FrequencyHz = 1e6 + 5.5 }), "but does with another");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void InvalidColourRefused()
    {
        var s = new BookmarkStore(Paths(), _ => { });
        Assert.IsFalse(s.CreateList("Bad", "red"));
        Assert.AreEqual(0, s.Lists.Count);
        s.CreateList("A", "#123456");
        Assert.IsFalse(s.SetListColor("A", "red"));
        Assert.IsFalse(s.SetListColor("A", "#12345"));
        Assert.AreEqual("#123456", s.GetList("A")!.Color);
        Assert.IsTrue(s.SetListColor("A", null));
        Assert.IsNull(s.GetList("A")!.Color);
        Assert.IsFalse(s.SetListColor("missing", "#000000"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ChangedRaisedOncePerEffectiveChange()
    {
        var s = new BookmarkStore(Paths(), _ => { });
        s.Add(new Bookmark("a", 1e6, null, null, "A"));
        int changed = 0;
        s.Changed += () => changed++;
        Assert.IsFalse(s.SetListShown("A", true), "already shown");
        Assert.IsFalse(s.SetListColor("A", null), "already no colour");
        Assert.AreEqual(0, changed);
        Assert.IsTrue(s.SetListShown("A", false));
        Assert.AreEqual(1, changed);
        Assert.IsTrue(s.SetListColor("A", "#FFFFFF"));
        Assert.AreEqual(2, changed);
        Assert.IsFalse(s.RenameList("A", "A"), "same name");
        Bookmark a = s.GetList("A")!.Bookmarks[0];
        Assert.IsFalse(s.Update(a, a), "no change");
        Assert.AreEqual(2, changed);
        Assert.IsTrue(s.DeleteList("A"));
        Assert.AreEqual(3, changed);
    }
}
