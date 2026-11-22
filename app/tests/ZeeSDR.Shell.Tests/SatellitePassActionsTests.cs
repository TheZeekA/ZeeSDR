// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.Extensions.Time.Testing;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Satellites;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Tests;

/// <summary>"Tune and start" and the Doppler follower, with a fake radio, a fake predictor and a fake clock (Phase 4c Task 9). No timer is real.</summary>
[TestClass]
public class SatellitePassActionsTests
{
    private static readonly DateTimeOffset Start = new(2026, 11, 22, 8, 0, 0, TimeSpan.Zero);
    private const double Nominal = 145_800_000;

    private sealed class Rig : IDisposable
    {
        public Rig()
        {
            Time = new FakeTimeProvider(Start);
            Radio = new FakeSatelliteRadio();
            Predictor = new FakeSatellitePredictor();
            Catalog = SatTestData.Catalog();
            Follower = new DopplerFollower(Predictor, Radio, Time, HelpPack.Current.Text);
            Ui = new QueueDispatcher();
            Actions = new PassActions(Radio, Follower, Catalog, Time, Ui, HelpPack.Current.Text);
        }

        public FakeTimeProvider Time { get; }

        public FakeSatelliteRadio Radio { get; }

        public FakeSatellitePredictor Predictor { get; }

        public SatelliteCatalog Catalog { get; }

        public DopplerFollower Follower { get; }

        public QueueDispatcher Ui { get; }

        public PassActions Actions { get; }

        public DateTime Now => Time.GetUtcNow().UtcDateTime;

        public void Dispose() => Actions.Dispose();

        public PassRowViewModel Row(int norad, TimeSpan startsIn, TimeSpan length)
        {
            SatelliteInfo info = Catalog.Get(norad)!;
            SatellitePass pass = FakeSatellitePredictor.Pass(norad, Now, startsIn, length, 50);
            return new PassRowViewModel(pass, info, info.Name, "", "", "", [], false) { Countdown = startsIn < TimeSpan.Zero ? "Overhead now" : "Rises in 4 min" };
        }

        public void Select(PassRowViewModel row, int downlinkIndex = 0)
        {
            Actions.SetPass(row);
            Actions.SelectedDownlink = Actions.Downlinks[downlinkIndex];
        }

        public void Advance(int ticks)
        {
            for (int i = 0; i < ticks; i++)
            {
                Time.Advance(DopplerFollower.Interval);
            }
        }
    }

