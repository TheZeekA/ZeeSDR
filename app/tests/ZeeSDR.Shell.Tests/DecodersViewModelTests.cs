// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text;
using System.Text.Json;
using ZeeSDR.Shell.Decoders;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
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

        public bool? Answer { get; set; } = answer;

        public Task<bool> ConfirmRemoveReceiverAsync(string name, string usedBy) => Task.FromResult(Answer == true);

        public int AprsShown { get; private set; }

        public Task<bool?> ShowPagerNoticeAsync()
        {
            Shown++;
            return Task.FromResult(Answer);
        }

        public Task<bool?> ShowAprsNoticeAsync()
        {
            AprsShown++;
            return Task.FromResult(Answer);
        }
    }

    private const string Aprs = "APRS Decoder";

    /// <summary>
    /// A started rig whose engine has the pager decoder (off), speaking protocol 1 with scripted rows; with
    /// <paramref name="newDecoders"/> also the Meteor, SSTV and APRS decoders (off, the pager's description stands in for theirs).
    /// </summary>
    private static MainRig Rig(TestContext tc, List<string>? rows = null, bool newDecoders = false)
    {
        var rig = new MainRig(tc, e =>
        {
            e.Instances[Pager] = ("pager_decoder", false);
            if (newDecoders)
            {
                foreach ((string name, string module) in new[] { ("Meteor Decoder", "meteor_demodulator"), ("SSTV Decoder", "sstv_decoder"), (Aprs, "aprs_decoder") })
                {
                    e.Instances[name] = (module, false);
                    e.Methods[(name, "describe")] = _ => new(EngineStatus.Ok, "", DecoderProtocolTests.Fixture("describe-pager.json"));
                }
            }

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
    public void AprsNoticeDeclinedStaysOff()
    {
        using MainRig rig = Rig(TestContext, newDecoders: true);
        DecodersViewModel d = rig.Main.Decoders;
        DecoderCardViewModel aprs = d.Card(Aprs)!;
        var no = new FakeDialogs(false);
        d.Dialogs = no;
        Assert.IsFalse(rig.Complete(d.TurnOnAsync(aprs)));
        Assert.AreEqual((1, 0), (no.AprsShown, no.Shown), "the APRS notice, not the pager one");
        Assert.AreEqual(0, rig.Engine.CountCalls("EnableInstanceAsync"), "Cancel sends nothing");
        Assert.IsFalse(rig.Store.Current.AprsNoticeAccepted);

        // a pager notice accepted earlier does not stand in for the APRS one
        rig.Store.Update(s => s.PagerNoticeAccepted = true);
        Assert.IsFalse(rig.Complete(d.TurnOnAsync(aprs)));
        Assert.AreEqual(2, no.AprsShown);

        var yes = new FakeDialogs(true);
        d.Dialogs = yes;
        Assert.IsTrue(rig.Complete(d.TurnOnAsync(aprs)));
        Assert.IsTrue(rig.Store.Current.AprsNoticeAccepted);
        rig.Complete(d.TurnOffAsync(aprs));
        Assert.IsTrue(rig.Complete(d.TurnOnAsync(aprs)));
        Assert.AreEqual(1, yes.AprsShown, "the second turn-on shows no notice");

        // no dialog service: never on without the notice
        d.Dialogs = null;
        rig.Complete(d.TurnOffAsync(aprs));
        rig.Store.Update(s => s.AprsNoticeAccepted = false);
        Assert.IsFalse(rig.Complete(d.TurnOnAsync(aprs)));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AprsSelfTestAcceptanceIsNeverSaved()
    {
        using MainRig rig = Rig(TestContext, newDecoders: true);
        DecodersViewModel d = rig.Main.Decoders;
        var dialogs = new FakeDialogs(false);
        d.Dialogs = dialogs;
        d.AcceptNoticeForSelfTest();
        Assert.IsTrue(rig.Complete(d.TurnOnAsync(d.Card(Aprs)!)), "the self-test stands in for the notice");
        Assert.AreEqual(0, dialogs.AprsShown);
        Assert.IsFalse(rig.Store.Current.AprsNoticeAccepted, "nothing is saved");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NewDecoderCardsCarryTheirCopy()
    {
        using MainRig rig = Rig(TestContext, newDecoders: true);
        DecodersViewModel d = rig.Main.Decoders;
        CollectionAssert.AreEqual((string[])[Pager, "Meteor Decoder", "SSTV Decoder", Aprs], d.Cards.Select(c => c.Instance).ToArray());

        DecoderCardViewModel meteor = d.Card("Meteor Decoder")!;
        Assert.AreEqual("Weather satellite pictures", meteor.Title);
        Assert.AreEqual("Experimental. Turns the 72 000 symbols-a-second LRPT signal of a passing Russian Meteor-M weather satellite into a picture of the clouds below it.", meteor.Summary);
        StringAssert.StartsWith(meteor.Badge, "Experimental", "the card stays Experimental until a real pass works");
        StringAssert.Contains(meteor.HelpText, "No picture is normal on a low pass");
        StringAssert.Contains(meteor.HelpText, "pass-prediction website");
        StringAssert.Contains(meteor.HelpText, "turn the decoder on a few minutes before, and leave it");
        Assert.IsNull(meteor.InfoText);

        DecoderCardViewModel sstv = d.Card("SSTV Decoder")!;
        Assert.AreEqual("Receives still pictures that the International Space Station sends by radio during special events.", sstv.Summary);
        Assert.IsNull(sstv.Badge);
        StringAssert.Contains(sstv.InfoText, "Pictures from other stations may show people");
        StringAssert.Contains(sstv.HelpText, "slow-scan television");
        StringAssert.Contains(sstv.HelpText, "145.800 MHz");

        DecoderCardViewModel aprs = d.Card(Aprs)!;
        Assert.AreEqual("Shows the positions and short messages that amateur radio operators broadcast on the APRS channel for their country (144.390 MHz in North America, 144.800 MHz in Europe, 144.575 MHz in New Zealand).", aprs.Summary);
        Assert.IsNull(aprs.Badge);
        StringAssert.Contains(aprs.HelpText, "a ham radio system that broadcasts positions and short messages");
        StringAssert.Contains(aprs.HelpText, "can't be copied or saved");

        DecoderCardViewModel pager = d.Card(Pager)!;
        Assert.IsTrue(pager.Badge is null && pager.InfoText is null && pager.HelpText is null, "the pager card is unchanged");
        Assert.AreEqual(0, rig.Engine.CountCalls("EnableInstanceAsync"), "showing cards turns nothing on");
        Assert.AreEqual("sstv_decoder", DecoderCatalog.ByInstance("SSTV Decoder")!.Module);
        Assert.AreEqual("iss-sstv", DecoderCatalog.ByModule("sstv_decoder")!.PresetId);
        Assert.AreEqual("aprs", DecoderCatalog.ByModule("aprs_decoder")!.PresetId);
        Assert.IsNull(DecoderCatalog.ByModule("meteor_demodulator")!.PresetId, "no weather-satellite preset (owner ruling)");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AprsNoticeCopyIsThePlansWording()
    {
        HelpPack h = HelpPack.Embedded;
        Assert.AreEqual("I understand", h.Text(HelpKeys.AprsNoticeAccept));
        Assert.AreEqual("Cancel", h.Text(HelpKeys.AprsNoticeCancel));
        string body = h.Text(HelpKeys.AprsNoticeBody);
        StringAssert.StartsWith(body, "APRS is a radio system that hobbyists use to broadcast their position and short messages.");
        StringAssert.EndsWith(body, "Please don't pass on messages or locations you pick up.");
        StringAssert.Contains(body, "never saves it");
        Assert.AreEqual("Pager messages are private.", h.Text(HelpKeys.PagerNoticeBody)[..27], "the pager wording is the 4a wording");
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
    public void MoveIntervalIsFourPerSecond()
    {
        Assert.AreEqual(4, (int)(TimeSpan.FromSeconds(1) / DecoderFollower.MoveInterval));
    }

    /// <summary>Review I-1: the engine's enable events arrive after the call returned (and after the turn-on move): following stays on.</summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void LateEnableEventsAreAFirstSightNotAMove()
    {
        using MainRig rig = Rig(TestContext);
        DecodersViewModel d = rig.Main.Decoders;
        rig.Store.Update(s => s.PagerNoticeAccepted = true);
        rig.Complete(rig.Main.TuneAsync(100_200_000));
        rig.Engine.DeferEnableEvents = true;
        Assert.IsTrue(rig.Complete(d.TurnOnAsync(d.Cards[0])));
        rig.Engine.FlushDeferred(); // the VFO appears at the centre, not where the turn-on asked
        rig.Ui.RunAll();
        Assert.IsTrue(rig.Store.Current.DecodersFollowRadio, "turning a decoder on never stops following by itself: " + string.Join(" | ", rig.Engine.Calls.TakeLast(8)));
        Assert.IsFalse(rig.Main.Notifications.Visible.Any(n => n.Id == DecodersViewModel.FollowStoppedId));
    }

    /// <summary>Review I-2: a VFO update with the offset unchanged (a move still pending) is not a move by the user.</summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void UnchangedOffsetWhilePendingIsNotAMove()
    {
        using MainRig rig = Rig(TestContext);
        DecodersViewModel d = rig.Main.Decoders;
        rig.Store.Update(s => s.PagerNoticeAccepted = true);
        Assert.IsTrue(rig.Complete(d.TurnOnAsync(d.Cards[0])));
        rig.Ui.RunAll();
        double offset = rig.Main.AllVfos[Pager].OffsetHz;
        rig.Engine.FailNext("SetVfoOffsetAsync", EngineStatus.Ok, ""); // the follower's next move is "sent" but not applied yet
        rig.Complete(rig.Main.TuneAsync(100_300_000));
        rig.Time.Advance(TimeSpan.FromSeconds(1));
        rig.Ui.RunAll();
        rig.Engine.Emit(new EngineEvent(EngineEventType.VfoChanged, Pager,
            "{\"name\":\"Pager Decoder\",\"offsetHz\":" + offset.ToString("R", System.Globalization.CultureInfo.InvariantCulture) +
            ",\"bandwidthHz\":12500,\"minBw\":12500,\"maxBw\":12500,\"snapInterval\":1,\"reference\":1,\"bandwidthLocked\":true,\"selected\":false,\"selectable\":false}"));
        Assert.IsTrue(rig.Store.Current.DecodersFollowRadio);
    }

    /// <summary>Review I-3: the band is the rate after decimation; a move past it is skipped.</summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void BandFollowsDecimation()
    {
        using MainRig rig = Rig(TestContext);
        DecodersViewModel d = rig.Main.Decoders;
        rig.Engine.Emit(new EngineEvent(EngineEventType.SampleRateChanged, "core", "{\"sampleRate\":2048000,\"effectiveSampleRate\":512000}"));
        Assert.AreEqual(512_000d, rig.Main.BandHz);
        rig.Store.Update(s => s.PagerNoticeAccepted = true);
        rig.Complete(rig.Main.TuneAsync(100_300_000)); // 300 kHz up: inside the source's band, outside the decimated one
        rig.Engine.ClearCalls();
        Assert.IsTrue(rig.Complete(d.TurnOnAsync(d.Cards[0])));
        Assert.AreEqual(0, rig.Engine.CountCalls("SetVfoOffsetAsync"));
    }

    /// <summary>Ruling I5: the self-test's acceptance works for the run only and is never saved.</summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AcceptNoticeForSelfTestIsNeverSaved()
    {
        using MainRig rig = Rig(TestContext);
        DecodersViewModel d = rig.Main.Decoders;
        d.AcceptNoticeForSelfTest();
        Assert.IsTrue(rig.Complete(d.TurnOnAsync(d.Cards[0])), "no dialog needed for the run");
        Assert.IsFalse(rig.Store.Current.PagerNoticeAccepted);
    }

    /// <summary>Review M-6: a pager decoder found on without the notice ever accepted is turned off, not shown.</summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void PagerFoundOnWithoutNoticeIsTurnedOff()
    {
        using MainRig rig = Rig(TestContext);
        rig.Engine.Instances[Pager] = ("pager_decoder", true);
        rig.Complete(rig.Main.Decoders.RefreshAsync());
        Assert.IsFalse(rig.Main.Decoders.Cards[0].IsOn);
        Assert.AreEqual("EnableInstanceAsync(Pager Decoder, 0)", rig.Engine.Calls.Last(c => c.StartsWith("EnableInstanceAsync", StringComparison.Ordinal)));
        Assert.IsFalse(rig.Main.Decoders.Pane.IsVisible);
    }

    /// <summary>Review M-8 and M-10: a refused disable keeps the card on with a sentence; a busy dialog gate says why.</summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RefusedDisableKeepsCardOnAndBusyDialogExplains()
    {
        using MainRig rig = Rig(TestContext);
        DecodersViewModel d = rig.Main.Decoders;
        var busy = new FakeDialogs(true) { Answer = null };
        d.Dialogs = busy;
        Assert.IsFalse(rig.Complete(d.TurnOnAsync(d.Cards[0])));
        Assert.AreEqual("Close the other window first, then turn the decoder on again.", d.Cards[0].Error);

        rig.Store.Update(s => s.PagerNoticeAccepted = true);
        Assert.IsTrue(rig.Complete(d.TurnOnAsync(d.Cards[0])));
        rig.Engine.FailNext("EnableInstanceAsync", EngineStatus.Rejected, "");
        rig.Complete(d.TurnOffAsync(d.Cards[0]));
        Assert.IsTrue(d.Cards[0].IsOn, "still on in the engine");
        StringAssert.StartsWith(d.Cards[0].Error, "The decoder couldn't be turned off.");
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

    /// <summary>
    /// Owner bug (0.2.0-beta.5): "Start Scanner after VOR: the compass stays and the scanner doesn't work". A decoder follows
    /// the radio, and a scan moves it all the time: when a scan starts the decoders are turned off (their pane goes), and
    /// the status bar says so.
    /// </summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ScanStartTurnsDecodersOff()
    {
        using MainRig rig = Rig(TestContext);
        DecodersViewModel d = rig.Main.Decoders;
        d.Dialogs = new FakeDialogs(true);
        Assert.IsTrue(rig.Complete(d.TurnOnAsync(d.Cards[0])));
        rig.Engine.ClearCalls();

        rig.Engine.Emit(new EngineEvent(EngineEventType.Telemetry, "Scanner", "{\"key\":\"state\",\"value\":\"scanning\"}"));
        Pump(rig, () => !d.Cards[0].IsOn, "the decoder off", TestContext.CancellationToken);
        CollectionAssert.Contains(rig.Engine.Calls.ToList(), "EnableInstanceAsync(Pager Decoder, 0)");
        Assert.AreEqual("The decoders were turned off so the scan can move the radio.", rig.Main.Status.Message);
        Assert.IsFalse(d.Pane.IsVisible, "the pane goes with it");

        rig.Engine.ClearCalls();
        rig.Engine.Emit(new EngineEvent(EngineEventType.Telemetry, "Scanner", "{\"key\":\"state\",\"value\":\"listening\"}"));
        rig.Ui.RunAll();
        Assert.AreEqual(0, rig.Engine.CountCalls("EnableInstanceAsync"), "nothing more to turn off");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AnotherPresetTurnsTheDecoderOff()
    {
        using MainRig rig = Rig(TestContext);
        DecodersViewModel d = rig.Main.Decoders;
        d.Dialogs = new FakeDialogs(true);
        Assert.IsTrue(rig.Complete(d.TurnOnAsync(d.Cards[0])));

        Assert.AreEqual(0, rig.Complete(d.TurnOffAllExceptAsync("pager_decoder")), "the preset's own decoder stays on");
        Assert.IsTrue(d.Cards[0].IsOn);
        Assert.AreEqual(1, rig.Complete(d.TurnOffAllExceptAsync(null)));
        Assert.IsFalse(d.Cards[0].IsOn);
        Assert.AreEqual("The pager decoder was turned off: it isn't part of this preset.", rig.Main.Status.Message);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void PresetOfferIsANotificationWithATurnOnButton()
    {
        // Owner bug (0.2.0-beta.2): the offer was only a button on a card in the Decoders section, which starts collapsed.
        using MainRig rig = Rig(TestContext);
        DecodersViewModel d = rig.Main.Decoders;
        d.Dialogs = new FakeDialogs(true);
        d.ShowOffer("pager_decoder");
        ShellNotification n = rig.Main.Notifications.Visible.Single(x => x.Id == DecodersViewModel.OfferNotificationId);
        Assert.AreEqual("Turn on the pager decoder?", n.Title);
        StringAssert.EndsWith(n.Message, "Press Start first: the decoder listens while the radio runs.", "stopped: says what to do");
        Assert.AreEqual("Turn on the pager decoder", n.Actions.Single().Label);
        Assert.IsTrue(d.Cards[0].OfferedByPreset, "the card offers it too");

        rig.Complete(n.Actions.Single().Execute());
        Assert.IsTrue(d.Cards[0].IsOn, "through the pager notice (accepted here)");
        Assert.IsFalse(rig.Main.Notifications.Visible.Any(x => x.Id == DecodersViewModel.OfferNotificationId), "the offer goes once it is on");

        rig.Start();
        d.ShowOffer("pager_decoder");
        Assert.IsFalse(rig.Main.Notifications.Visible.Any(x => x.Id == DecodersViewModel.OfferNotificationId), "nothing to offer: it is on");
        d.ShowOffer(null);
        d.ShowOffer("meteor_decoder");
        Assert.IsFalse(rig.Main.Notifications.Visible.Any(x => x.Id == DecodersViewModel.OfferNotificationId), "no such decoder here");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NoticeShownBeforeDecoderWithNotice()
    {
        // Phase 4c: Tune and start only offers the APRS decoder; the first-use notice still comes before it is turned on.
        using MainRig rig = Rig(TestContext, newDecoders: true);
        var dialogs = new FakeDialogs(true);
        rig.Main.Decoders.Dialogs = dialogs;
        var radio = new ZeeSDR.Shell.Satellites.MainSatelliteRadio(rig.Main, rig.Engine, () => null, () => null);
        try
        {
            radio.OfferDecoder("aprs_decoder");

            ShellNotification n = rig.Main.Notifications.Visible.Single(x => x.Id == DecodersViewModel.OfferNotificationId);
            DecoderCardViewModel card = rig.Main.Decoders.Cards.Single(c => c.Info.Module == "aprs_decoder");
            Assert.IsFalse(card.IsOn, "offered, not turned on");
            Assert.AreEqual(0, dialogs.AprsShown, "no notice until the user presses Turn on");
            Assert.AreEqual(0, rig.Engine.Calls.Count(c => c.StartsWith("EnableInstanceAsync", StringComparison.Ordinal)));

            rig.Complete(n.Actions.Single().Execute());

            Assert.AreEqual(1, dialogs.AprsShown, "the APRS notice came first");
            Assert.IsTrue(card.IsOn);
        }
        finally
        {
            radio.Detach();
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void PresetOfferWhileRunningSaysNoStart()
    {
        using MainRig rig = Rig(TestContext);
        rig.Start();
        rig.Main.Decoders.ShowOffer("pager_decoder");
        ShellNotification n = rig.Main.Notifications.Visible.Single(x => x.Id == DecodersViewModel.OfferNotificationId);
        Assert.IsFalse(n.Message.Contains("Press Start", StringComparison.Ordinal), n.Message);
        StringAssert.StartsWith(n.Message, "Shows the short text and number messages");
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
        Preset vor = presets.Get("vor-beacons")!;
        Assert.AreEqual(("vor_receiver", "AM", 15_000d), (vor.Decoder, vor.Mode, vor.BandwidthHz)); // AM allows up to 15 kHz
        Assert.IsTrue(vor.Covers(108_000_000, "NZ") && vor.Covers(117_950_000, "NZ") && !vor.Covers(118_000_000, "NZ"));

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
        CollectionAssert.AreEqual((string[])[AppDecodersSchema.FollowRadioKey, AppDecodersSchema.AutoSaveKey, AppDecodersSchema.PicturesFolderKey],
            s.Select(d => d.Id.Key).ToArray(), "followRadio, then the two picture settings (Phase 4b)");
        foreach (SettingDescriptor d in s)
        {
            Assert.AreEqual(Tier.Advanced, d.Tier, d.Id.ToString());
            Assert.IsFalse(string.IsNullOrEmpty(d.Help.Short), d.Id.ToString());
            Assert.IsFalse(string.IsNullOrEmpty(d.Help.Detail), d.Id.ToString());
            Assert.IsFalse(string.IsNullOrEmpty(d.Help.Effect), d.Id.ToString());
            Assert.IsFalse(string.IsNullOrEmpty(d.Help.WhenToChange), d.Id.ToString());
        }

        SettingDescriptor follow = s[0];
        Assert.AreEqual(SettingType.Folder, s[2].Type);
        Assert.AreEqual("true", v[AppDecodersSchema.FollowRadioKey].GetRawText());
        Assert.AreEqual("true", v[AppDecodersSchema.AutoSaveKey].GetRawText());
        Assert.AreEqual("\"\"", v[AppDecodersSchema.PicturesFolderKey].GetRawText());
        var ctx = new SectionContext("File", new HashSet<string> { "Radio" });
        Assert.AreEqual(SectionIds.Decoders, SectionMapper.Map(follow, ctx));
        Assert.AreEqual(SectionIds.Decoders, SectionMapper.Map(follow with { Id = new SettingId(Pager, "baud") }, ctx), "a decoder's own rows sit in its card");
        Assert.IsTrue(SectionIds.AlwaysShown(SectionIds.Decoders));

        var hostile = new Storage.AppSettings { DecoderPaneHeight = 1e9, PagerNoticeAccepted = true, DecodersFollowRadio = false };
        hostile.Sanitize();
        Assert.AreEqual(600d, hostile.DecoderPaneHeight);
        Assert.IsTrue(hostile.PagerNoticeAccepted);
        Assert.IsFalse(hostile.DecodersFollowRadio);

        var badFolder = new Storage.AppSettings { PicturesFolder = "relative\\path" };
        badFolder.Sanitize();
        Assert.AreEqual("", badFolder.PicturesFolder, "a folder that can never be used is forgotten");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void PictureSettingsAreCheckedAndSaved()
    {
        using MainRig rig = Rig(TestContext);
        AppDecodersBackend b = rig.Main.Decoders.Settings;
        EngineResult r = default;
        var folder = new SettingId(AppDecodersSchema.Owner, AppDecodersSchema.PicturesFolderKey);
        var auto = new SettingId(AppDecodersSchema.Owner, AppDecodersSchema.AutoSaveKey);

        b.Set(folder, "\"relative\"", x => r = x);
        Assert.AreEqual(EngineStatus.InvalidArg, r.Status);
        StringAssert.Contains(r.Message, "full path");
        Assert.AreEqual("", rig.Store.Current.PicturesFolder, "a refused folder is not saved");

        b.Set(folder, "\"D:\\\\Radio\\\\Pictures\"", x => r = x);
        Assert.IsTrue(r.Ok);
        Assert.AreEqual(@"D:\Radio\Pictures", rig.Store.Current.PicturesFolder);
        Assert.AreEqual(@"D:\Radio\Pictures", rig.Main.Decoders.Saver.Folder);
        b.Set(folder, "\"\"", x => r = x);
        Assert.AreEqual(ZeeSDR.Shell.Decoders.PictureSaver.DefaultFolder, rig.Main.Decoders.Saver.Folder, "empty is the default folder");

        Assert.IsTrue(rig.Store.Current.AutoSavePictures);
        b.Set(auto, "false", x => r = x);
        Assert.IsTrue(r.Ok);
        Assert.IsFalse(rig.Store.Current.AutoSavePictures);
        b.Set(auto, "\"yes\"", x => r = x);
        Assert.AreEqual(EngineStatus.TypeMismatch, r.Status);
        b.Set(folder, "7", x => r = x);
        Assert.AreEqual(EngineStatus.TypeMismatch, r.Status);
    }
}
