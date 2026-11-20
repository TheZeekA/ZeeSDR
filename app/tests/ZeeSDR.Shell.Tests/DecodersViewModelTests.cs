// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text;
using System.Text.Json;
using ZeeSDR.Shell.Decoders;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Presets;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Tests.Shared;
using static ZeeSDR.Shell.Tests.MainViewModelTests;

namespace ZeeSDR.Shell.Tests;

/// <summary>The Decoders section, following the radio, the pager notice, app.decoders and decoder presets (Phase 4a Task 8).</summary>
[TestClass]
public class DecodersViewModelTests
{
    private const string Pager = "Pager Decoder";

    public TestContext TestContext { get; set; } = null!;

    private sealed class FakeDialogs(bool answer) : IDialogs
    {
        public int Shown { get; private set; }

        public Task<bool> ShowPagerNoticeAsync()
        {
            Shown++;
            return Task.FromResult(answer);
        }
    }

    /// <summary>A started rig whose engine has the pager decoder (off), speaking protocol 1 with scripted rows.</summary>
    private static MainRig Rig(TestContext tc, List<string>? rows = null)
    {
        var rig = new MainRig(tc, e =>
        {
            e.Instances[Pager] = ("pager_decoder", false);
            e.Methods[(Pager, "describe")] = _ => new(EngineStatus.Ok, "", DecoderProtocolTests.Fixture("describe-pager.json"));
            e.Methods[(Pager, "rows")] = p =>
            {
                using JsonDocument d = JsonDocument.Parse(p!);
                bool messages = d.RootElement.GetProperty("view").GetString() == "messages";
                long since = d.RootElement.GetProperty("sinceSeq").GetInt64();
                var list = messages && rows is not null ? rows.Select((t, i) => (Seq: i + 1L, Text: t)).Where(r => r.Seq > since).ToList() : [];
                var sb = new StringBuilder();
                sb.Append(string.Join(",", list.Select(r => $"{{\"seq\":{r.Seq},\"whenMs\":1795600000000,\"cells\":[1795600000000,1234567,0,\"Text\",1200,{JsonSerializer.Serialize(r.Text)}]}}")));
                long last = messages && rows is not null ? rows.Count : 0;
                return new(EngineStatus.Ok, "", $"{{\"generation\":1,\"firstSeq\":{(last > 0 ? 1 : 0)},\"lastSeq\":{last},\"rows\":[{sb}]}}");
            };
        });
        rig.Init();
        rig.Engine.Emit(new EngineEvent(EngineEventType.SampleRateChanged, "core", "{\"sampleRate\":1024000}")); // the band is 1.024 MHz wide
        rig.Complete(rig.Main.Decoders.RefreshAsync());
        return rig;
    }