    private static int IndexOf(SatelliteInfo s, Func<SatelliteDownlink, bool> pick) => s.Downlinks.ToList().FindIndex(d => pick(d));

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void TargetIsNominalPlusShiftNotAccumulated()
    {
        using var r = new Rig();
        double shift = 3000;
        r.Predictor.LookFunc = (_, _, _) => new LookResult(180, 30, 900, -3, shift, false);
        r.Follower.Start(25544, Nominal, r.Now.AddMinutes(10));

        r.Advance(1);
        shift = 2000;
        r.Advance(1);
        shift = -1500;
        r.Advance(1);

        CollectionAssert.AreEqual(new[] { Nominal + 3000, Nominal + 2000, Nominal - 1500 }, r.Radio.Tunes, "each target is the nominal downlink plus the current shift");
        Assert.AreEqual(DopplerState.Following, r.Follower.State);
        StringAssert.Contains(r.Follower.Status, "Doppler");
        StringAssert.Contains(r.Follower.Status, "1.5 kHz");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void TicksNeverQueueWhenCallPending()
    {
        using var r = new Rig();
        var gate = new TaskCompletionSource();
        r.Radio.TuneGate = gate.Task;
        r.Follower.Start(25544, Nominal, r.Now.AddMinutes(10));

        r.Advance(12);

        Assert.AreEqual(1, r.Radio.Tunes.Length, "ticks while a call is pending are skipped, not queued");
        gate.SetResult();
        r.Radio.TuneGate = null;
        r.Advance(1);
        Assert.AreEqual(2, r.Radio.Tunes.Length, "the next tick after the call returned runs");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void ManualRetunePausesAndResumeContinues()
    {
        using var r = new Rig();
        r.Follower.Start(25544, Nominal, r.Now.AddMinutes(10));
        r.Advance(2);
        int before = r.Radio.Tunes.Length;

        r.Radio.UserTunes(146_000_000);

        Assert.AreEqual(DopplerState.Paused, r.Follower.State);
        StringAssert.Contains(r.Follower.Status, "You changed the tuning");
        StringAssert.Contains(r.Follower.Status, "Resume?");
        r.Advance(8);
        Assert.AreEqual(before, r.Radio.Tunes.Length, "paused: the service never fights the user");

        r.Follower.Resume();
        r.Advance(1);
        Assert.AreEqual(before + 1, r.Radio.Tunes.Length);
        Assert.AreEqual(DopplerState.Following, r.Follower.State);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void OwnEchoedTunesDoNotPause()
    {
        using var r = new Rig();
        r.Follower.Start(25544, Nominal, r.Now.AddMinutes(10));

        r.Advance(20);

        Assert.AreEqual(DopplerState.Following, r.Follower.State, "the VFO event of its own move is not a manual retune");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void StopsAtLos()
    {
        using var r = new Rig();
        r.Follower.Start(25544, Nominal, r.Now.AddSeconds(2));

        r.Advance(12);

        Assert.AreEqual(DopplerState.Off, r.Follower.State);
        StringAssert.Contains(r.Follower.Status, "pass is over");
        int calls = r.Radio.Tunes.Length;
        r.Advance(8);
        Assert.AreEqual(calls, r.Radio.Tunes.Length, "no tune after LOS");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void OutOfBandStopsWithSentence()
    {
        using var r = new Rig();
        r.Radio.LowHz = Nominal - 100;
        r.Radio.HighHz = Nominal + 100;
        r.Predictor.LookFunc = (_, _, _) => new LookResult(180, 30, 900, -3, 3500, false);
        r.Follower.Start(25544, Nominal, r.Now.AddMinutes(10));

        r.Advance(2);

        Assert.AreEqual(DopplerState.Off, r.Follower.State);
        StringAssert.Contains(r.Follower.Status, "outside what your radio can receive");
        Assert.AreEqual(0, r.Radio.Tunes.Length, "the receiver is never re-centred to chase the satellite");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void BelowHorizonWaitsThenStopsAfterSetting()
    {
        using var r = new Rig();
        double el = -10;
        r.Predictor.LookFunc = (_, _, _) => new LookResult(180, el, 900, -3, 1000, false);
        r.Follower.Start(25544, Nominal, r.Now.AddMinutes(10));

        r.Advance(3);
        Assert.AreEqual(0, r.Radio.Tunes.Length, "before it rises the radio stays where it is");
        Assert.AreEqual(DopplerState.Waiting, r.Follower.State);

        el = 20;
        r.Advance(1);
        Assert.AreEqual(1, r.Radio.Tunes.Length);

        el = -1;
        r.Advance(1);
        Assert.AreEqual(DopplerState.Off, r.Follower.State, "set below the horizon: stopped");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task StoppedRadioOrFileSourceDoesNothing()
    {
        using var r = new Rig();
        r.Select(r.Row(25544, TimeSpan.FromMinutes(-1), TimeSpan.FromMinutes(8)), IndexOf(r.Catalog.Get(25544)!, d => d.Hz == 145_800_000));

        r.Radio.IsRunning = false;
        Assert.AreEqual(TuneOutcome.Refused, await r.Actions.TuneAndStartAsync(false));
        StringAssert.Contains(r.Actions.Status, "Press Start first");

        r.Radio.IsRunning = true;
        r.Radio.IsFileSource = true;
        Assert.AreEqual(TuneOutcome.Refused, await r.Actions.TuneAndStartAsync(false));
        StringAssert.Contains(r.Actions.Status, "A recording can't follow a satellite");

        Assert.AreEqual(0, r.Radio.Tunes.Length);
        Assert.AreEqual(0, r.Radio.Modes.Count);
        Assert.IsFalse(r.Follower.IsActive);

        r.Radio.IsFileSource = false;
        r.Follower.Start(25544, Nominal, r.Now.AddMinutes(5));
        r.Radio.IsRunning = false;
        r.Advance(2);
        Assert.AreEqual(DopplerState.Off, r.Follower.State);
        StringAssert.Contains(r.Follower.Status, "radio stopped");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void CloseMidPassExitsClean()
    {
        var r = new Rig();
        var gate = new TaskCompletionSource();
        r.Radio.TuneGate = gate.Task;
        r.Follower.Start(25544, Nominal, r.Now.AddMinutes(10));
        r.Advance(2);

        r.Actions.Dispose();
        gate.SetResult();
        r.Advance(10);

        Assert.AreEqual(DopplerState.Off, r.Follower.State);
        Assert.AreEqual(1, r.Radio.Tunes.Length, "nothing tunes after close");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void RuntimeIsLightOnCpu()
    {
        using var r = new Rig();
        r.Follower.Start(25544, Nominal, r.Now.AddMinutes(10));
        r.Advance(2400 + 20); // a 10 minute pass at 4 Hz

        Assert.IsTrue(r.Radio.Tunes.Length is >= 2390 and <= 2400, $"calls were {r.Radio.Tunes.Length}");
        Assert.AreEqual(DopplerState.Off, r.Follower.State, "the pass ended");
        Assert.AreEqual(r.Radio.Tunes.Length, r.Predictor.Count("look"), "one look per tune");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task TuneAndStartOffersPresetAndDecoderOnly()
    {
        using var r = new Rig();
        SatelliteInfo iss = r.Catalog.Get(25544)!;
        r.Select(r.Row(25544, TimeSpan.FromMinutes(-1), TimeSpan.FromMinutes(8)), IndexOf(iss, d => d.Label.Contains("SSTV", StringComparison.Ordinal)));

        TuneOutcome outcome = await r.Actions.TuneAndStartAsync(false);

        Assert.AreEqual(TuneOutcome.Tuned, outcome);
        Assert.AreEqual("iss-sstv", string.Join(",", r.Radio.Presets));
        Assert.AreEqual("sstv_decoder", string.Join(",", r.Radio.Offered), "the decoder is offered, never turned on");
        Assert.AreEqual(145_800_000d, r.Radio.Tunes.Single());
        Assert.AreEqual(0, r.Radio.Modes.Count, "the preset sets the mode");
        StringAssert.Contains(r.Actions.Status, "Tuned to 145.800 000 MHz");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task ListenOnlyDownlinkOffersNothingButTunes()
    {
        using var r = new Rig();
        SatelliteInfo iss = r.Catalog.Get(25544)!;
        r.Select(r.Row(25544, TimeSpan.FromMinutes(-1), TimeSpan.FromMinutes(8)), IndexOf(iss, d => d.Decode == DecodeKind.Listen));

        Assert.AreEqual(TuneOutcome.Tuned, await r.Actions.TuneAndStartAsync(false));

        Assert.AreEqual(0, r.Radio.Presets.Count, "a voice downlink is not decodable: no preset");
        Assert.AreEqual(0, r.Radio.Offered.Count, "and no decoder");
        Assert.AreEqual("NFM", string.Join(",", r.Radio.Modes));
        Assert.AreEqual(1, r.Radio.Tunes.Length);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task AprsDownlinkOffersItsDecoderWithoutTurningItOn()
    {
        using var r = new Rig();
        SatelliteInfo iss = r.Catalog.Get(25544)!;
        r.Select(r.Row(25544, TimeSpan.FromMinutes(-1), TimeSpan.FromMinutes(8)), IndexOf(iss, d => d.Decoder == "aprs_decoder"));

        await r.Actions.TuneAndStartAsync(false);

        Assert.AreEqual("aprs_decoder", string.Join(",", r.Radio.Offered), "its notice still comes first when the user presses Turn on");
        Assert.AreEqual(0, r.Radio.Presets.Count, "the APRS downlink has no preset of its own");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task NothingTunedBeforeAosWithoutConfirm()
    {
        using var r = new Rig();
        r.Select(r.Row(25544, TimeSpan.FromMinutes(4), TimeSpan.FromMinutes(8)));

        Assert.AreEqual(TuneOutcome.ReadyWaiting, await r.Actions.TuneAndStartAsync(false));

        StringAssert.Contains(r.Actions.Status, "Ready:");
        StringAssert.Contains(r.Actions.Status, "Rises in 4 min");
        Assert.IsTrue(r.Actions.EarlyOffered);
        Assert.AreEqual(0, r.Radio.Tunes.Length);
        Assert.AreEqual(0, r.Radio.Modes.Count);
        Assert.AreEqual(0, r.Radio.Presets.Count);

        Assert.AreEqual(TuneOutcome.Tuned, await r.Actions.TuneAndStartAsync(true));
        Assert.AreEqual(1, r.Radio.Tunes.Length);
        Assert.IsFalse(r.Actions.EarlyOffered);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task MeteorDefaultsDopplerOff()
    {
        using var r = new Rig();
        r.Select(r.Row(57166, TimeSpan.FromMinutes(-1), TimeSpan.FromMinutes(10)));

        Assert.IsFalse(r.Actions.FollowDoppler, "Meteor's decoder copes with the shift by itself");
        Assert.AreEqual(TuneOutcome.Tuned, await r.Actions.TuneAndStartAsync(false));

        Assert.IsFalse(r.Follower.IsActive);
        Assert.AreEqual("meteor_demodulator", string.Join(",", r.Radio.Offered), "Meteor is flagged decodable (experimental), so it is offered");
        r.Advance(8);
        Assert.AreEqual(1, r.Radio.Tunes.Length, "no Doppler ticks");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task FmSatelliteStartsDopplerByDefault()
    {
        using var r = new Rig();
        r.Select(r.Row(27607, TimeSpan.FromMinutes(-1), TimeSpan.FromMinutes(10)));

        Assert.IsTrue(r.Actions.FollowDoppler);
        Assert.AreEqual(TuneOutcome.Tuned, await r.Actions.TuneAndStartAsync(false));

        Assert.IsTrue(r.Follower.IsActive);
        StringAssert.Contains(r.Actions.Status, "Doppler following is on");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task RetiredOrUndecodableIsNeverOffered()
    {
        using var r = new Rig();
        var retired = new SatelliteInfo(99999, "Old", "", [new SatelliteDownlink("Pictures", 137_620_000, "NFM", DopplerDefault.Off, "", DecodeKind.Pictures, "meteor_demodulator", null)],
            DecodeKind.Pictures, "meteor_demodulator", null, "Stopped.", "2026-11-22", true);
        r.Actions.SetPass(new PassRowViewModel(FakeSatellitePredictor.Pass(99999, r.Now, TimeSpan.FromMinutes(-1), TimeSpan.FromMinutes(8), 40), retired, "Old", "", "", "", [], false));
        Assert.AreEqual(TuneOutcome.Refused, await r.Actions.TuneAndStartAsync(false));
        StringAssert.Contains(r.Actions.Status, "stopped working");

        var odd = new SatelliteInfo(99998, "Odd", "", [
            new SatelliteDownlink("Mystery", 145_000_000, "NFM", DopplerDefault.Default, "", DecodeKind.Decoder, "no_such_decoder", "iss-sstv"),
            new SatelliteDownlink("Digital", 145_100_000, "NFM", DopplerDefault.Default, "", DecodeKind.None, "sstv_decoder", "iss-sstv")],
            DecodeKind.Decoder, null, null, "Odd.", "2026-11-22", false);
        r.Actions.SetPass(new PassRowViewModel(FakeSatellitePredictor.Pass(99998, r.Now, TimeSpan.FromMinutes(-1), TimeSpan.FromMinutes(8), 40), odd, "Odd", "", "", "", [], false));
        TunePlan unknownDecoder = r.Actions.PlanFor(odd.Downlinks[0]);
        TunePlan none = r.Actions.PlanFor(odd.Downlinks[1]);

        Assert.IsNull(unknownDecoder.DecoderModule, "a decoder ZeeSDR does not have is not offered");
        Assert.IsNull(none.DecoderModule, "a downlink flagged can't-decode offers no decoder");
        Assert.IsNull(none.PresetId, "and no preset");
        Assert.AreEqual(0, r.Radio.Offered.Count);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void ImpossibleShiftStopsWithoutTuning()
    {
        using var r = new Rig();
        r.Predictor.LookFunc = (_, _, _) => new LookResult(180, 30, 900, -3, double.NaN, false);
        r.Follower.Start(25544, Nominal, r.Now.AddMinutes(10));
        r.Advance(1);
        Assert.AreEqual(DopplerState.Off, r.Follower.State);
        Assert.AreEqual(0, r.Radio.Tunes.Length);

        r.Predictor.LookFunc = (_, _, _) => new LookResult(180, 30, 900, -3, 400_000, false);
        r.Follower.Start(25544, Nominal, r.Now.AddMinutes(10));
        r.Advance(1);
        Assert.AreEqual(DopplerState.Off, r.Follower.State, "a shift beyond 150 kHz is a bad answer, not a Doppler shift");
        Assert.AreEqual(0, r.Radio.Tunes.Length);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void ChangedReceiverPausesInsteadOfTuningAnother()
    {
        using var r = new Rig();
        r.Follower.Start(25544, Nominal, r.Now.AddMinutes(10));
        r.Advance(2);
        int before = r.Radio.Tunes.Length;

        r.Radio.SelectedVfoName = "Radio 2";
        r.Advance(2);

        Assert.AreEqual(DopplerState.Paused, r.Follower.State);
        Assert.AreEqual(before, r.Radio.Tunes.Length, "no tune on a receiver the session did not start on");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void LateEchoWithinWindowOrOfPresetTuneIsNotAManualRetune()
    {
        using var r = new Rig();
        r.Radio.Echo = false;
        r.Follower.Start(25544, Nominal, r.Now.AddMinutes(10), [145_799_000]);
        r.Advance(12); // 3 s of ticks, more than the 8 targets the old window kept
        r.Radio.UserTunes(Nominal); // the first target's echo arrives late
        Assert.AreEqual(DopplerState.Following, r.Follower.State);
        r.Radio.UserTunes(145_799_000); // the preset's own tune arrives late
        Assert.AreEqual(DopplerState.Following, r.Follower.State);
        r.Radio.UserTunes(146_500_000);
        Assert.AreEqual(DopplerState.Paused, r.Follower.State);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void EveryActionStringHasHelpText()
    {
        string[] keys =
        [
            HelpKeys.SatellitesTuneTitle, HelpKeys.SatellitesTuneSelect, HelpKeys.SatellitesTuneActionsName, HelpKeys.SatellitesTuneButton, HelpKeys.SatellitesTuneButtonHelp,
            HelpKeys.SatellitesTuneNow, HelpKeys.SatellitesTuneNowHelp, HelpKeys.SatellitesTuneReady, HelpKeys.SatellitesTuneDone, HelpKeys.SatellitesTuneDoneDoppler,
            HelpKeys.SatellitesTuneNotRunning, HelpKeys.SatellitesTuneFileSource, HelpKeys.SatellitesTuneRetired, HelpKeys.SatellitesTuneFailed, HelpKeys.SatellitesDownlinkChoice,
            HelpKeys.SatellitesDownlinkChoiceName, HelpKeys.SatellitesDopplerSwitch, HelpKeys.SatellitesDopplerSwitchHelp, HelpKeys.SatellitesDopplerWaiting, HelpKeys.SatellitesDopplerChip,
            HelpKeys.SatellitesDopplerPaused, HelpKeys.SatellitesDopplerEnded, HelpKeys.SatellitesDopplerOutOfBand, HelpKeys.SatellitesDopplerRadioStopped, HelpKeys.SatellitesDopplerFailed,
            HelpKeys.SatellitesDopplerStopped, HelpKeys.SatellitesDopplerStop, HelpKeys.SatellitesDopplerResume, HelpKeys.SatellitesDopplerStatusName,
        ];
        foreach (string k in keys)
        {
            Assert.IsFalse(string.IsNullOrWhiteSpace(HelpPack.Current.Text(k)), k);
            Assert.AreNotEqual(k, HelpPack.Current.Text(k), "the key resolves to real text: " + k);
        }
    }
}
