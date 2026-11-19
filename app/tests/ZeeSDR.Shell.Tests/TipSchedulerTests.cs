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
    public void ShowsEachTipOnce()
    {
        using var rig = new TipRig(TestContext);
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
