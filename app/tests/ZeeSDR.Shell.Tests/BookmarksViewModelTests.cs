// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Shell.Waterfall;
using static ZeeSDR.Shell.Tests.MainViewModelTests;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class BookmarksViewModelTests
{
    private static string[] A(params string[] items) => items;

    public TestContext TestContext { get; set; } = null!;

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void TuneSetsModeAndBandwidth()
    {
        using var rig = new MainRig(TestContext);
        rig.Init();
        rig.Engine.ClearCalls();
        BookmarksViewModel b = rig.Main.Bookmarks;

        rig.Complete(b.TuneCommand.ExecuteAsync(new Bookmark("Repeater", 145_500_000, 12_500, "NFM", "General")));

        CollectionAssert.AreEqual(
            A("TuneVfoAsync(Radio, 145500000)", "SetValueAsync(Radio, mode, \"NFM\")", "SetValueAsync(Radio, bandwidth, 12500)"),
            rig.CallsOf("TuneVfoAsync", "SetValueAsync", "SetValueCoalesced"));

        rig.Engine.ClearCalls();
        rig.Complete(b.TuneCommand.ExecuteAsync(new Bookmark("Plain", 100_000_000, null, null, "General")));
        CollectionAssert.AreEqual(A("TuneVfoAsync(Radio, 100000000)"), rig.CallsOf("TuneVfoAsync", "SetValueAsync", "SetValueCoalesced"));

        // A failed tune sets nothing else.
        rig.Engine.ClearCalls();
        rig.Engine.FailNext("TuneVfoAsync", EngineStatus.Rejected, "outside");
        rig.Complete(b.TuneCommand.ExecuteAsync(new Bookmark("Far", 1e9, 12_500, "NFM", "General")));
        CollectionAssert.AreEqual(A("TuneVfoAsync(Radio, 1000000000)"), rig.CallsOf("TuneVfoAsync", "SetValueAsync", "SetValueCoalesced"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AddCurrentPersists()
    {
        using var rig = new MainRig(TestContext);
        rig.Init();
        BookmarksViewModel b = rig.Main.Bookmarks;
        Assert.IsEmpty(b.Items);

        b.AddCurrentCommand.Execute(null);

        Bookmark added = b.Items.Single();
        Assert.AreEqual("100 MHz WFM", added.Name);
        Assert.AreEqual(100_000_000d, added.FrequencyHz);
        Assert.AreEqual(200_000d, added.BandwidthHz);
        Assert.AreEqual("WFM", added.Mode);
        rig.Time.Advance(MainViewModel.BookmarkPushInterval); // at most 4 payloads per second (ruling B3)
        rig.Ui.RunAll();
        Assert.AreEqual(1, rig.Waterfall.BookmarkSets[^1].Count, "the waterfall shows it");

        rig.Bookmarks.Flush();
        var reopened = new BookmarkStore(rig.Paths, _ => { });
        Assert.AreEqual("100 MHz WFM", reopened.Shown.Single().Name, "it is on disk");

        b.RemoveCommand.Execute(added);
        Assert.IsEmpty(b.Items);
        rig.Time.Advance(MainViewModel.BookmarkPushInterval);
        rig.Ui.RunAll();
        Assert.IsEmpty(rig.Waterfall.BookmarkSets[^1]);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ItemsAreTheShownLists()
    {
        using var rig = new MainRig(TestContext);
        rig.Bookmarks.MergeImported([
            new BookmarkList("Shown", true, [new Bookmark("A", 1e6, null, null, "Shown")]),
            new BookmarkList("Hidden", false, [new Bookmark("B", 2e6, null, null, "Hidden")]),
        ]);
        var b = new BookmarksViewModel(rig.Bookmarks, null);

        CollectionAssert.AreEqual(A("A"), b.Items.Select(x => x.Name).ToArray());
        b.TuneCommand.Execute(new Bookmark("A", 1e6, null, null, "Shown")); // no owner: nothing to tune, and no throw
        b.AddCurrentCommand.Execute(null);
        Assert.HasCount(1, b.Items, "nothing to add without an owner");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AllHoldsEveryListForTheSidePanel()
    {
        using var rig = new MainRig(TestContext);
        rig.Bookmarks.MergeImported([
            new BookmarkList("Shown", true, [new Bookmark("A", 1e6, null, null, "Shown")]),
            new BookmarkList("Hidden", false, [new Bookmark("B", 2e6, null, null, "Hidden"), new Bookmark("C", 3e6, null, null, "Hidden")]),
        ]);
        using var b = new BookmarksViewModel(rig.Bookmarks, null);

        CollectionAssert.AreEqual(A("A", "B", "C"), b.All.Select(x => x.Name).ToArray(), "a list hidden on the waterfall is still in the side panel");
        CollectionAssert.AreEqual(A("A"), b.Items.Select(x => x.Name).ToArray(), "Items stays the shown lists");

        b.RemoveCommand.Execute(b.All[1]);
        CollectionAssert.AreEqual(A("A", "C"), b.All.Select(x => x.Name).ToArray(), "removing from a hidden list updates the panel");
        rig.Bookmarks.Add(new Bookmark("D", 4e6, null, null, "General"));
        CollectionAssert.AreEqual(A("A", "C", "D"), b.All.Select(x => x.Name).ToArray());
    }
}
