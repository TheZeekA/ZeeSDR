// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Bookmarks;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Shell.Waterfall;
using ZeeSDR.Tests.Shared;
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

    private static string ListsDir() => Path.Combine(AppContext.BaseDirectory, "Fixtures", "lists");

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FilterBySelectedListAndSearch()
    {
        using var rig = new MainRig(TestContext);
        rig.Bookmarks.MergeImported([
            new BookmarkList("FM", true, [new Bookmark("Hauraki", 99e6, null, "WFM", "FM"), new Bookmark("The Rock", 90.2e6, null, "WFM", "FM")]),
            new BookmarkList("Marine", false, [new Bookmark("Ch16", 156.8e6, null, "NFM", "Marine")]),
        ]);
        using var b = new BookmarksViewModel(rig.Bookmarks, null);
        CollectionAssert.AreEqual(A("Hauraki", "The Rock", "Ch16"), b.Rows.Select(x => x.Name).ToArray(), "all lists, hidden ones too");
        CollectionAssert.AreEqual(A("FM", "Marine"), b.Lists.Select(l => l.Name).ToArray());
        Assert.AreEqual(new BookmarkListItem("Marine", false, null, 1), b.Lists[1]);

        b.SelectedList = "Marine";
        CollectionAssert.AreEqual(A("Ch16"), b.Rows.Select(x => x.Name).ToArray());
        b.SelectedList = null;
        b.SearchText = "rock";
        CollectionAssert.AreEqual(A("The Rock"), b.Rows.Select(x => x.Name).ToArray(), "by name, any case");
        b.SearchText = "156.8";
        CollectionAssert.AreEqual(A("Ch16"), b.Rows.Select(x => x.Name).ToArray(), "by frequency text");
        b.SelectedList = "FM";
        Assert.IsEmpty(b.Rows, "both filters apply");
        b.SearchText = "";
        Assert.HasCount(2, b.Rows);

        rig.Bookmarks.DeleteList("FM");
        Assert.IsNull(b.SelectedList, "a deleted list falls back to all lists");
        Assert.HasCount(1, b.Rows);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ToggleShownFlipsTheList()
    {
        using var rig = new MainRig(TestContext);
        rig.Bookmarks.Add(new Bookmark("A", 1e6, null, null, "L"));
        using var b = new BookmarksViewModel(rig.Bookmarks, null);
        b.ToggleShownCommand.Execute("L");
        Assert.IsFalse(rig.Bookmarks.GetList("L")!.Shown);
        Assert.IsFalse(b.Lists.Single().Shown);
        b.ToggleShownCommand.Execute("L");
        Assert.IsTrue(rig.Bookmarks.GetList("L")!.Shown);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void AddCurrentUsesRdsName()
    {
        using var rig = new MainRig(TestContext);
        rig.Init();
        rig.Start();
        Assert.IsTrue(rig.Complete(rig.Engine.SetValueAsync("Radio", "rds", "true")).Ok);
        rig.Engine.Emit(new Engine.EngineEvent(Engine.EngineEventType.Telemetry, "Radio", "{\"owner\":\"Radio\",\"key\":\"rdsPS\",\"value\":\"HAURAKI\"}"));
        Assert.AreEqual(Bookmarks.StationSource.Rds, rig.Main.StationLabelSource);
        BookmarksViewModel b = rig.Main.Bookmarks;
        rig.Bookmarks.CreateList("FM stations", null);
        b.SelectedList = "FM stations";
        b.AddCurrentCommand.Execute(null);
        Bookmark added = rig.Bookmarks.GetList("FM stations")!.Bookmarks.Single();
        Assert.AreEqual("HAURAKI", added.Name);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void AddCurrentUsesFrequencyWithoutRds()
    {
        using var rig = new MainRig(TestContext);
        rig.Init();
        rig.Main.Bookmarks.AddCurrentCommand.Execute(null);
        Assert.AreEqual("100 MHz WFM", rig.Bookmarks.GetList("General")!.Bookmarks.Single().Name, "no list chosen: General");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ImportSummaryCountsAndSkips()
    {
        using var rig = new MainRig(TestContext);
        rig.Init();
        BookmarksViewModel b = rig.Main.Bookmarks;
        string dir = TestPaths.NewTempDir("imp");
        string path = Path.Combine(dir, "mixed.csv");
        File.WriteAllText(path, "name,frequency_mhz,list\nA,100,One\nB,101,One\nC,102,Two\nbad,x,Two\nworse,,Two\n");

        ImportSummary s = rig.Complete(b.ImportFileAsync(path));

        Assert.IsTrue(s.Ok, s.Text);
        Assert.AreEqual("Added 3 bookmarks to 2 lists. 2 rows were skipped.", s.Text);
        Assert.HasCount(2, rig.Bookmarks.GetList("One")!.Bookmarks);
        Assert.HasCount(1, rig.Bookmarks.GetList("Two")!.Bookmarks);

        ImportSummary again = rig.Complete(b.ImportFileAsync(path));
        Assert.IsTrue(again.Ok);
        StringAssert.Contains(again.Text, "Nothing new");

        File.WriteAllText(path, "name,frequency_mhz\nOnly,103\n");
        Assert.AreEqual("Added 1 bookmark to 1 list.", rig.Complete(b.ImportFileAsync(path)).Text);
        Assert.IsNotNull(rig.Bookmarks.GetList("mixed"), "no list column: named after the file");

        File.WriteAllText(path, "name,frequency_mhz,list\nC1,104,Three\nC2,105,Three\nbad,x,Three\n");
        ImportSummary one = rig.Complete(b.ImportFileAsync(path));
        Assert.AreEqual("Added 2 bookmarks to 1 list. 1 row was skipped.", one.Text);
        Assert.AreEqual(2, one.Added);
        Assert.AreEqual(1, one.Skipped);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ImportRefusedFileShowsReason()
    {
        using var rig = new MainRig(TestContext);
        rig.Init();
        string path = Path.Combine(TestPaths.NewTempDir("imp"), "utf16.csv");
        File.WriteAllBytes(path, [.. System.Text.Encoding.Unicode.GetPreamble(), .. System.Text.Encoding.Unicode.GetBytes("name,frequency_mhz\r\nA,100\r\n")]);
        ImportSummary s = rig.Complete(rig.Main.Bookmarks.ImportFileAsync(path));
        Assert.IsFalse(s.Ok);
        StringAssert.Contains(s.Text, "UTF-8");
        Assert.IsEmpty(rig.Bookmarks.Lists);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ExportOneListOrAll()
    {
        using var rig = new MainRig(TestContext);
        rig.Init();
        rig.Bookmarks.MergeImported([
            new BookmarkList("FM", true, [new Bookmark("=Hauraki", 99e6, 150e3, "WFM", "FM")]),
            new BookmarkList("Marine", false, [new Bookmark("Ch16", 156.8e6, 12500, "NFM", "Marine", "Distress")]),
        ]);
        BookmarksViewModel b = rig.Main.Bookmarks;
        string dir = TestPaths.NewTempDir("exp");

        string sdrpp = Path.Combine(dir, "fm.json");
        ExportResult one = rig.Complete(b.ExportFileAsync(sdrpp, BookmarkFileFormat.SdrppFrequencyManager, "FM"));
        Assert.IsTrue(one.Ok, one.Text);
        BookmarkImport back = BookmarkFiles.Read(sdrpp, "x");
        Assert.AreEqual("FM", back.Lists.Single().Name);
        Assert.AreEqual("=Hauraki", back.Lists[0].Bookmarks.Single().Name);

        string csv = Path.Combine(dir, "all.csv");
        ExportResult all = rig.Complete(b.ExportFileAsync(csv, BookmarkFileFormat.Csv, null));
        Assert.IsTrue(all.Ok, all.Text);
        byte[] bytes = File.ReadAllBytes(csv);
        CollectionAssert.AreEqual(new byte[] { 0xEF, 0xBB, 0xBF }, bytes.Take(3).ToArray(), "UTF-8 with a BOM");
        BookmarkImport csvBack = BookmarkFiles.Read(csv, "x");
        CollectionAssert.AreEqual(A("FM", "Marine"), csvBack.Lists.Select(l => l.Name).ToArray());
        Assert.AreEqual("Distress", csvBack.Lists[1].Bookmarks[0].Notes);

        ExportResult bad = rig.Complete(b.ExportFileAsync(Path.Combine(dir, "missing-folder", "x.csv"), BookmarkFileFormat.Csv, null));
        Assert.IsFalse(bad.Ok);
        Assert.IsFalse(string.IsNullOrWhiteSpace(bad.Text));
        Assert.IsEmpty(Directory.GetFiles(dir, "*.zeesdr-tmp"), "no temp file is left behind");

        string gone = Path.Combine(dir, "gone.csv");
        ExportResult deleted = rig.Complete(b.ExportFileAsync(gone, BookmarkFileFormat.Csv, "No such list"));
        Assert.IsFalse(deleted.Ok, "a deleted list is an error, not an empty file");
        Assert.IsFalse(File.Exists(gone));
        rig.Bookmarks.CreateList("Empty", null);
        Assert.IsFalse(rig.Complete(b.ExportFileAsync(gone, BookmarkFileFormat.Csv, "Empty")).Ok);
        Assert.IsFalse(File.Exists(gone));

        // Over an existing file: replaced whole.
        File.WriteAllText(csv, "old");
        Assert.IsTrue(rig.Complete(b.ExportFileAsync(csv, BookmarkFileFormat.Csv, null)).Ok);
        StringAssert.Contains(File.ReadAllText(csv), "Hauraki");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void StarterOfferOnlyWhenEmptyAndNotDismissed()
    {
        using var rig = new MainRig(TestContext);
        using var b = new BookmarksViewModel(rig.Bookmarks, null, rig.Store);
        Assert.IsFalse(b.ShowStarterOffer, "no starter lists loaded yet");
        b.StarterLists = StarterRig();
        Assert.IsTrue(b.ShowStarterOffer);
        Assert.HasCount(2, b.StarterOffer);

        rig.Bookmarks.Add(new Bookmark("x", 1e6, null, null, ""));
        Assert.IsFalse(b.ShowStarterOffer, "not empty");
        rig.Bookmarks.DeleteList("General");
        Assert.IsTrue(b.ShowStarterOffer);

        b.DismissStarterOfferCommand.Execute(null);
        Assert.IsFalse(b.ShowStarterOffer);
        Assert.IsTrue(rig.Store.Current.StarterListsOffered);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AddStarterCopiesListAndHidesOffer()
    {
        using var rig = new MainRig(TestContext);
        using var b = new BookmarksViewModel(rig.Bookmarks, null, rig.Store) { StarterLists = StarterRig() };
        StarterList s = b.StarterOffer[0];
        b.AddStarterCommand.Execute(s);
        BookmarkList copied = rig.Bookmarks.GetList(s.List.Name)!;
        Assert.HasCount(s.List.Bookmarks.Count, copied.Bookmarks);
        Assert.AreEqual(s.List.Color, copied.Color);
        Assert.IsFalse(b.ShowStarterOffer);
        Assert.IsTrue(rig.Store.Current.StarterListsOffered);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void LoadingChangesNothing()
    {
        using var rig = new MainRig(TestContext);
        int changed = 0;
        rig.Bookmarks.Changed += () => changed++;
        using var b = new BookmarksViewModel(rig.Bookmarks, null, rig.Store) { StarterLists = StarterRig(), Region = "NZ" };
        b.SelectedList = null;
        b.SearchText = "x";
        _ = b.ShowStarterOffer;
        _ = b.StarterOffer;
        Assert.AreEqual(0, changed);
        Assert.IsFalse(File.Exists(rig.Paths.BookmarksJson), "nothing written");
        Assert.IsFalse(rig.Store.Current.StarterListsOffered);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EditRaisesEditorThatUpdatesTheStore()
    {
        using var rig = new MainRig(TestContext);
        var original = new Bookmark("Old", 100e6, null, "WFM", "FM");
        rig.Bookmarks.Add(original);
        rig.Bookmarks.Add(new Bookmark("Other", 101e6, null, "WFM", "FM"));
        using var b = new BookmarksViewModel(rig.Bookmarks, null);
        BookmarkEditorViewModel? editor = null;
        b.EditRequested += e => editor = e;
        b.EditCommand.Execute(original);
        Assert.IsNotNull(editor);
        Assert.AreEqual("Old", editor.Name);
        CollectionAssert.Contains(editor.ListNames.ToArray(), "FM");
        editor.Name = "Other";
        editor.FrequencyText = "101";
        Assert.IsNull(editor.Save(), "a duplicate is refused by the store");
        Assert.IsFalse(string.IsNullOrEmpty(editor.Error));
        editor.Name = "New";
        Bookmark? saved = editor.Save();
        Assert.IsNotNull(saved);
        Assert.AreEqual("New", rig.Bookmarks.GetList("FM")!.Bookmarks[0].Name, "updated in place");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RequestsReachTheView()
    {
        using var rig = new MainRig(TestContext);
        using var b = new BookmarksViewModel(rig.Bookmarks, null);
        var seen = new List<string>();
        b.ImportRequested += () => seen.Add("import");
        b.ExportRequested += () => seen.Add("export");
        b.StarterListsRequested += () => seen.Add("starter");
        b.ManageListsRequested += () => seen.Add("manage");
        b.RequestImport();
        b.RequestExport();
        b.RequestStarterLists();
        b.RequestManageLists();
        CollectionAssert.AreEqual(A("import", "export", "starter", "manage"), seen);
    }

    internal static StarterListCatalog StarterRig() => new(
    [
        new StarterList("marine-vhf", "Marine VHF channels", "Ship channels", [], new BookmarkList("Marine VHF", true,
            [new Bookmark("Ch 16", 156.8e6, 12500, "NFM", "Marine VHF")], "#F59E0B")),
        new StarterList("uhf-cb-nz-au", "UHF CB (NZ and Australia)", "80 channels", ["NZ", "AU"], new BookmarkList("UHF CB", true,
            [new Bookmark("Ch 1", 476.425e6, 12500, "NFM", "UHF CB")], "#22C55E")),
    ]);
}

[TestClass]
public class BookmarkEditorViewModelTests
{
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ValidatesAndSaves()
    {
        var e = new BookmarkEditorViewModel(null, ["FM", "Marine"], "FM") { Name = "Hauraki", FrequencyText = "99.0" };
        Assert.IsTrue(e.CanSave);
        Assert.IsNull(e.Error);

        e.FrequencyText = "ninety";
        Assert.IsFalse(e.CanSave);
        StringAssert.Contains(e.Error, "frequency");
        Assert.IsNull(e.Save());

        e.FrequencyText = "99M";
        e.Name = "  ";
        Assert.IsFalse(e.CanSave);
        StringAssert.Contains(e.Error, "name");

        e.Name = "Hauraki";
        e.BandwidthText = "wide";
        Assert.IsFalse(e.CanSave);
        e.BandwidthText = "150k";
        e.Mode = "WFM";
        e.Notes = "Rock";
        e.List = "My new list";
        Bookmark saved = e.Save()!;
        Assert.AreEqual(new Bookmark("Hauraki", 99e6, 150e3, "WFM", "My new list", "Rock"), saved);

        e.Mode = "";
        e.BandwidthText = "";
        e.List = " ";
        Bookmark keep = e.Save()!;
        Assert.IsNull(keep.Mode, "empty: keep the radio's mode");
        Assert.IsNull(keep.BandwidthHz);
        Assert.AreEqual("FM", keep.List, "no list: the default");
        CollectionAssert.Contains(e.ModeChoices.ToArray(), "NFM");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void DuplicateShowsError()
    {
        var e = new BookmarkEditorViewModel(new Bookmark("A", 1e6, null, null, "L"), ["L"], "L", (_, _) => false) { Name = "B" };
        Assert.IsNull(e.Save());
        StringAssert.Contains(e.Error, "already");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EditingNotesKeepsTheExactFrequency()
    {
        var pmr = new Bookmark("PMR 1", 446_006_250, 12_500, "NFM", "PMR");
        var e = new BookmarkEditorViewModel(pmr, ["PMR"], "PMR") { Notes = "Busy at weekends" };
        Bookmark saved = e.Save()!;
        Assert.AreEqual(446_006_250d, saved.FrequencyHz, "the box shows 446.006 MHz, but the frequency is unchanged");
        Assert.AreEqual(12_500d, saved.BandwidthHz);
        Assert.AreEqual("Busy at weekends", saved.Notes);

        e.FrequencyText = "446.1";
        Assert.AreEqual(446_100_000d, e.Save()!.FrequencyHz, "a typed frequency is taken as typed");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NewFromTemplateKeepsTheExactFrequency()
    {
        var e = new BookmarkEditorViewModel(null, ["L"], "L", template: new Bookmark("476.4375 MHz NFM", 476_437_500, null, "NFM", "L"));
        Assert.AreEqual(476_437_500d, e.Save()!.FrequencyHz, "UHF CB channel 41 is not rounded to 476.438 MHz");
    }
}

[TestClass]
public class BookmarkListsViewModelTests
{
    public TestContext TestContext { get; set; } = null!;

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void DeleteConfirmationNamesCount()
    {
        using var rig = new MainRig(TestContext);
        rig.Bookmarks.Add(new Bookmark("a", 1e6, null, null, "Marine"));
        rig.Bookmarks.Add(new Bookmark("b", 2e6, null, null, "Marine"));
        using var v = new BookmarkListsViewModel(rig.Bookmarks);
        Assert.AreEqual("Delete the list ‘Marine’ and its 2 bookmarks?", v.DeleteConfirmation("Marine"));
        Assert.IsTrue(v.Delete("Marine"));
        Assert.IsEmpty(v.Lists);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RenameColourAndShow()
    {
        using var rig = new MainRig(TestContext);
        rig.Bookmarks.Add(new Bookmark("a", 1e6, null, null, "A"));
        rig.Bookmarks.Add(new Bookmark("b", 1e6, null, null, "B"));
        using var v = new BookmarkListsViewModel(rig.Bookmarks);
        Assert.IsFalse(v.Rename("A", "b"));
        StringAssert.Contains(v.Error, "already");
        Assert.IsTrue(v.Rename("A", "Boats"));
        Assert.IsNull(v.Error);
        CollectionAssert.AreEqual((string[])["#22D3EE", "#8B5CF6", "#F472B6", "#F59E0B", "#22C55E", "#FFFFFF"], BookmarkListsViewModel.Colors.ToArray());
        Assert.IsTrue(v.SetColor("Boats", "#F59E0B"));
        Assert.AreEqual("#F59E0B", v.Lists.First(l => l.Name == "Boats").Color);
        Assert.IsTrue(v.SetShown("Boats", false));
        Assert.IsFalse(v.Lists.First(l => l.Name == "Boats").Shown);
    }
}

[TestClass]
public class StarterListCatalogTests
{
    private const string Schema = "\"schema\":\"zeesdr-bookmarks/1\"";

    private static string List(string name, string regions, string title = "") =>
        "{" + Schema + ",\"lists\":[{\"name\":\"" + name + "\",\"description\":\"d " + title + "\",\"regions\":[" + regions + "],\"color\":\"#F59E0B\",\"bookmarks\":[{\"name\":\"x\",\"frequency\":1e8,\"bandwidth\":12500,\"mode\":\"NFM\"}]}]}";

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RegionFirst()
    {
        string dir = TestPaths.NewTempDir("starter");
        File.WriteAllText(Path.Combine(dir, "marine-vhf.json"), List("Marine VHF channels", ""));
        File.WriteAllText(Path.Combine(dir, "uhf-cb-nz-au.json"), List("UHF CB (NZ and Australia)", "\"NZ\",\"AU\""));
        File.WriteAllText(Path.Combine(dir, "frs.json"), List("FRS/GMRS walkie-talkies", "\"US\""));
        File.WriteAllText(Path.Combine(dir, "aviation.json"), List("Aviation emergency", ""));
        var logs = new List<string>();
        StarterListCatalog c = StarterListCatalog.LoadAsync(dir, logs.Add).GetAwaiter().GetResult();
        CollectionAssert.AreEqual((string[])["uhf-cb-nz-au", "aviation", "frs", "marine-vhf"], c.For("NZ").Select(s => s.Id).ToArray());
        CollectionAssert.AreEqual((string[])["frs", "aviation", "marine-vhf", "uhf-cb-nz-au"], c.For("us").Select(s => s.Id).ToArray());
        StarterList uhf = c.For("NZ")[0];
        Assert.AreEqual("UHF CB (NZ and Australia)", uhf.Title);
        Assert.AreEqual("d", uhf.Description, "trimmed");
        CollectionAssert.AreEqual((string[])["NZ", "AU"], uhf.Regions.ToArray());
        Assert.AreEqual("#F59E0B", uhf.List.Color);
        Assert.IsEmpty(logs, string.Join("\n", logs));
    }

    /// <summary>A link is skipped with a log line (a stand-in attribute reader, so the test runs without the symlink privilege).</summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SkipsAReparsePoint()
    {
        string dir = TestPaths.NewTempDir("starter");
        File.WriteAllText(Path.Combine(dir, "good.json"), List("Good", ""));
        File.WriteAllText(Path.Combine(dir, "link.json"), List("Link", ""));
        var logs = new List<string>();
        StarterListCatalog c = StarterListCatalog.Load(dir, logs.Add,
            p => Path.GetFileName(p) == "link.json" ? FileAttributes.ReparsePoint | FileAttributes.Archive : FileAttributes.Archive);
        CollectionAssert.AreEqual((string[])["good"], c.For("NZ").Select(s => s.Id).ToArray());
        Assert.IsTrue(logs.Any(l => l.Contains("link.json", StringComparison.Ordinal)), string.Join("\n", logs));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ReadsAtMost32Files()
    {
        string dir = TestPaths.NewTempDir("starter");
        for (int i = 0; i < 40; i++)
        {
            File.WriteAllText(Path.Combine(dir, $"l{i:00}.json"), List("List " + i.ToString("00", System.Globalization.CultureInfo.InvariantCulture), ""));
        }

        var logs = new List<string>();
        StarterListCatalog c = StarterListCatalog.LoadAsync(dir, logs.Add).GetAwaiter().GetResult();
        Assert.HasCount(32, c.All);
        Assert.AreEqual("l00", c.For("")[0].Id, "the first 32 by file name");
        Assert.IsTrue(logs.Any(l => l.Contains("32", StringComparison.Ordinal)), string.Join("\n", logs));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SkipsBadFilesAndReparsePoints()
    {
        string dir = TestPaths.NewTempDir("starter");
        File.WriteAllText(Path.Combine(dir, "good.json"), List("Good", ""));
        File.WriteAllText(Path.Combine(dir, "bad.json"), "{nope");
        File.WriteAllText(Path.Combine(dir, "sdrpp.json"), "{\"lists\":{}}");
        File.WriteAllText(Path.Combine(dir, "empty.json"), "{" + Schema + ",\"lists\":[]}");
        File.WriteAllText(Path.Combine(dir, "notes.txt"), "ignored");
        File.WriteAllBytes(Path.Combine(dir, "huge.json"), new byte[(4 << 20) + 1]);
        var logs = new List<string>();
        StarterListCatalog c = StarterListCatalog.LoadAsync(dir, logs.Add).GetAwaiter().GetResult();
        CollectionAssert.AreEqual((string[])["good"], c.For("NZ").Select(s => s.Id).ToArray());
        Assert.IsGreaterThanOrEqualTo(4, logs.Count, string.Join("\n", logs));

        Assert.IsEmpty(StarterListCatalog.LoadAsync(Path.Combine(dir, "missing"), logs.Add).GetAwaiter().GetResult().For("NZ"), "a missing folder is empty");

        string link = Path.Combine(dir, "link.json");
        try
        {
            File.CreateSymbolicLink(link, Path.Combine(dir, "good.json"));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            Assert.Inconclusive("no symlink privilege");
        }

        c = StarterListCatalog.LoadAsync(dir, logs.Add).GetAwaiter().GetResult();
        CollectionAssert.AreEqual((string[])["good"], c.For("NZ").Select(s => s.Id).ToArray(), "a link is skipped");
    }
}
