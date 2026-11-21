// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Onboarding;
using ZeeSDR.Shell.Storage;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class TipSchedulerTests
{
    private static readonly string[] AllSix = [TipIds.Tune, TipIds.Vfo, TipIds.Zoom, TipIds.Mode, TipIds.Bandwidth, TipIds.Gain];

    public TestContext TestContext { get; set; } = null!;

    /// <summary>
    /// A <see cref="MainViewModelTests.MainRig"/> initialised over the fake engine with a <see cref="TipScheduler"/>. As the
    /// window would, it marks each requested tip shown; with <see cref="AutoClose"/> it also closes it (posted, like a
    /// TeachingTip's Closed event).
    /// </summary>
    private sealed class TipRig : IDisposable
    {
        public TipRig(TestContext tc, bool storesShareFolder = false)
        {
            Main = new MainViewModelTests.MainRig(tc, storesShareFolder: storesShareFolder);
            if (storesShareFolder)
            {
                Main.Store.Load();
            }

            Assert.IsTrue(Main.Init().Ok);
            Tips = NewScheduler(Main.Store);
        }

        public MainViewModelTests.MainRig Main { get; }

        public TipScheduler Tips { get; private set; }

        public List<TipRequest> Requests { get; } = [];

        public bool AutoClose { get; set; } = true;

        public string[] Ids => [.. Requests.Select(r => r.Id)];

        public TipScheduler NewScheduler(AppSettingsStore store)
        {
            var t = new TipScheduler(Main.Main, Main.Catalog, store, HelpPack.Embedded, Main.Ui, Main.Time);
            t.ShowRequested += r =>
            {
                Requests.Add(r);
                t.Shown(r.Id);
                if (AutoClose)
                {
                    Main.Ui.Post(() => t.Closed(r.Id));
                }
            };
            return t;
        }

        public void ReplaceScheduler(AppSettingsStore store)
        {
            Tips.Dispose();
            Tips = NewScheduler(store);
        }

        public void Advance(TimeSpan by)
        {
            Main.Time.Advance(by);
            Main.Ui.RunAll();
        }

        /// <summary>Advances one second at a time, <paramref name="seconds"/> times, running the posts after each.</summary>
        public void Seconds(int seconds)
        {
            for (int i = 0; i < seconds; i++)
            {
                Advance(TimeSpan.FromSeconds(1));
            }
        }

        public void Start() => Main.Start();

        public void Tune(double hz)
        {
            EngineResult r = Main.Complete(Main.Main.TuneAsync(hz));
            Assert.IsTrue(r.Ok, r.Message);
            Main.Ui.RunAll();
        }

        public void SetMode(string mode)
        {
            EngineResult r = Main.Complete(Main.Engine.SetValueAsync("Radio", "mode", "\"" + mode + "\""));
            Assert.IsTrue(r.Ok, r.Message);
            Main.Ui.RunAll();
        }

        public void Overload(bool on) =>
            Main.Engine.Emit(new EngineEvent(EngineEventType.Overload, Main.Main.SelectedSource!, on ? "{\"overloaded\":true}" : "{\"overloaded\":false}"));

        public bool IsVisibleBandwidth() =>
            Main.Catalog.TryGet(new Settings.SettingId("Radio", "bandwidth"), out Settings.SettingDescriptor d) && d.Visible;

        public void SelectSource(string name)
        {
            Main.Complete(Main.Main.SelectSourceAsync(name));
            Main.Ui.RunAll();
            Assert.AreEqual(name, Main.Main.SelectedSource);
        }

        public void Dispose()
        {
            Tips.Dispose();
            Main.Dispose();
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void StartTriggersTuneAfterFiveSeconds()
    {
        using var rig = new TipRig(TestContext);
        rig.Start();

        rig.Advance(TimeSpan.FromSeconds(4));
        Assert.IsEmpty(rig.Requests, "not before 5 s");
        rig.Advance(TimeSpan.FromSeconds(1));

        TipRequest r = rig.Requests.Single();
        Assert.AreEqual(TipIds.Tune, r.Id);
        Assert.AreEqual(TipTargets.Waterfall, r.Target);
        Assert.AreEqual("Click a bright line to tune to it.", r.Text.Text);
        Assert.IsFalse(r.Fallback);
        CollectionAssert.Contains(rig.Main.Store.Current.TipsSeen, TipIds.Tune, "seen when shown");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ZoomTipFollowsTheWheelMode()
    {
        foreach (bool zoom in new[] { false, true })
        {
            using var rig = new TipRig(TestContext);
            rig.Main.Store.Update(a => a.Display = a.Display with { WheelMode = zoom ? "zoom" : "tune" });
            rig.Start();
            rig.Tips.Request(TipIds.Zoom);
            rig.Seconds(25);
            TipRequest r = rig.Requests.Single(x => x.Id == TipIds.Zoom);
            if (zoom)
            {
                StringAssert.StartsWith(r.Text.Text, "Scroll the mouse wheel over the waterfall to zoom");
                Assert.Contains("hold Ctrl and scroll to tune", r.Text.Text);
            }
            else
            {
                StringAssert.StartsWith(r.Text.Text, "Hold Ctrl and scroll the mouse wheel");
            }
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ShowsEachTipOnce()
    {
        using var rig = new TipRig(TestContext);
        rig.SelectSource("RTL-SDR"); // a source with a gain mode, so the gain tip has a row to point at
        for (int round = 0; round < 2; round++)
        {
            rig.Start();
            rig.Seconds(25);                         // tune (5 s after the start)
            rig.Tune(100_100_000 + round * 10_000);  // vfo (tune seen, frequency changed) and zoom (second tune)
            rig.Tune(120_000_000 + round * 10_000);  // mode (moved more than 2 MHz)
            rig.SetMode(round == 0 ? "AM" : "WFM");  // bandwidth
            rig.Overload(true);                      // gain
            rig.Overload(false);
            rig.Seconds(150);
            rig.Main.Complete(rig.Main.Main.StartStopCommand.ExecuteAsync(null)); // stop
        }

        CollectionAssert.AreEquivalent(AllSix, rig.Ids, string.Join(",", rig.Ids));
        Assert.HasCount(6, rig.Requests);
        CollectionAssert.AreEquivalent(AllSix, rig.Main.Store.Current.TipsSeen);
        TipRequest mode = rig.Requests.Single(r => r.Id == TipIds.Mode);
        Assert.AreEqual(TipTargets.ModePicker, mode.Target);
        Assert.AreEqual(TipTargets.BandwidthRow, rig.Requests.Single(r => r.Id == TipIds.Bandwidth).Target);
        Assert.AreEqual(TipTargets.GainRow, rig.Requests.Single(r => r.Id == TipIds.Gain).Target);
        Assert.AreEqual(HelpPack.Embedded.Tip(TipIds.Mode), mode.Text);
    }

    /// <summary>
    /// A frequency change while no source runs is no user's tune (Task 15: the engine reporting its first frequency at
    /// startup asked for the mode tip before anything was on screen).
    /// </summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void TuneWhileStoppedAsksForNothing()
    {
        using var rig = new TipRig(TestContext);
        rig.Main.Store.Update(a => a.TipsSeen.Add(TipIds.Tune)); // so a tune would ask for vfo too
        rig.Tune(130_000_000);
        rig.Tune(90_000_000);
        rig.Seconds(30);
        Assert.IsEmpty(rig.Requests, string.Join(",", rig.Ids));

        rig.Start();
        rig.Tune(95_000_000); // a real tune while running, more than 2 MHz away
        CollectionAssert.Contains(rig.Ids, TipIds.Vfo, string.Join(",", rig.Ids));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NeverTwoAtOnce()
    {
        using var rig = new TipRig(TestContext) { AutoClose = false };
        rig.Tips.Request(TipIds.Tune);
        rig.Tips.Request(TipIds.Mode);
        rig.Tips.Request(TipIds.Bandwidth);
        rig.Seconds(120);

        CollectionAssert.AreEqual((string[])[TipIds.Tune], rig.Ids, "the others wait while the first is open");

        rig.Tips.Closed(TipIds.Tune);
        Assert.HasCount(1, rig.Requests, "and still wait for the gap");
        rig.Seconds(20);
        CollectionAssert.AreEqual((string[])[TipIds.Tune, TipIds.Mode], rig.Ids, "first in, first out");
        rig.Seconds(60);
        Assert.HasCount(2, rig.Requests);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void RespectsMinGap()
    {
        using var rig = new TipRig(TestContext);
        rig.Tips.Request(TipIds.Zoom);
        rig.Main.Ui.RunAll(); // closes it at once
        rig.Tips.Request(TipIds.Mode);
        rig.Tips.Request(TipIds.Mode);
        rig.Seconds(19);
        CollectionAssert.AreEqual((string[])[TipIds.Zoom], rig.Ids, "20 s apart");

        rig.Seconds(1);
        CollectionAssert.AreEqual((string[])[TipIds.Zoom, TipIds.Mode], rig.Ids, "de-duplicated");
        rig.Seconds(30);
        Assert.HasCount(2, rig.Requests);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void WaitsWhileBlocked()
    {
        using var rig = new TipRig(TestContext);
        bool blocked = true;
        rig.Tips.IsBlocked = () => blocked;
        rig.Tips.Request(TipIds.Tune);

        rig.Seconds(120);
        Assert.IsEmpty(rig.Requests, "blocked for 2 minutes");

        blocked = false;
        rig.Seconds(1);
        CollectionAssert.AreEqual((string[])[TipIds.Tune], rig.Ids, "shown 1 s after unblocking");
        rig.Seconds(5);
        Assert.HasCount(1, rig.Requests);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SeenSurvivesRestart()
    {
        using var rig = new TipRig(TestContext, storesShareFolder: true);
        rig.Tips.Request(TipIds.Tune);
        Assert.HasCount(1, rig.Requests);
        rig.Main.Store.Flush();

        var reloaded = new AppSettingsStore(rig.Main.Paths, rig.Main.Ui, rig.Main.Time, _ => { });
        reloaded.Load();
        rig.ReplaceScheduler(reloaded);
        rig.Advance(TipScheduler.MinGap);
        rig.Tips.Request(TipIds.Tune);
        rig.Seconds(30);

        Assert.HasCount(1, rig.Requests, "seen in the earlier session");
        reloaded.Dispose();
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ResetShowsAgain()
    {
        using var rig = new TipRig(TestContext);
        rig.Tips.Request(TipIds.Tune);
        rig.Main.Store.Update(a => a.CoachingMuted.Add(CoachRules.Overload));
        rig.Seconds(30);
        rig.Tips.Request(TipIds.Tune);
        Assert.HasCount(1, rig.Requests);

        rig.Tips.ResetSeen();

        Assert.IsEmpty(rig.Main.Store.Current.TipsSeen);
        Assert.IsEmpty(rig.Main.Store.Current.CoachingMuted);
        rig.Tips.Request(TipIds.Tune);
        CollectionAssert.AreEqual((string[])[TipIds.Tune, TipIds.Tune], rig.Ids);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void DisabledShowsNothing()
    {
        using var rig = new TipRig(TestContext);
        rig.Tips.Enabled = false;
        rig.Start();
        rig.Tips.Request(TipIds.Tune);
        rig.Tune(130_000_000);
        rig.Tune(140_000_000);
        rig.SetMode("AM");
        rig.Overload(true);
        rig.Seconds(120);

        Assert.IsEmpty(rig.Requests);
        Assert.IsEmpty(rig.Main.Store.Current.TipsSeen);

        rig.Tips.Enabled = true;
        rig.Seconds(30);
        Assert.IsEmpty(rig.Requests, "requests made while disabled are dropped, not saved up");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ModeChangeTriggersBandwidth()
    {
        using var rig = new TipRig(TestContext);
        rig.SetMode("NFM");

        TipRequest r = rig.Requests.Single();
        Assert.AreEqual(TipIds.Bandwidth, r.Id);
        Assert.AreEqual(TipTargets.BandwidthRow, r.Target);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void OverloadWithoutGainModeAsksForNoTip()
    {
        using var rig = new TipRig(TestContext);
        Assert.AreEqual("File", rig.Main.Main.SelectedSource);
        rig.Start();
        rig.Overload(true);
        rig.Overload(false);
        rig.Seconds(30);
        Assert.IsFalse(rig.Ids.Contains(TipIds.Gain), "File has no gain mode row: " + string.Join(",", rig.Ids));
        CollectionAssert.DoesNotContain(rig.Main.Store.Current.TipsSeen, TipIds.Gain);

        rig.Main.Complete(rig.Main.Main.StartStopCommand.ExecuteAsync(null));
        rig.SelectSource("RTL-SDR");
        rig.Seconds(30);
        rig.Overload(true);
        rig.Seconds(30);
        CollectionAssert.Contains(rig.Ids, TipIds.Gain, "a source with a gain mode gets it");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ModeWithoutBandwidthAsksForNoTip()
    {
        using var rig = new TipRig(TestContext);
        rig.SetMode("RAW");
        Assert.IsFalse(rig.IsVisibleBandwidth(), "RAW hides the bandwidth row");
        rig.Seconds(30);
        Assert.IsEmpty(rig.Requests, string.Join(",", rig.Ids));

        rig.SetMode("AM");
        CollectionAssert.AreEqual((string[])[TipIds.Bandwidth], rig.Ids, "shown once the row is");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void WaitingTipDroppedUnseenWhenItsRowHides()
    {
        using var rig = new TipRig(TestContext) { AutoClose = false };
        rig.Tips.Request(TipIds.Tune);
        rig.SetMode("AM");    // bandwidth waits behind the open tune tip
        rig.SetMode("RAW");   // and its row hides meanwhile
        rig.Tips.Closed(TipIds.Tune);
        rig.Seconds(60);

        CollectionAssert.AreEqual((string[])[TipIds.Tune], rig.Ids);
        CollectionAssert.DoesNotContain(rig.Main.Store.Current.TipsSeen, TipIds.Bandwidth, "dropped, not marked seen");

        rig.SetMode("NFM");
        CollectionAssert.AreEqual((string[])[TipIds.Tune, TipIds.Bandwidth], rig.Ids, "a later trigger asks again");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void DisposedSchedulerRaisesNothing()
    {
        using var rig = new TipRig(TestContext);
        bool blocked = true;
        rig.Tips.IsBlocked = () => blocked;
        rig.SelectSource("RTL-SDR");
        rig.Start();
        rig.Tips.Request(TipIds.Mode); // waits: the poll runs
        rig.SetMode("AM");             // a posted bandwidth check is pending

        rig.Tips.Dispose();
        blocked = false;
        rig.Seconds(150);              // past the start, zoom and gain timers
        rig.Overload(true);

        Assert.IsEmpty(rig.Requests, string.Join(",", rig.Ids));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void UnavailableTargetFallsBackOnce()
    {
        using var rig = new TipRig(TestContext) { AutoClose = false };
        rig.Tips.Request(TipIds.Bandwidth);
        Assert.HasCount(1, rig.Requests);

        rig.Tips.TargetUnavailable(TipIds.Bandwidth);

        Assert.HasCount(2, rig.Requests);
        TipRequest fallback = rig.Requests[1];
        Assert.AreEqual(TipIds.Bandwidth, fallback.Id);
        Assert.IsTrue(fallback.Fallback);
        Assert.AreEqual(TipTargets.SidePanelToggle, fallback.Target);
        Assert.AreEqual("In the settings panel: " + HelpPack.Embedded.Tip(TipIds.Bandwidth).Text, fallback.Text.Text);
        Assert.AreEqual(HelpPack.Embedded.Tip(TipIds.Bandwidth).Title, fallback.Text.Title);

        rig.Tips.TargetUnavailable(TipIds.Bandwidth);
        Assert.HasCount(2, rig.Requests, "only once");
        rig.Tips.Request(TipIds.Mode);
        rig.Seconds(20);
        Assert.AreEqual(TipIds.Mode, rig.Requests[^1].Id, "the second report closed it, so the next tip follows the gap");
    }
}
