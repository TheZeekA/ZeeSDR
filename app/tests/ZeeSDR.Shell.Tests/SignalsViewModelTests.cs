// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using System.Text.RegularExpressions;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Palette;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Signals;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Shell.Waterfall;
using ZeeSDR.Tests.Shared;
using static ZeeSDR.Shell.Tests.Fakes.FakeEngine;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class SignalsViewModelTests
{
    public TestContext TestContext { get; set; } = null!;

    private static MainViewModelTests.MainRig Rig(TestContext tc, bool enabled = false)
    {
        var rig = new MainViewModelTests.MainRig(tc, e => e.ScriptSignalFinder(enabled));
        rig.Init();
        return rig;
    }

    private void Pump(MainViewModelTests.MainRig rig, Func<bool> cond, string what) => Bounded.Wait(() =>
    {
        rig.Ui.RunAll();
        return cond();
    }, Bounded.Io, what, TestContext.CancellationToken);

    /// <summary>Turns the finder on and publishes <paramref name="signals"/>; returns once the list shows them.</summary>
    private SignalsViewModel On(MainViewModelTests.MainRig rig, params string[] signals)
    {
        SignalsViewModel s = rig.Main.Signals;
        rig.Complete(s.ToggleCommand.ExecuteAsync(null));
        rig.Engine.SetSignals("[" + string.Join(",", signals) + "]");
        Pump(rig, () => s.Items.Count == signals.Length, "the list");
        return s;
    }

    private static string Row(uint id, double hz, double bw, double snr = 30, bool active = true) => SignalJson(id, hz, bw, snr, active);

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void ItemsFromSnapshot()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        SignalsViewModel s = On(rig, Row(1, 101_000_000, 175_000, 11.9), Row(2, 99_900_000, 175_000, 12), Row(3, 100_300_000, 8_000, 24.9), Row(4, 150_000_000, 300, 25));
        CollectionAssert.AreEqual((double[])[99_900_000, 100_300_000, 101_000_000, 150_000_000], s.Items.Select(i => i.Hz).ToArray(), "nearest 100 MHz first");
        Assert.AreEqual("99.9 MHz · medium · about 175 kHz wide · likely FM broadcast radio", s.Items[0].Text);
        Assert.AreEqual("100.3 MHz · medium · about 8 kHz wide · likely FM voice (NFM)", s.Items[1].Text, "airband is 108 MHz and up only");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void StrengthWordsAtTheThresholds()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        SignalsViewModel s = On(rig, Row(1, 120_000_000, 8_000, 11.9), Row(2, 121_000_000, 8_000, 12), Row(3, 122_000_000, 8_000, 24.9), Row(4, 123_000_000, 8_000, 25));
        CollectionAssert.AreEqual((string[])["weak", "medium", "medium", "strong"], s.Items.OrderBy(i => i.Hz).Select(i => i.StrengthText).ToArray());
        Assert.AreEqual("120 MHz · weak · about 8 kHz wide · likely aircraft voice (AM)", s.Items.Single(i => i.Id == 1).Text);
        Assert.IsNull(s.Items[0].Name, "no bookmark and no band plan: no name");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void SignalWithoutGuessHasNoTrailingSeparator()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        SignalsViewModel s = On(rig, Row(1, 50_000_000, 500_000, 30));
        Assert.AreEqual("50 MHz · strong · about 500 kHz wide", s.Items[0].Text);
        Assert.AreEqual("50 MHz, strong, about 500 kHz wide.", s.Items[0].Announcement);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void SignalOnABookmarkTakesItsNameElseTheBandName()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        rig.Bookmarks.Add(new Bookmark("Radio One", 100_300_000, null, "WFM", "General"));
        rig.Main.BandPlanLookup = _ => new BandPlan("General", [new Band("FM broadcast", "broadcast", 87_500_000, 108_000_000), new Band("Wide", "x", 1e6, 2e9)]);
        SignalsViewModel s = On(rig, Row(1, 100_300_000, 175_000), Row(2, 98_000_000, 175_000));
        Assert.AreEqual("Radio One", s.Items.Single(i => i.Id == 1).Name);
        Assert.AreEqual("FM broadcast", s.Items.Single(i => i.Id == 2).Name, "the narrowest band that holds it");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void TuneMovesSelectedVfoOnly()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        SignalsViewModel s = On(rig, Row(1, 100_200_000, 175_000));
        rig.Engine.ClearCalls();
        var announced = new List<string>();
        s.Announce += announced.Add;
        rig.Complete(s.TuneCommand.ExecuteAsync(s.Items[0]));
        Assert.AreEqual(1, rig.Engine.CountCalls("TuneVfoAsync"));
        Assert.AreEqual("TuneVfoAsync(Radio, 100200000)", rig.Engine.Calls.Single(c => c.StartsWith("TuneVfoAsync", StringComparison.Ordinal)));
        Assert.AreEqual(0, rig.Engine.CountCalls("SetValueAsync") + rig.Engine.CountCalls("SetValueCoalesced") + rig.Engine.CountCalls("SetVfoOffsetAsync"), "no mode or bandwidth change: " + string.Join(" | ", rig.Engine.Calls));
        Assert.AreEqual(100_200_000d, rig.Main.TunedHz);
        CollectionAssert.AreEqual((string[])["100.2 MHz, strong, about 175 kHz wide. likely FM broadcast radio"], announced.ToArray());
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void FailedTuneSaysSoAndAnnouncesNothing()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        SignalsViewModel s = On(rig, Row(1, 100_200_000, 175_000));
        var announced = new List<string>();
        s.Announce += announced.Add;
        rig.Engine.FailNext("TuneVfoAsync", EngineStatus.Rejected, "no");
        rig.Complete(s.TuneCommand.ExecuteAsync(s.Items[0]));
        Assert.IsEmpty(announced);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void NextAndPreviousSkipNearby()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        SignalsViewModel s = On(rig, Row(1, 99_500_000, 175_000), Row(2, 100_000_500, 175_000), Row(3, 100_800_000, 175_000));
        var announced = new List<string>();
        s.Announce += announced.Add;
        Assert.AreEqual(100_000_000d, rig.Main.TunedHz);

        rig.Complete(s.NextCommand.ExecuteAsync(null));
        Assert.AreEqual(100_800_000d, rig.Main.TunedHz, "100.0005 MHz is within 1 kHz and skipped");
        rig.Engine.ClearCalls();
        rig.Complete(s.NextCommand.ExecuteAsync(null));
        Assert.AreEqual(HelpPack.Embedded.Text(HelpKeys.SignalsNoneAbove), announced[^1]);
        Assert.AreEqual(0, rig.Engine.CountCalls("TuneVfoAsync"), "at the end nothing is tuned");

    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void PreviousGoesBelowAndStopsAtTheEnd()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        SignalsViewModel s = On(rig, Row(1, 99_500_000, 175_000), Row(2, 100_000_500, 175_000), Row(3, 100_800_000, 175_000));
        var announced = new List<string>();
        s.Announce += announced.Add;
        rig.Complete(s.PreviousCommand.ExecuteAsync(null));
        Assert.AreEqual(99_500_000d, rig.Main.TunedHz);
        rig.Engine.ClearCalls();
        rig.Complete(s.PreviousCommand.ExecuteAsync(null));
        Assert.AreEqual(HelpPack.Embedded.Text(HelpKeys.SignalsNoneBelow), announced[^1]);
        Assert.AreEqual(0, rig.Engine.CountCalls("TuneVfoAsync"));
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void AnnouncementUsesTemplate()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        rig.Bookmarks.Add(new Bookmark("Radio {one}", 100_800_000, null, "WFM", "General"));
        SignalsViewModel s = On(rig, Row(1, 100_800_000, 175_000, 30));
        var announced = new List<string>();
        s.Announce += announced.Add;
        rig.Complete(s.NextCommand.ExecuteAsync(null));
        CollectionAssert.AreEqual((string[])["Radio {one}, 100.8 MHz, strong, about 175 kHz wide. likely FM broadcast radio"], announced.ToArray(), "the name is data, never a token");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void SnapWithinHalfBandwidth()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        SignalsViewModel s = On(rig, Row(1, 100_200_000, 175_000), Row(2, 7_100_000, 300));
        Assert.AreEqual(100_200_000d, s.SnapHz(100_250_000));
        Assert.AreEqual(100_200_000d, s.SnapHz(100_200_000 - 87_500));
        Assert.AreEqual(100_300_000d, s.SnapHz(100_300_000));
        Assert.AreEqual(7_100_000d, s.SnapHz(7_100_900), "a narrow carrier still has a 1 kHz window");
        Assert.AreEqual(7_101_100d, s.SnapHz(7_101_100));
        Assert.AreEqual(50_000_000d, s.SnapHz(50_000_000));
        Assert.AreEqual(double.NaN, s.SnapHz(double.NaN));

        rig.Main.Signals.Settings.Set(new SettingId(AppSignalsSchema.Owner, AppSignalsSchema.SnapClicksKey), "false", _ => { });
        Assert.AreEqual(100_250_000d, s.SnapHz(100_250_000), "snapClicks off: the click as made");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void SnapNeverTouchesItemsAndSurvivesAnotherThread()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        SignalsViewModel s = On(rig, Row(1, 100_200_000, 175_000));
        int changes = 0;
        s.Items.CollectionChanged += (_, _) => changes++;
        double got = double.NaN;
        var t = new Thread(() => got = s.SnapHz(100_250_000));
        t.Start();
        t.Join();
        Assert.AreEqual(100_200_000d, got);
        Assert.AreEqual(0, changes);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void SnapIgnoresChipsAndBandCentres()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        rig.Main.BandPlanLookup = _ => new BandPlan("General", [new Band("Spot", "x", 100_240_000, 100_260_000)]);
        SignalsViewModel s = On(rig, Row(1, 100_200_000, 175_000));
        // A bookmark chip at 100.23 MHz, a band centre at 100.25 MHz: a click exactly on either is that chip's own click.
        s.Chips([new WaterfallBookmark("Mine", 100_230_000, null, 5, null)]);
        Assert.AreEqual(100_230_000.5, s.SnapHz(100_230_000.5), "within 1 Hz of a bookmark chip");
        Assert.AreEqual(100_230_000d, s.SnapHz(100_230_000));
        Assert.AreEqual(100_200_000d, s.SnapHz(100_230_100), "100 Hz away from the chip snaps");
        s.RefreshSnap();
        Assert.AreEqual(100_250_000.5, s.SnapHz(100_250_000.5), "within 1 Hz of a band centre");
        Assert.AreEqual(100_200_000d, s.SnapHz(100_250_100));
        Assert.AreEqual(100_200_000.5, s.SnapHz(100_200_000.5), "within 1 Hz of a signal chip");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void ChipsSkipBookmarkedSignals()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        rig.Bookmarks.Add(new Bookmark("Radio One", 100_200_000, null, "WFM", "General"));
        SignalsViewModel s = On(rig, Row(1, 100_230_000, 175_000), Row(2, 101_000_000, 175_000), Row(3, 7_100_000, 300, 30), Row(4, 50_000_000, 500_000));
        var shown = new[] { new WaterfallBookmark("Radio One", 100_200_000, "#22D3EE", 5, null) };
        IReadOnlyList<WaterfallBookmark> chips = s.Chips(shown);
        CollectionAssert.AreEqual((double[])[7_100_000, 50_000_000, 101_000_000], chips.Select(c => c.FrequencyHz).Order().ToArray(), "100.23 MHz is on Radio One (WFM tolerance 50 kHz)");
        WaterfallBookmark wfm = chips.Single(c => c.FrequencyHz == 101_000_000);
        Assert.AreEqual("101 MHz", wfm.Name);
        Assert.AreEqual("#F472B6", wfm.Color);
        Assert.AreEqual(2, wfm.Priority);
        Assert.AreEqual("likely FM broadcast radio · about 175 kHz wide", wfm.Hint);
        Assert.AreEqual("About 500 kHz wide", chips.Single(c => c.FrequencyHz == 50_000_000).Hint, "no guess: the width alone");

        // A bookmark outside its tolerance leaves the chip.
        Assert.HasCount(4, s.Chips([new WaterfallBookmark("Far", 100_000_000, null, 5, null)]));
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void ShowOnWaterfallOffHidesChipsButNotTheList()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        SignalsViewModel s = On(rig, Row(1, 101_000_000, 175_000));
        Assert.HasCount(1, s.Chips([]));
        s.Settings.Set(new SettingId(AppSignalsSchema.Owner, AppSignalsSchema.ShowOnWaterfallKey), "false", _ => { });
        Assert.IsEmpty(s.Chips([]));
        Assert.HasCount(1, s.Items);
        Assert.IsFalse(rig.Store.Current.SignalsShowOnWaterfall);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void InactiveChipFaded()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        SignalsViewModel s = On(rig, Row(1, 101_000_000, 175_000, 30, active: false));
        WaterfallBookmark chip = s.Chips([]).Single();
        Assert.AreEqual("#F472B680", chip.Color);
        Assert.AreEqual(1, chip.Priority);
        Assert.IsFalse(s.Items[0].IsActive);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void ChipsReachTheWaterfallAfterTheBookmarkChips()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        rig.Bookmarks.Add(new Bookmark("Far", 90_000_000, null, "WFM", "General"));
        rig.Time.Advance(TimeSpan.FromSeconds(1));
        On(rig, Row(1, 101_000_000, 175_000));
        rig.Time.Advance(TimeSpan.FromSeconds(1));
        rig.Ui.RunAll();
        Assert.AreEqual(2, rig.Main.WaterfallChips.Count, string.Join(" | ", rig.Main.WaterfallChips.Select(c => c.Name)));
        Assert.AreEqual("Far", rig.Main.WaterfallChips[0].Name);
        Assert.AreEqual("101 MHz", rig.Main.WaterfallChips[1].Name);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void HighContrastChipsTakeTheSystemColours()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        rig.Main.HighContrast = HcColors.TestBlack;
        SignalsViewModel s = On(rig, Row(1, 101_000_000, 175_000, 30, active: true), Row(2, 99_900_000, 175_000, 30, active: false));
        IReadOnlyList<WaterfallBookmark> chips = s.Chips([]);
        Assert.AreEqual(HcColors.TestBlack.Highlight, chips.Single(c => c.FrequencyHz == 101_000_000).Color);
        Assert.AreEqual(HcColors.TestBlack.HotTrack, chips.Single(c => c.FrequencyHz == 99_900_000).Color);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void TogglesThroughEnableInstance()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        SignalsViewModel s = rig.Main.Signals;
        Assert.IsFalse(s.IsOn);
        Assert.AreEqual(0, rig.Engine.CountCalls("EnableInstanceAsync"), "loading sends nothing");
        Assert.AreEqual(0, rig.Engine.SignalsCalls, "and asks nothing while it is off");
        Assert.AreEqual("Find signals", s.ToggleText);
        StringAssert.Contains(s.ExplainText, "off");

        rig.Complete(s.ToggleCommand.ExecuteAsync(null));
        CollectionAssert.AreEqual((string[])["EnableInstanceAsync(Signal Finder, 1)"], rig.Engine.Calls.Where(c => c.StartsWith("EnableInstanceAsync", StringComparison.Ordinal)).ToArray());
        Assert.IsTrue(s.IsOn);
        Assert.AreEqual("Stop finding signals", s.ToggleText);

        rig.Engine.SetSignals("[" + Row(1, 101_000_000, 175_000) + "]");
        Pump(rig, () => s.Items.Count == 1, "the list");
        rig.Complete(s.ToggleCommand.ExecuteAsync(null));
        Assert.AreEqual("EnableInstanceAsync(Signal Finder, 0)", rig.Engine.Calls.Last(c => c.StartsWith("EnableInstanceAsync", StringComparison.Ordinal)));
        Pump(rig, () => s.Items.Count == 0, "the list empties when it is turned off");
        Assert.IsFalse(s.IsOn);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void ToggleFailureSaysSo()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        rig.Engine.FailNext("EnableInstanceAsync", EngineStatus.NotFound, "no");
        rig.Complete(rig.Main.Signals.ToggleCommand.ExecuteAsync(null));
        Assert.IsFalse(rig.Main.Signals.IsOn);
        StringAssert.Contains(rig.Main.Status.Message ?? "", "signal finder");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void AlreadyOnWhenTheSessionStarts()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext, enabled: true);
        Assert.IsTrue(rig.Main.Signals.IsOn, "the instance list says it is on");
        rig.Engine.SetSignals("[" + Row(1, 101_000_000, 175_000) + "]");
        Pump(rig, () => rig.Main.Signals.Items.Count == 1, "the list");
        Assert.AreEqual(0, rig.Engine.CountCalls("EnableInstanceAsync"));
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void CountTextChangesAtMostEveryFiveSeconds()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        SignalsViewModel s = On(rig, Row(1, 101_000_000, 175_000));
        Assert.AreEqual("1 signal", s.CountText);
        rig.Engine.SetSignals("[" + Row(1, 101_000_000, 175_000) + "," + Row(2, 102_000_000, 175_000) + "]");
        Pump(rig, () => s.Items.Count == 2, "two signals");
        Assert.AreEqual("1 signal", s.CountText, "inside five seconds the header stays");
        rig.Time.Advance(TimeSpan.FromSeconds(6));
        rig.Ui.RunAll();
        Assert.AreEqual("2 signals", s.CountText);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void BookmarkOpensTheEditorPrefilled()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        SignalsViewModel s = On(rig, Row(1, 101_000_000, 175_000));
        BookmarkEditorViewModel? editor = null;
        rig.Main.Bookmarks.EditRequested += e => editor = e;
        s.BookmarkCommand.Execute(s.Items[0]);
        Assert.IsNotNull(editor);
        Assert.AreEqual("101 MHz WFM", editor.Name);
        Assert.AreEqual("WFM", editor.Mode);
        Assert.AreEqual("101 MHz", editor.FrequencyText);
        Assert.IsNull(editor.Existing);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void PaletteItems()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        string[] titles = [.. rig.Main.Signals.PaletteActions().Select(a => a.Title)];
        CollectionAssert.AreEqual((string[])["Find signals", "Next signal", "Previous signal"], titles);
        rig.Complete(rig.Main.Signals.ToggleCommand.ExecuteAsync(null));
        Assert.AreEqual("Stop finding signals", rig.Main.Signals.PaletteActions().First().Title);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void PaletteProviderFindsTheSignalItems()
    {
        using var rig = new PaletteProviderTests.PaletteRig(TestContext);
        foreach (string q in new[] { "next signal", "previous signal", "find signals" })
        {
            Assert.IsTrue(rig.Provider.Search(q).Any(i => i.Kind == PaletteItemKind.Action && i.Title.Equals(q, StringComparison.OrdinalIgnoreCase)), q);
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AppSignalsSchemaFullHelpAdvancedAndInTheSignalsSection()
    {
        (IReadOnlyList<SettingDescriptor> settings, IReadOnlyDictionary<string, JsonElement> values) = AppSignalsSchema.Build(new AppSettings());
        Assert.HasCount(2, settings);
        Assert.IsEmpty(SchemaLint.Check(settings));
        var ctx = new SectionContext("File", new HashSet<string> { "Radio" });
        foreach (SettingDescriptor d in settings)
        {
            Assert.AreEqual(Tier.Advanced, d.Tier);
            Assert.IsFalse(string.IsNullOrWhiteSpace(d.Help.Detail) || string.IsNullOrWhiteSpace(d.Help.Effect) || string.IsNullOrWhiteSpace(d.Help.WhenToChange), d.Id.ToString());
            Assert.AreEqual(SectionIds.Signals, SectionMapper.Map(d, ctx));
            Assert.AreEqual("true", values[d.Id.Key].GetRawText());
        }

        Assert.AreEqual("Signals", SectionMapper.TitleOf(SectionIds.Signals));
        var hostile = new AppSettings { SignalsSnapClicks = false, SignalsShowOnWaterfall = false };
        hostile.Sanitize();
        Assert.IsFalse(hostile.SignalsSnapClicks);
        Assert.IsFalse(hostile.SignalsShowOnWaterfall);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void BackendRefusesWrongTypesAndUnknownKeys()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        AppSignalsBackend b = rig.Main.Signals.Settings;
        var snap = new SettingId(AppSignalsSchema.Owner, AppSignalsSchema.SnapClicksKey);
        EngineResult? r = null;
        b.Set(snap, "\"yes\"", x => r = x);
        Assert.AreEqual(EngineStatus.TypeMismatch, r!.Value.Status);
        b.Set(snap, "{nope", x => r = x);
        Assert.AreEqual(EngineStatus.TypeMismatch, r!.Value.Status);
        b.Set(new SettingId(AppSignalsSchema.Owner, "other"), "true", x => r = x);
        Assert.AreEqual(EngineStatus.NotFound, r!.Value.Status);
        Assert.IsTrue(rig.Store.Current.SignalsSnapClicks);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void WidthWords()
    {
        Assert.AreEqual("300 Hz", SignalText.Width(300));
        Assert.AreEqual("2.7 kHz", SignalText.Width(2_700));
        Assert.AreEqual("12.5 kHz", SignalText.Width(12_500));
        Assert.AreEqual("175 kHz", SignalText.Width(175_000));
        Assert.AreEqual("1.2 MHz", SignalText.Width(1_200_000));
        Assert.AreEqual("0 Hz", SignalText.Width(double.NaN));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FillSubstitutesOnceAndKeepsUnknownTokens()
    {
        Assert.AreEqual("a {x} b {y}", TextTemplate.Fill("{p} {x} {q} {y}", ("p", "a"), ("q", "b"), ("y", "{y}")));
        Assert.AreEqual("{name}", TextTemplate.Fill("{a}", ("a", "{name}"), ("name", "NO")));
        Assert.AreEqual("open { only", TextTemplate.Fill("open { only"));
    }

    private static readonly Regex CountsOnly = new(@"^signal finder: \d+ signals(, \d+ dropped)?$", RegexOptions.CultureInvariant);

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void ClientNeverLogsFrequenciesPerSignal()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        var logs = new List<string>();
        rig.Main.Signals.Log = s => { lock (logs) { logs.Add(s); } };
        SignalsViewModel s = On(rig, Row(1, 100_200_000, 175_000), Row(2, 7_100_123, 300));
        string[] lines;
        lock (logs)
        {
            lines = [.. logs];
        }

        Assert.IsNotEmpty(lines);
        foreach (string l in lines)
        {
            Assert.IsTrue(CountsOnly.IsMatch(l), l);
            Assert.DoesNotContain("1002", l, StringComparison.Ordinal);
            Assert.DoesNotContain("7100", l, StringComparison.Ordinal);
        }

        Assert.AreEqual(2, s.Items.Count);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void ClientCoalescesDoorbells()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        var gate = new TaskCompletionSource();
        rig.Engine.CallGate = gate.Task;
        SignalsViewModel s = rig.Main.Signals;
        rig.Complete(s.ToggleCommand.ExecuteAsync(null)); // round 1 starts and waits at the gate
        Bounded.Wait(() => s.Client.Rounds == 1, Bounded.Io, "round 1", TestContext.CancellationToken);
        for (int i = 0; i < 5; i++)
        {
            rig.Engine.SetSignals("[" + Row(1, 101_000_000 + i * 1000, 175_000) + "]");
        }

        gate.SetResult();
        Pump(rig, () => s.Items.Count == 1 && s.Client.Rounds >= 2, "round 2");
        Thread.Sleep(200);
        rig.Ui.RunAll();
        Assert.AreEqual(2, s.Client.Rounds, "one running round plus one 'ring again', however many doorbells rang");
        Assert.AreEqual(2, rig.Engine.SignalsCalls);
        Assert.AreEqual(101_004_000d, s.Items[0].Hz, "the last list wins");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void ClientNullAndRepeatedSeqIgnored()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        SignalsViewModel s = On(rig, Row(1, 101_000_000, 175_000));
        Thread.Sleep(100);
        int before = rig.Engine.SignalsCalls;
        rig.Engine.Emit(new EngineEvent(EngineEventType.Telemetry, FakeEngine.SignalFinderOwner, "{\"key\":\"seq\",\"value\":null}"));
        rig.Engine.Emit(new EngineEvent(EngineEventType.Telemetry, FakeEngine.SignalFinderOwner, $"{{\"key\":\"seq\",\"value\":{rig.Engine.SignalSeq}}}")); // the same seq again
        Thread.Sleep(200);
        Assert.AreEqual(before, rig.Engine.SignalsCalls, "a null or an unchanged doorbell fetches nothing");
        Assert.IsTrue(s.IsOn);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void ClientFetchesOnSourceAndModuleEventsAndBackstop()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        SignalsViewModel s = On(rig, Row(1, 101_000_000, 175_000));
        Thread.Sleep(100);
        int n = rig.Engine.SignalsCalls;
        rig.Engine.Emit(new EngineEvent(EngineEventType.SourceStopped, "File", "{}"));
        Bounded.Wait(() => rig.Engine.SignalsCalls > n, Bounded.Io, "a fetch after SOURCE_STOPPED", TestContext.CancellationToken);
        Thread.Sleep(100);
        n = rig.Engine.SignalsCalls;
        rig.Engine.Emit(new EngineEvent(EngineEventType.ModulesChanged, "core", "{}"));
        Bounded.Wait(() => rig.Engine.SignalsCalls > n, Bounded.Io, "a fetch after MODULES_CHANGED", TestContext.CancellationToken);
        Thread.Sleep(100);
        n = rig.Engine.SignalsCalls;
        rig.Time.Advance(SignalFinderClient.BackstopPoll + TimeSpan.FromMilliseconds(10));
        Bounded.Wait(() => rig.Engine.SignalsCalls > n, Bounded.Io, "the 2 s backstop", TestContext.CancellationToken);
        Assert.IsTrue(s.IsOn);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void BadReplyIsDroppedAndTheListStays()
    {
        using MainViewModelTests.MainRig rig = Rig(TestContext);
        var logs = new List<string>();
        rig.Main.Signals.Log = s => { lock (logs) { logs.Add(s); } };
        SignalsViewModel s = On(rig, Row(1, 101_000_000, 175_000));
        rig.Engine.Methods[(FakeEngine.SignalFinderOwner, "signals")] = _ => new EngineResult<string>(EngineStatus.Ok, "", "[1,2,3]");
        rig.Engine.SetSignals("[]");
        Bounded.Wait(() => { lock (logs) { return logs.Any(l => l.Contains("dropped", StringComparison.Ordinal)); } }, Bounded.Io, "the drop is logged", TestContext.CancellationToken);
        rig.Ui.RunAll();
        Assert.HasCount(1, s.Items);
    }
}