    private static void Pump(MainRig rig, Func<bool> cond, string what, CancellationToken ct) => Bounded.Wait(() =>
    {
        rig.Ui.RunAll();
        return cond();
    }, Bounded.Io, what, ct);

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CardsOnlyForLoadedModulesAndLoadingSendsNothing()
    {
        using MainRig rig = Rig(TestContext);
        CollectionAssert.AreEqual((string[])[Pager], rig.Main.Decoders.Cards.Select(c => c.Instance).ToArray(), "no Meteor or VOR module loaded");
        DecoderCardViewModel card = rig.Main.Decoders.Cards[0];
        Assert.AreEqual("Pager decoder", card.Title);
        StringAssert.StartsWith(card.Summary, "Shows the short text and number messages");
        Assert.AreEqual("Turn on", card.ToggleText);
        Assert.IsFalse(card.IsOn);
        Assert.AreEqual(0, rig.Engine.Calls.Count(c => c.StartsWith("EnableInstanceAsync", StringComparison.Ordinal) || c.StartsWith("SetVfoOffsetAsync", StringComparison.Ordinal)
            || (c.StartsWith("SetValue", StringComparison.Ordinal) && c.Contains(Pager, StringComparison.Ordinal))), string.Join(" | ", rig.Engine.Calls));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void TurnOnEnablesTunesAndLabels()
    {
        using MainRig rig = Rig(TestContext);
        DecodersViewModel d = rig.Main.Decoders;
        d.Dialogs = new FakeDialogs(true);
        rig.Complete(rig.Main.TuneAsync(100_100_000)); // the radio snaps to 100 kHz
        rig.Engine.ClearCalls();
        Assert.IsTrue(rig.Complete(d.TurnOnAsync(d.Cards[0])));
        string[] calls = [.. rig.Engine.Calls.Where(c => c.StartsWith("EnableInstanceAsync", StringComparison.Ordinal) || c.StartsWith("SetVfoOffsetAsync", StringComparison.Ordinal))];
        CollectionAssert.AreEqual((string[])["EnableInstanceAsync(Pager Decoder, 1)", "SetVfoOffsetAsync(Pager Decoder, 100000)"], calls, "enable, then move (never zse_tune_vfo)");
        Assert.AreEqual(0, rig.Engine.CountCalls("TuneVfoAsync"));
        Assert.AreEqual("Pager", rig.Waterfall.VfoLabels[Pager], "then the chip label");
        Assert.IsTrue(d.Cards[0].IsOn);
        Assert.AreEqual("Turn off", d.Cards[0].ToggleText);
        Pump(rig, () => d.Pane.Tab(Pager) is not null, "the pane tab", TestContext.CancellationToken);
        Assert.IsTrue(d.Pane.IsVisible);
        Assert.AreEqual("Radio", rig.Main.SelectedVfo?.Name, "a decoder VFO never becomes the selected one (I3)");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void TurnOnSkipsTuneWhenRadioOutOfBand()
    {
        using MainRig rig = Rig(TestContext);
        DecodersViewModel d = rig.Main.Decoders;
        d.Dialogs = new FakeDialogs(true);
        rig.Engine.Emit(new EngineEvent(EngineEventType.SampleRateChanged, "core", "{\"sampleRate\":1000000}")); // the band is ±500 kHz
        rig.Complete(rig.Main.TuneAsync(100_500_000)); // at the edge: a 12.5 kHz passband would cross it
        rig.Engine.ClearCalls();
        Assert.IsTrue(rig.Complete(d.TurnOnAsync(d.Cards[0])));
        Assert.AreEqual(0, rig.Engine.CountCalls("SetVfoOffsetAsync"));
        Assert.AreEqual(1, rig.Engine.CountCalls("EnableInstanceAsync"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void PagerNoticeDeclinedStaysOffAndAcceptedOnce()
    {
        using MainRig rig = Rig(TestContext);
        DecodersViewModel d = rig.Main.Decoders;
        var no = new FakeDialogs(false);
        d.Dialogs = no;
        Assert.IsFalse(rig.Complete(d.TurnOnAsync(d.Cards[0])));
        Assert.AreEqual(1, no.Shown);
        Assert.AreEqual(0, rig.Engine.CountCalls("EnableInstanceAsync"), "Cancel sends nothing");
        Assert.IsFalse(rig.Store.Current.PagerNoticeAccepted);

        var yes = new FakeDialogs(true);
        d.Dialogs = yes;
        Assert.IsTrue(rig.Complete(d.TurnOnAsync(d.Cards[0])));
        Assert.IsTrue(rig.Store.Current.PagerNoticeAccepted);
        rig.Complete(d.TurnOffAsync(d.Cards[0]));
        Assert.IsTrue(rig.Complete(d.TurnOnAsync(d.Cards[0])));
        Assert.AreEqual(1, yes.Shown, "the second turn-on shows no notice");

        d.Dialogs = null;
        rig.Complete(d.TurnOffAsync(d.Cards[0]));
        rig.Store.Update(s => s.PagerNoticeAccepted = false);
        Assert.IsFalse(rig.Complete(d.TurnOnAsync(d.Cards[0])), "no dialog service: never on without the notice");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void TurnOffClearsSensitiveRowsThenDisables()
    {
        var rows = new List<string> { "SYNTHETIC TEST 1" };
        using MainRig rig = Rig(TestContext, rows);
        DecodersViewModel d = rig.Main.Decoders;
        rig.Store.Update(s => s.PagerNoticeAccepted = true);
        Assert.IsTrue(rig.Complete(d.TurnOnAsync(d.Cards[0])));
        Pump(rig, () => d.Pane.Tab(Pager)?.Table("messages")?.Rows.Count == 1, "the row", TestContext.CancellationToken);
        DecoderTableViewModel table = d.Pane.Tab(Pager)!.Table("messages")!;
        bool? clearedBeforeDisable = null;
        table.Rows.CollectionChanged += (_, _) => clearedBeforeDisable ??= rig.Engine.CountCalls("EnableInstanceAsync") == 1; // the first clear
        rig.Complete(d.TurnOffAsync(d.Cards[0]));
        Assert.IsTrue(table.IsEmpty);
        Assert.IsTrue(clearedBeforeDisable == true, "cleared before the disable call");
        Assert.IsFalse(d.Pane.IsVisible, "the tab goes");
        Assert.IsFalse(d.Cards[0].IsOn);
        Assert.AreEqual("EnableInstanceAsync(Pager Decoder, 0)", rig.Engine.Calls.Last(c => c.StartsWith("EnableInstanceAsync", StringComparison.Ordinal)));
    }

    /// <summary>Ruling B3: the last message the decoder held when the source stopped still reaches the table, with no doorbell.</summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void LastMessageFetchedAfterSourceStop()
    {
        var rows = new List<string>();
        using MainRig rig = Rig(TestContext, rows);
        DecodersViewModel d = rig.Main.Decoders;
        rig.Store.Update(s => s.PagerNoticeAccepted = true);
        Assert.IsTrue(rig.Complete(d.TurnOnAsync(d.Cards[0])));
        Pump(rig, () => d.Pane.Tab(Pager)?.Table("messages") is not null, "the tab", TestContext.CancellationToken);
        rows.Add("SYNTHETIC LAST"); // decoded just before the stop; its outSeq doorbell was throttled away
        rig.Engine.Emit(new EngineEvent(EngineEventType.SourceStopped, "File", "{}"));
        Pump(rig, () => d.Pane.Tab(Pager)!.Table("messages")!.Rows.Any(r => r.Cells[5] == "SYNTHETIC LAST"), "the last message", TestContext.CancellationToken);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FollowThrottledToFourPerSecond()
    {
        using MainRig rig = Rig(TestContext);
        DecodersViewModel d = rig.Main.Decoders;
        rig.Store.Update(s => s.PagerNoticeAccepted = true);
        Assert.IsTrue(rig.Complete(d.TurnOnAsync(d.Cards[0])));
        rig.Engine.ClearCalls();
        double hz = 100_000_000;
        for (int i = 0; i < 40; i++)
        {
            hz = 100_000_000 + (((i % 4) + 1) * 100_000); // a new frequency each time (the radio snaps to 100 kHz)
            rig.Complete(rig.Main.TuneAsync(hz));
            rig.Time.Advance(TimeSpan.FromMilliseconds(25));
            rig.Ui.RunAll();
        }

        rig.Time.Advance(TimeSpan.FromMilliseconds(300));
        rig.Ui.RunAll();
        string[] moves = [.. rig.Engine.Calls.Where(c => c.StartsWith("SetVfoOffsetAsync", StringComparison.Ordinal))];
        Assert.IsLessThanOrEqualTo(5, moves.Length, string.Join(" | ", moves));
        Assert.AreEqual("SetVfoOffsetAsync(Pager Decoder, 400000)", moves[^1], "the last move is the final frequency");
        Assert.IsTrue(rig.Store.Current.DecodersFollowRadio, "its own moves never stop following");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ManualDragStopsFollowing()
    {
        using MainRig rig = Rig(TestContext);
        DecodersViewModel d = rig.Main.Decoders;
        rig.Store.Update(s => s.PagerNoticeAccepted = true);
        Assert.IsTrue(rig.Complete(d.TurnOnAsync(d.Cards[0])));
        rig.Ui.RunAll();
        Assert.IsTrue(rig.Complete(rig.Engine.SetVfoOffsetAsync(Pager, -250_000)).Ok); // as a drag of its chip does
        Assert.IsFalse(rig.Store.Current.DecodersFollowRadio);
        Assert.AreEqual("false", rig.Catalog.ValueOf(new SettingId(AppDecodersSchema.Owner, AppDecodersSchema.FollowRadioKey)).GetRawText());
        ShellNotification n = rig.Main.Notifications.Visible.Single(x => x.Id == DecodersViewModel.FollowStoppedId);
        Assert.AreEqual("Decoders stopped following the radio because you moved one. Turn it back on in the Decoders settings.", n.Message);

        rig.Engine.ClearCalls();
        rig.Complete(rig.Main.TuneAsync(100_100_000));
        rig.Time.Advance(TimeSpan.FromSeconds(1));
        rig.Ui.RunAll();
        Assert.AreEqual(0, rig.Engine.CountCalls("SetVfoOffsetAsync"), "no longer following");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void OutOfBandStatus()
    {
        using MainRig rig = Rig(TestContext);
        DecodersViewModel d = rig.Main.Decoders;
        rig.Store.Update(s => s.PagerNoticeAccepted = true);
        Assert.IsTrue(rig.Complete(d.TurnOnAsync(d.Cards[0])));
        const string sentence = "The decoder's frequency is outside what the radio is receiving.";
        rig.Engine.Emit(new EngineEvent(EngineEventType.Telemetry, Pager, "{\"owner\":\"Pager Decoder\",\"key\":\"state\",\"value\":\"outOfBand\"}"));
        rig.Engine.Emit(new EngineEvent(EngineEventType.Telemetry, Pager, "{\"owner\":\"Pager Decoder\",\"key\":\"status\",\"value\":" + JsonSerializer.Serialize(sentence) + "}"));
        Assert.AreEqual(DecoderState.OutOfBand, d.Cards[0].State);
        Assert.AreEqual(sentence, d.Cards[0].Status);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void PaletteOffersTurnOnAndOff()
    {
        using MainRig rig = Rig(TestContext);
        DecodersViewModel d = rig.Main.Decoders;
        rig.Store.Update(s => s.PagerNoticeAccepted = true);
        Assert.AreEqual("Turn on the pager decoder", d.PaletteActions().Single().Title);
        rig.Complete(d.PaletteActions().Single().Execute());
        Assert.IsTrue(d.Cards[0].IsOn);
        Assert.AreEqual("Turn off the pager decoder", d.PaletteActions().Single().Title);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void DecoderVfoIgnoredForStationLabelAndSelection()
    {
        var t = new VfoTracker();
        t.Replace("[{\"name\":\"Pager Decoder\",\"offsetHz\":0,\"bandwidthHz\":12500,\"minBw\":12500,\"maxBw\":12500,\"snapInterval\":1,\"reference\":1,\"bandwidthLocked\":true,\"selected\":false,\"selectable\":false}," +
            "{\"name\":\"Radio\",\"offsetHz\":0,\"bandwidthHz\":200000,\"minBw\":1000,\"maxBw\":250000,\"snapInterval\":100000,\"reference\":1,\"bandwidthLocked\":false,\"selected\":false}]");
        Assert.AreEqual("Radio", t.Selected?.Name, "the fallback skips a decoder's VFO (I3)");
        Assert.IsFalse(t.All["Pager Decoder"].Selectable);

        using MainRig rig = Rig(TestContext);
        rig.Store.Update(s => s.PagerNoticeAccepted = true);
        rig.Complete(rig.Main.Decoders.TurnOnAsync(rig.Main.Decoders.Cards[0]));
        Assert.AreEqual("Radio", rig.Main.SelectedVfo?.Name);
        Assert.AreEqual(100_000_000d, rig.Main.TunedHz, "the station label and Radio section follow the radio, not the decoder");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void PresetOnlyOffersTheDecoder()
    {
        PresetCatalog presets = PresetCatalog.Load(Path.Combine(TestPaths.RepoRoot, "presets"), TestPaths.NewTempDir("p"), _ => { });
        Preset pagers = presets.Get("pagers")!;
        Assert.AreEqual("pager_decoder", pagers.Decoder);
        StringAssert.Contains(pagers.Note, "against the law");
        Assert.IsNull(presets.Get("weather-satellites")!.Decoder, "Meteor is 4b");
        Preset vor = presets.Get("vor-beacons")!;
        Assert.AreEqual(("vor_receiver", "AM", 25_000d), (vor.Decoder, vor.Mode, vor.BandwidthHz));
        Assert.IsTrue(vor.Covers(108_000_000, "NZ") && vor.Covers(117_950_000, "NZ") && !vor.Covers(118_000_000, "NZ"));
        StringAssert.Contains(presets.Get("weather-satellites")!.Note, "2025");

        using var pr = new PresetRig(TestContext, "NZ", e => e.Instances[Pager] = ("pager_decoder", false));
        pr.Run(pr.Main.Main.Decoders.RefreshAsync);
        PresetResult r = pr.Apply(pagers);
        Assert.AreEqual("pager_decoder", r.OfferDecoder);
        Assert.AreEqual(0, pr.Main.Engine.CountCalls("EnableInstanceAsync"), "a preset never turns a decoder on (P10)");
        pr.Main.Main.Decoders.Offer(r.OfferDecoder);
        Assert.IsTrue(pr.Main.Main.Decoders.Cards[0].OfferedByPreset);
        Assert.AreEqual("Turn on the pager decoder", pr.Main.Main.Decoders.Cards[0].OfferText);

        var logs = new List<string>();
        string json = File.ReadAllText(Path.Combine(TestPaths.RepoRoot, "presets", "pagers.json")).Replace("pager_decoder", "flex_decoder", StringComparison.Ordinal)
            .Replace("\"pagers\"", "\"my-pagers\"", StringComparison.Ordinal);
        string dir = TestPaths.NewTempDir("user-presets");
        File.WriteAllText(Path.Combine(dir, "mine.json"), json);
        Preset mine = PresetCatalog.Load("", dir, logs.Add).Get("my-pagers")!;
        Assert.IsNull(mine.Decoder, "an unknown decoder is ignored");
        Assert.IsTrue(logs.Exists(l => l.Contains("flex_decoder", StringComparison.Ordinal)), string.Join(" | ", logs));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AppDecodersSchemaFullHelpAdvancedAndInTheSection()
    {
        var current = new Storage.AppSettings();
        (IReadOnlyList<SettingDescriptor> s, IReadOnlyDictionary<string, JsonElement> v) = AppDecodersSchema.Build(current);
        SettingDescriptor follow = s.Single();
        Assert.AreEqual(Tier.Advanced, follow.Tier);
        Assert.IsFalse(string.IsNullOrEmpty(follow.Help.Short));
        Assert.IsFalse(string.IsNullOrEmpty(follow.Help.Detail));
        Assert.IsFalse(string.IsNullOrEmpty(follow.Help.Effect));
        Assert.IsFalse(string.IsNullOrEmpty(follow.Help.WhenToChange));
        Assert.AreEqual("true", v[AppDecodersSchema.FollowRadioKey].GetRawText());
        var ctx = new SectionContext("File", new HashSet<string> { "Radio" });
        Assert.AreEqual(SectionIds.Decoders, SectionMapper.Map(follow, ctx));
        Assert.AreEqual(SectionIds.Decoders, SectionMapper.Map(follow with { Id = new SettingId(Pager, "baud") }, ctx), "a decoder's own rows sit in its card");
        Assert.IsTrue(SectionIds.AlwaysShown(SectionIds.Decoders));

        var hostile = new Storage.AppSettings { DecoderPaneHeight = 1e9, PagerNoticeAccepted = true, DecodersFollowRadio = false };
        hostile.Sanitize();
        Assert.AreEqual(600d, hostile.DecoderPaneHeight);
        Assert.IsTrue(hostile.PagerNoticeAccepted);
        Assert.IsFalse(hostile.DecodersFollowRadio);
    }
}
