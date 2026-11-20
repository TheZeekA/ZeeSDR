// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using System.Globalization;
using System.Text;
using System.Text.Json;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Palette;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Text;
using ZeeSDR.Shell.Waterfall;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class PaletteProviderTests
{
    private static readonly string[] NfmCalls = ["SetValueCoalesced(Radio, mode, \"NFM\")"];

    public TestContext TestContext { get; set; } = null!;

    internal static string ShippedDir => Path.Combine(AppContext.BaseDirectory, "Fixtures", "bandplans");

    internal sealed class PaletteRig : IDisposable
    {
        public PaletteRig(TestContext tc, IReadOnlyList<PaletteAction>? actions = null, string? imported = null)
        {
            Main = new MainViewModelTests.MainRig(tc);
            Main.Init();
            ImportedDir = imported ?? TestPaths.NewTempDir("bandplans");
            Bands = new BandPlanCatalog(ShippedDir, ImportedDir, s => Logs.Add(s));
            Main.Main.BandPlanJson = Bands.RawJson;
            Main.Main.RefreshDisplayOwner();
            Provider = new PaletteProvider(Main.Main, Main.Catalog, Main.Panel, Bands, actions ?? DefaultActions);
        }

        public static IReadOnlyList<PaletteAction> DefaultActions { get; } =
        [
            new("Start / Stop", "start stop play run", () => Task.CompletedTask),
            new("About ZeeSDR", "about version", () => Task.CompletedTask),
            new("Zoom out to the whole band", "reset zoom", () => Task.CompletedTask),
        ];

        public MainViewModelTests.MainRig Main { get; }

        public BandPlanCatalog Bands { get; }

        public PaletteProvider Provider { get; }

        public string ImportedDir { get; }

        public List<string> Logs { get; } = [];

        public void Dispose() => Main.Dispose();
    }

    /// <summary>Ruling I2, security review M6: "Allow other computers" is never offered, in either tier.</summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NeverOffersAllowLan()
    {
        using var rig = new PaletteRig(TestContext);
        foreach (Tier tier in new[] { Tier.Simple, Tier.Advanced })
        {
            rig.Main.Complete(rig.Main.Main.SetTierAsync(tier));
            foreach (string q in new[] { "Allow other computers", "allow", "lan", "other computers", "rigctl" })
            {
                Assert.IsFalse(rig.Provider.Search(q).Any(i => i.Setting is { } s && s.Key == "allowLan"), $"{tier}: '{q}'");
            }
        }

        Assert.IsTrue(rig.Provider.Search("rigctl").Any(i => i.Setting is { } s && s.Owner == "Rigctl Server"), "other Rigctl Server rows still are");
    }
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FrequencyFirst()
    {
        using var rig = new PaletteRig(TestContext);
        IReadOnlyList<PaletteItem> r = rig.Provider.Search("100.3");
        Assert.AreEqual(PaletteItemKind.Frequency, r[0].Kind);
        Assert.AreEqual("Tune to 100.300 000 MHz", r[0].Title);
        Assert.AreEqual(0, r[0].KindRank);
    }

    /// <summary>
    /// "Show the tips again" is both the app.help action setting and a palette action: it is listed once, as the action,
    /// so choosing it resets the tips instead of only showing the row (Task 15).
    /// </summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ActionSettingWithSameNamedActionListedOnce()
    {
        int ran = 0;
        using var rig = new PaletteRig(TestContext, [new("Show the tips again", "tips", () => { ran++; return Task.CompletedTask; })]);
        Assert.IsNotNull(rig.Main.Panel.Find(new SettingId("app.help", "resetTips")), "the action setting exists");

        PaletteItem[] r = [.. rig.Provider.Search("Show the tips again").Where(i => i.Title == "Show the tips again")];
        Assert.HasCount(1, r, string.Join(", ", r.Select(i => i.Kind)));
        Assert.AreEqual(PaletteItemKind.Action, r[0].Kind);
        r[0].Execute().GetAwaiter().GetResult();
        Assert.AreEqual(1, ran);

        using var without = new PaletteRig(TestContext, []);
        Assert.IsTrue(without.Provider.Search("Show the tips again").Any(i => i.Kind == PaletteItemKind.Setting && i.Title == "Show the tips again"),
            "with no such action the setting is still found");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ModeFirstAndNotDuplicated()
    {
        using var rig = new PaletteRig(TestContext);
        IReadOnlyList<PaletteItem> r = rig.Provider.Search("wfm");
        Assert.AreEqual(PaletteItemKind.Mode, r[0].Kind);
        Assert.AreEqual("Mode: WFM", r[0].Title);
        Assert.AreEqual(1, r.Count(i => i.Title == "Mode: WFM"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ModeExecuteSetsTheMode()
    {
        using var rig = new PaletteRig(TestContext);
        PaletteItem nfm = rig.Provider.Search("Mode: NFM").First(i => i.Kind == PaletteItemKind.Mode);
        rig.Main.Engine.ClearCalls();
        rig.Main.Complete(nfm.Execute());
        CollectionAssert.AreEqual(NfmCalls, rig.Main.CallsOf("SetValueCoalesced"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void GainFollowsSourceAndVisibility()
    {
        using var rig = new PaletteRig(TestContext);
        // Only source settings count: 1d's "Show the tips again" (app.help) matches "gain" too.
        Assert.IsFalse(rig.Provider.Search("gain").Any(i => i.Kind == PaletteItemKind.Setting && i.Setting is { } s &&
            s.Owner.StartsWith("source.", StringComparison.Ordinal)), "File selected: no RTL-SDR settings");

        rig.Main.Panel.SelectedSource = "RTL-SDR";
        PaletteItem first = rig.Provider.Search("gain")[0];
        Assert.AreEqual(PaletteItemKind.Setting, first.Kind);
        Assert.AreEqual("Gain mode", first.Title);

        rig.Main.Engine.Emit(new EngineEvent(EngineEventType.VisibilityChanged, "source.RTL-SDR", "{\"visible\":{\"gain\":true}}"));
        PaletteItem g = rig.Provider.Search("gain")[0];
        Assert.AreEqual("Gain", g.Title);
        Assert.AreEqual(new SettingId("source.RTL-SDR", "gain"), g.Setting);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AirbandFindsBandsInTitleOrder()
    {
        using var rig = new PaletteRig(TestContext);
        IReadOnlyList<PaletteItem> r = rig.Provider.Search("airband");
        Assert.AreEqual(PaletteItemKind.Band, r[0].Kind);
        Assert.AreEqual("Air Band Voice", r[0].Title);
        Assert.AreEqual("Air Band VOR/ILS", r[1].Title);
        StringAssert.StartsWith(r[0].Subtitle, "aviation · ");
        StringAssert.Contains(r[0].Subtitle, "–");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void BandSynonymsMatch()
    {
        using var rig = new PaletteRig(TestContext);
        Assert.IsTrue(rig.Provider.Search("ham").Any(i => i.Kind == PaletteItemKind.Band && i.Title.Contains("Ham", StringComparison.Ordinal)));
        Assert.IsTrue(rig.Provider.Search("boats").Any(i => i.Kind == PaletteItemKind.Band));
        Assert.IsTrue(rig.Provider.Search("music").Any(i => i.Kind == PaletteItemKind.Band));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void BandExecuteTunesToCentre()
    {
        using var rig = new PaletteRig(TestContext);
        PaletteItem band = rig.Provider.Search("airband")[0];
        rig.Main.Engine.ClearCalls();
        rig.Main.Complete(band.Execute());
        string[] calls = rig.Main.CallsOf("TuneVfoAsync");
        Assert.HasCount(1, calls);
        StringAssert.Contains(calls[0], "127500000");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SquelchEnableHasRadioSubtitle()
    {
        using var rig = new PaletteRig(TestContext);
        IReadOnlyList<PaletteItem> r = rig.Provider.Search("squelch");
        PaletteItem s = r.First(i => i.Title == "Squelch");
        Assert.AreEqual(PaletteItemKind.Setting, s.Kind);
        StringAssert.Contains(s.Subtitle, "Radio");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FftSizeIsAdvanced()
    {
        using var rig = new PaletteRig(TestContext);
        PaletteItem f = rig.Provider.Search("fft").First(i => i.Title == "FFT size");
        StringAssert.EndsWith(f.Subtitle, " · Advanced");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EmptyQueryIsOnlyActionsAndNoMatchIsEmpty()
    {
        using var rig = new PaletteRig(TestContext);
        IReadOnlyList<PaletteItem> r = rig.Provider.Search("");
        Assert.HasCount(PaletteRig.DefaultActions.Count, r);
        Assert.IsTrue(r.All(i => i.Kind == PaletteItemKind.Action));
        Assert.IsEmpty(rig.Provider.Search("xyzzy"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RecentChoicesComeBackOnEmptyQuery()
    {
        using var rig = new PaletteRig(TestContext);
        PaletteItem band = rig.Provider.Search("airband")[0];
        rig.Provider.Remember(band);
        IReadOnlyList<PaletteItem> r = rig.Provider.Search("");
        Assert.HasCount(PaletteRig.DefaultActions.Count + 1, r);
        Assert.AreEqual(band.Title, r[0].Title);

        PaletteItem template = rig.Provider.Search("Mode: NFM")[0];
        for (int i = 0; i < 12; i++)
        {
            rig.Provider.Remember(template with { Title = "T" + i.ToString(CultureInfo.InvariantCulture) });
        }

        Assert.HasCount(PaletteRig.DefaultActions.Count + 8, rig.Provider.Search(""));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void HiddenSettingsExcluded()
    {
        using var rig = new PaletteRig(TestContext);
        var stereo = new SettingId("Radio", "stereo");
        Assert.IsTrue(rig.Provider.Search("stereo").Any(i => i.Setting == stereo));
        rig.Main.Engine.Emit(new EngineEvent(EngineEventType.VisibilityChanged, "Radio", "{\"visible\":{\"stereo\":false}}"));
        Assert.IsFalse(rig.Provider.Search("stereo").Any(i => i.Setting == stereo));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void OptionsOfSimpleEnumsAndNoToolbarOwnedOnes()
    {
        using var rig = new PaletteRig(TestContext);
        IReadOnlyList<PaletteItem> r = rig.Provider.Search("Colour scheme: Ember");
        PaletteItem o = r.First(i => i.Kind == PaletteItemKind.Option);
        Assert.AreEqual("Colour scheme: Ember", o.Title);
        Assert.AreEqual(3, o.KindRank);
        Assert.IsFalse(rig.Provider.Search("simple").Any(i => i.Kind == PaletteItemKind.Option && i.Setting == new SettingId("core", "ui.tier")));
        Assert.IsFalse(rig.Provider.Search("mode").Any(i => i.Kind == PaletteItemKind.Option && i.Setting?.Key == "mode"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void BookmarksAppear()
    {
        using var rig = new PaletteRig(TestContext);
        rig.Main.Bookmarks.Add(new Bookmark("Local jazz", 99_500_000, null, null, "General"));
        PaletteItem b = rig.Provider.Search("jazz").First(i => i.Kind == PaletteItemKind.Bookmark);
        Assert.AreEqual("Tune to Local jazz", b.Title);
        Assert.AreEqual("99.5 MHz", b.Subtitle);
        Assert.AreEqual(5, b.KindRank);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void BookmarksOfHiddenListsAppear()
    {
        using var rig = new PaletteRig(TestContext);
        rig.Main.Bookmarks.MergeImported([new BookmarkList("Airband", false, [new Bookmark("Tower", 118_300_000, 8_330, "AM", "Airband")])]);
        PaletteItem? b = rig.Provider.Search("tower").FirstOrDefault(i => i.Kind == PaletteItemKind.Bookmark);
        Assert.IsNotNull(b, "a list hidden on the waterfall is still searchable, as in the side panel");
        Assert.AreEqual("Tune to Tower", b.Title);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ListsAndBookmarkActionsSearchable()
    {
        using var rig = new PaletteRig(TestContext);
        rig.Main.Bookmarks.MergeImported([new BookmarkList("Airband", false, [new Bookmark("Tower", 118_300_000, 8_330, "AM", "Airband")])]);
        var seen = new List<string>();
        rig.Main.Main.Bookmarks.ImportRequested += () => seen.Add("import");
        rig.Main.Main.Bookmarks.ExportRequested += () => seen.Add("export");
        rig.Main.Main.Bookmarks.StarterListsRequested += () => seen.Add("starter");

        rig.Main.Complete(rig.Provider.Search("import a bookmark").First(i => i.Title == "Import a bookmark list…").Execute());
        rig.Main.Complete(rig.Provider.Search("export bookmarks").First(i => i.Title == "Export bookmarks…").Execute());
        rig.Main.Complete(rig.Provider.Search("starter").First(i => i.Title == "Add a starter list…").Execute());
        CollectionAssert.AreEqual((string[])["import", "export", "starter"], seen);
        bool find = false;
        rig.Main.Main.Bookmarks.FindStationsRequested += () => find = true;
        rig.Main.Complete(rig.Provider.Search("find fm").First(i => i.Title == "Find FM stations…").Execute());
        Assert.IsTrue(find, "Find FM stations opens the dialog");

        PaletteItem show = rig.Provider.Search("airband").First(i => i.Kind == PaletteItemKind.Action);
        Assert.AreEqual("Show list ‘Airband’ on the waterfall", show.Title);
        rig.Main.Complete(show.Execute());
        Assert.IsTrue(rig.Main.Bookmarks.GetList("Airband")!.Shown);
        Assert.AreEqual("Hide list ‘Airband’ on the waterfall", rig.Provider.Search("airband").First(i => i.Kind == PaletteItemKind.Action).Title);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SearchIsFast()
    {
        string imported = TestPaths.NewTempDir("bigplan");
        var sb = new StringBuilder("{\"name\":\"Big\",\"bands\":[");
        for (int i = 0; i < 400; i++)
        {
            if (i > 0)
            {
                sb.Append(',');
            }

            sb.Append(CultureInfo.InvariantCulture, $"{{\"name\":\"Band number {i} test\",\"type\":\"amateur\",\"start\":{1_000_000 + (i * 1000)},\"end\":{1_000_500 + (i * 1000)}}}");
        }

        sb.Append("]}");
        File.WriteAllText(Path.Combine(imported, "big.json"), sb.ToString());
        using var rig = new PaletteRig(TestContext, imported: imported);
        Assert.IsTrue(rig.Main.Catalog.SetValue(new SettingId(AppDisplaySchema.Owner, "bandPlan"), JsonSerializer.SerializeToElement("Big")));

        Assert.IsGreaterThan(400, rig.Provider.Search("band", 500).Count);
        _ = rig.Provider.Search("ban nu"); // warm-up
        var times = new double[20];
        string[] queries = ["gain", "band number", "fft", "mo wf"];
        for (int i = 0; i < times.Length; i++)
        {
            long t = Stopwatch.GetTimestamp();
            _ = rig.Provider.Search(queries[i % queries.Length]);
            times[i] = Stopwatch.GetElapsedTime(t).TotalMilliseconds;
        }

        Array.Sort(times);
        double median = (times[9] + times[10]) / 2;
        double limit = Environment.GetEnvironmentVariable("CI") is { Length: > 0 } ? 25 : 5;
        Assert.IsLessThan(limit, median, $"median {median:F2} ms");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void HiddenSettingsExcludedInNfm()
    {
        using var rig = new PaletteRig(TestContext);
        var stereo = new SettingId("Radio", "stereo");
        rig.Main.Engine.Emit(new EngineEvent(EngineEventType.SettingChanged, "Radio", "{\"key\":\"mode\",\"value\":\"NFM\"}"));
        rig.Main.Engine.Emit(new EngineEvent(EngineEventType.VisibilityChanged, "Radio", "{\"visible\":{\"stereo\":false}}"));
        Assert.AreEqual("NFM", rig.Main.Main.Mode!.SelectedOption?.Value);
        Assert.IsFalse(rig.Provider.Search("stereo").Any(i => i.Setting == stereo));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void StaleRecentsAreDroppedAndSubtitlesAreLive()
    {
        using var rig = new PaletteRig(TestContext);
        rig.Main.Panel.SelectedSource = "RTL-SDR";
        PaletteItem gainMode = rig.Provider.Search("gain mode")[0];
        Assert.AreEqual(new SettingId("source.RTL-SDR", "gainMode"), gainMode.Setting);
        rig.Provider.Remember(gainMode);
        PaletteItem hp = rig.Provider.Search("high pass").First(i => i.Title == "High pass");
        rig.Provider.Remember(hp);
        string key = hp.Setting!.Value.Key;
        rig.Main.Engine.Emit(new EngineEvent(EngineEventType.SettingChanged, "Radio", "{\"key\":\"" + key + "\",\"value\":true}"));
        PaletteItem live = rig.Provider.Search("").First(i => i.Title == "High pass");
        Assert.AreNotEqual(hp.Subtitle, live.Subtitle, "the subtitle follows the live value");

        rig.Main.Panel.SelectedSource = "File";
        Assert.IsFalse(rig.Provider.Search("").Any(i => i.Setting == gainMode.Setting), "the RTL-SDR row is gone");
        rig.Main.Engine.Emit(new EngineEvent(EngineEventType.VisibilityChanged, "Radio", "{\"visible\":{\"" + key + "\":false}}"));
        Assert.IsFalse(rig.Provider.Search("").Any(i => i.Title == "High pass"), "a hidden row is not offered");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void OptionsDoNotMatchOnTheSectionName()
    {
        using var rig = new PaletteRig(TestContext);
        IReadOnlyList<PaletteItem> r = rig.Provider.Search("display", 500);
        Assert.IsTrue(r.Any(i => i.Kind == PaletteItemKind.Setting), "settings in the Display section still match");
        Assert.IsFalse(r.Any(i => i.Kind == PaletteItemKind.Option));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void IdenticalTitlesKeepFrequencyOrder()
    {
        using var rig = new PaletteRig(TestContext);
        PaletteItem[] r = rig.Provider.Search("Shortwave Broadcast", 500).Where(i => i.Title == "Shortwave Broadcast").ToArray();
        string[] expected = rig.Bands.Get("General")!.Bands.Where(b => b.Name == "Shortwave Broadcast").OrderBy(b => b.StartHz)
            .Select(b => FrequencyText.Short(b.StartHz) + "–" + FrequencyText.Short(b.EndHz)).ToArray();
        Assert.HasCount(expected.Length, r);
        for (int i = 0; i < expected.Length; i++)
        {
            StringAssert.EndsWith(r[i].Subtitle, expected[i]);
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EmojiNamedBandAndLongQueriesNeverThrow()
    {
        string imported = TestPaths.NewTempDir("emoji-plan");
        File.WriteAllText(Path.Combine(imported, "e.json"),
            "{\"name\":\"Emo\",\"bands\":[{\"name\":\"" + new string('a', 99) + "\\ud83d\\ude00\",\"type\":\"x\",\"start\":1000,\"end\":2000}]}");
        using var rig = new PaletteRig(TestContext, imported: imported);
        Assert.IsTrue(rig.Main.Catalog.SetValue(new SettingId(AppDisplaySchema.Owner, "bandPlan"), JsonSerializer.SerializeToElement("Emo")));
        Assert.IsNotEmpty(rig.Provider.Search("aaa"));
        _ = rig.Provider.Search(new string('a', 127) + "\U0001F600" + "b");
    }
}
