// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Onboarding;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class CoachTests
{
    private static readonly string[] SettingCalls = ["SetValueAsync", "SetValueCoalesced", "TuneVfoAsync", "InvokeActionAsync"];

    public TestContext TestContext { get; set; } = null!;

    /// <summary>A <see cref="MainViewModelTests.MainRig"/> initialised over the fake engine, with a <see cref="Coach"/> that records what fired.</summary>
    private sealed class CoachRig : IDisposable
    {
        public CoachRig(TestContext tc, string source = "RTL-SDR", bool storesShareFolder = false, Action<AppSettingsStore>? beforeInit = null)
        {
            Main = new MainViewModelTests.MainRig(tc, storesShareFolder: storesShareFolder);
            beforeInit?.Invoke(Main.Store);
            Assert.IsTrue(Main.Init().Ok);
            if (source != Main.Main.SelectedSource)
            {
                Main.Complete(Main.Main.SelectSourceAsync(source));
            }

            Coach = NewCoach(Main.Store);
        }

        public MainViewModelTests.MainRig Main { get; }

        public Coach Coach { get; private set; }

        public List<string> Fired { get; } = [];

        public StatusBarViewModel Status => Main.Main.Status;

        public Coach NewCoach(AppSettingsStore store)
        {
            var c = new Coach(Main.Main, Main.Catalog, store, HelpPack.Embedded, Main.Ui, Main.Time);
            c.Fired += Fired.Add;
            return c;
        }

        public void ReplaceCoach(AppSettingsStore store)
        {
            Coach.Dispose();
            Coach = NewCoach(store);
        }

        public void Start() => Main.Start();

        public void Stop()
        {
            Main.Complete(Main.Main.StartStopCommand.ExecuteAsync(null));
            Assert.AreEqual(RunState.Stopped, Main.Main.RunState);
        }

        public void Overload(bool on) =>
            Main.Engine.Emit(new EngineEvent(EngineEventType.Overload, Main.Main.SelectedSource!, on ? "{\"overloaded\":true}" : "{\"overloaded\":false}"));

        public void Telemetry(string key, string json) =>
            Main.Engine.Emit(new EngineEvent(EngineEventType.Telemetry, "Radio", "{\"owner\":\"Radio\",\"key\":\"" + key + "\",\"value\":" + json + "}"));

        public void SetEngine(string owner, string key, string json)
        {
            EngineResult r = Main.Complete(Main.Engine.SetValueAsync(owner, key, json));
            Assert.IsTrue(r.Ok, r.Message);
        }

        /// <summary>Moves fake time on and runs what the timers posted.</summary>
        public void Advance(TimeSpan by)
        {
            Main.Time.Advance(by);
            Main.Ui.RunAll();
        }

        public ShellNotification? Checklist => Main.Main.Notifications.Visible.FirstOrDefault(n => n.Id == Coach.NothingReceivedNotificationId);

        public void AssertNoSettingSent() =>
            Assert.IsEmpty(Main.CallsOf(SettingCalls).Where(c => !c.StartsWith("SetValueAsync(source.RTL-SDR, gainMode", StringComparison.Ordinal)
                && !c.StartsWith("SetValueAsync(Radio, squelchEnabled", StringComparison.Ordinal)).ToArray(),
                string.Join(" | ", Main.Engine.Calls));

        public void Dispose()
        {
            Coach.Dispose();
            Main.Dispose();
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void OverloadPostsGainAdviceOnce()
    {
        using var rig = new CoachRig(TestContext);
        rig.SetEngine("source.RTL-SDR", "gainMode", "\"manual\"");
        rig.Start();

        rig.Overload(true);

        Assert.AreEqual(HelpPack.Embedded.Text(HelpKeys.CoachOverload), rig.Status.Message);
        Assert.AreEqual(StatusPriority.Coaching, rig.Status.MessagePriority);
        CollectionAssert.AreEqual((string[])[CoachRules.Overload], rig.Fired);

        rig.Advance(Coach.MessageTime);
        Assert.AreEqual(StatusBarViewModel.DefaultTip, rig.Status.Message, "the advice shows for 10 s");

        rig.Overload(false);
        rig.Advance(TimeSpan.FromMinutes(4));
        rig.Overload(true);
        Assert.AreEqual(1, rig.Fired.Count(f => f == CoachRules.Overload), "a second clip within 5 minutes says nothing");
        Assert.AreEqual(StatusBarViewModel.DefaultTip, rig.Status.Message);
        rig.AssertNoSettingSent();
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void OverloadInAutoGainSaysSwitchToManual()
    {
        using var rig = new CoachRig(TestContext);
        Assert.AreEqual("\"auto\"", rig.Main.Catalog.ValueOf(new Settings.SettingId("source.RTL-SDR", "gainMode")).GetRawText());
        rig.Start();

        rig.Overload(true);

        Assert.AreEqual(HelpPack.Embedded.Text(HelpKeys.CoachOverloadAuto), rig.Status.Message);
        StringAssert.Contains(rig.Status.Message, "Manual");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void FlappingOverloadIsRateLimited()
    {
        using var rig = new CoachRig(TestContext);
        rig.Start();

        for (int s = 0; s < 600; s++)
        {
            rig.Overload(s % 2 == 0);
            rig.Advance(TimeSpan.FromSeconds(1));
        }

        int overloads = rig.Fired.Count(f => f == CoachRules.Overload);
        Assert.IsLessThanOrEqualTo(2, overloads, string.Join(",", rig.Fired));
        Assert.IsGreaterThanOrEqualTo(1, overloads);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SquelchClosedTwentySecondsAdvises()
    {
        using var rig = new CoachRig(TestContext);
        rig.SetEngine("Radio", "squelchEnabled", "true");
        rig.Start();

        rig.Telemetry("squelchOpen", "false");
        rig.Advance(TimeSpan.FromSeconds(10));
        rig.Telemetry("squelchOpen", "false");
        rig.Advance(TimeSpan.FromSeconds(9));
        Assert.IsFalse(rig.Fired.Contains(CoachRules.SquelchClosed), "not before 20 s");

        rig.Advance(TimeSpan.FromSeconds(1));

        CollectionAssert.Contains(rig.Fired, CoachRules.SquelchClosed);
        Assert.AreEqual(HelpPack.Embedded.Text(HelpKeys.CoachSquelch), rig.Status.Message);
        Assert.AreEqual(StatusPriority.Coaching, rig.Status.MessagePriority);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SquelchOpeningCancels()
    {
        using var rig = new CoachRig(TestContext);
        rig.SetEngine("Radio", "squelchEnabled", "true");
        rig.Start();

        rig.Telemetry("squelchOpen", "false");
        rig.Advance(TimeSpan.FromSeconds(15));
        rig.Telemetry("squelchOpen", "true");
        rig.Advance(TimeSpan.FromSeconds(30));
        Assert.IsFalse(rig.Fired.Contains(CoachRules.SquelchClosed), "it opened at 15 s");

        // Squelch off: a closed reading means nothing.
        rig.SetEngine("Radio", "squelchEnabled", "false");
        rig.Telemetry("squelchOpen", "false");
        rig.Advance(TimeSpan.FromSeconds(30));
        Assert.IsFalse(rig.Fired.Contains(CoachRules.SquelchClosed), "the squelch is off");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NothingReceivedShowsChecklist()
    {
        using var rig = new CoachRig(TestContext);
        int chosen = 0;
        rig.Coach.ChoosePreset = () =>
        {
            chosen++;
            return Task.CompletedTask;
        };
        rig.Start();
        rig.Telemetry("snrDb", "2");

        rig.Advance(TimeSpan.FromSeconds(29));
        Assert.IsNull(rig.Checklist, "not before 30 s");
        rig.Advance(TimeSpan.FromSeconds(1));

        ShellNotification n = rig.Checklist ?? throw new AssertFailedException("the checklist shows at 30 s");
        Assert.AreEqual(NotificationSeverity.Informational, n.Severity);
        Assert.AreEqual(HelpPack.Embedded.Text(HelpKeys.CoachNothingTitle), n.Title);
        Assert.AreEqual(string.Join("\n", HelpPack.Embedded.Lines(HelpKeys.CoachChecklistSteps)), n.Message);
        CollectionAssert.AreEqual((string[])["Choose a preset", "Don't show this again"], n.Actions.Select(a => a.Label).ToArray());
        CollectionAssert.AreEqual((string[])[CoachRules.NothingReceived], rig.Fired);

        rig.Main.Complete(n.Actions[0].Execute());
        Assert.AreEqual(1, chosen, "Choose a preset opens the picker");
        rig.AssertNoSettingSent();
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SignalWithinThirtySecondsShowsNothing()
    {
        using var rig = new CoachRig(TestContext);
        rig.Start();
        rig.Telemetry("snrDb", "3");
        rig.Advance(TimeSpan.FromSeconds(20));
        rig.Telemetry("snrDb", "12.5");
        rig.Advance(TimeSpan.FromSeconds(20));

        Assert.IsNull(rig.Checklist);
        Assert.IsEmpty(rig.Fired);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void FileSourceNotCoachedForNothingReceived()
    {
        using var rig = new CoachRig(TestContext, source: "File");
        rig.Start();
        rig.Advance(TimeSpan.FromMinutes(2));

        Assert.IsNull(rig.Checklist);
        Assert.IsEmpty(rig.Fired);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void StopCancelsPendingChecks()
    {
        using var rig = new CoachRig(TestContext);
        rig.SetEngine("Radio", "squelchEnabled", "true");
        rig.Start();
        rig.Telemetry("squelchOpen", "false");
        rig.Advance(TimeSpan.FromSeconds(10));

        rig.Stop();
        rig.Advance(TimeSpan.FromMinutes(1));

        Assert.IsNull(rig.Checklist);
        Assert.IsEmpty(rig.Fired);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void MutedRuleStaysQuietAcrossRestarts()
    {
        using var rig = new CoachRig(TestContext, storesShareFolder: true, beforeInit: s => s.Load());
        rig.Start();
        rig.Advance(Coach.NothingAfter);
        ShellNotification n = rig.Checklist ?? throw new AssertFailedException("the checklist shows");

        rig.Main.Complete(n.Actions.Single(a => a.Label == "Don't show this again").Execute());

        CollectionAssert.Contains(rig.Main.Store.Current.CoachingMuted, CoachRules.NothingReceived);
        Assert.IsNull(rig.Checklist, "muting dismisses it");
        rig.Main.Store.Flush();

        var reloaded = new AppSettingsStore(rig.Main.Paths, rig.Main.Ui, rig.Main.Time, _ => { });
        reloaded.Load();
        CollectionAssert.Contains(reloaded.Current.CoachingMuted, CoachRules.NothingReceived, "it was saved");
        rig.ReplaceCoach(reloaded);
        rig.Fired.Clear();
        rig.Stop();
        rig.Advance(Coach.RepeatAfter);
        rig.Start();
        rig.Advance(TimeSpan.FromMinutes(1));

        Assert.IsNull(rig.Checklist);
        Assert.IsEmpty(rig.Fired);
        reloaded.Dispose();
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void DisabledSendsNothing()
    {
        using var rig = new CoachRig(TestContext);
        rig.Main.Store.Update(a => a.Coaching = false);
        rig.SetEngine("Radio", "squelchEnabled", "true");
        rig.Start();

        rig.Overload(true);
        rig.Telemetry("squelchOpen", "false");
        rig.Advance(TimeSpan.FromMinutes(1));

        Assert.IsEmpty(rig.Fired);
        Assert.IsNull(rig.Checklist);
        Assert.AreEqual(StatusBarViewModel.DefaultTip, rig.Status.Message);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ReenabledAtRuntimeSpeaksAgain()
    {
        using var rig = new CoachRig(TestContext);
        rig.Start();
        rig.Main.Store.Update(a => a.Coaching = false);
        rig.Overload(true);
        rig.Overload(false);
        Assert.IsEmpty(rig.Fired, "off");

        rig.Main.Store.Update(a => a.Coaching = true);
        rig.Overload(true);

        CollectionAssert.AreEqual((string[])[CoachRules.Overload], rig.Fired, "on again, with no new Coach");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NeverAboveWarning()
    {
        using var rig = new CoachRig(TestContext);
        rig.Start();
        rig.Main.Engine.Emit(new EngineEvent(EngineEventType.DeviceLost, "RTL-SDR", "{\"message\":\"unplugged\",\"code\":-1}"));
        string? lost = rig.Status.Message;
        Assert.AreEqual(StatusPriority.Warning, rig.Status.MessagePriority);

        rig.Coach.SimulateOverloadForTest();

        Assert.AreEqual(lost, rig.Status.Message, "the device-lost warning stays");
        Assert.AreEqual(StatusPriority.Warning, rig.Status.MessagePriority);
        Assert.IsEmpty(rig.Fired);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SimulatedOverloadSpeaks()
    {
        using var rig = new CoachRig(TestContext, source: "File");
        Assert.AreEqual(RunState.Stopped, rig.Main.Main.RunState, "the self-test drives it with nothing running");
        rig.Coach.SimulateOverloadForTest();
        Assert.AreEqual(HelpPack.Embedded.Text(HelpKeys.CoachOverload), rig.Status.Message, "File has no gain mode: the plain advice");
        CollectionAssert.AreEqual((string[])[CoachRules.Overload], rig.Fired, "the simulation bypasses the running check on purpose");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void OverloadWhileStoppedSaysNothing()
    {
        using var rig = new CoachRig(TestContext);
        Assert.AreEqual(RunState.Stopped, rig.Main.Main.RunState);

        rig.Overload(true);

        Assert.IsEmpty(rig.Fired, "a clip report with no source running says nothing");
        Assert.AreEqual(StatusBarViewModel.DefaultTip, rig.Status.Message);

        rig.Overload(false);
        rig.Start();
        rig.Overload(true);
        CollectionAssert.AreEqual((string[])[CoachRules.Overload], rig.Fired, "running: it speaks");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void DisposedCoachRaisesNothing()
    {
        using var rig = new CoachRig(TestContext);
        rig.SetEngine("Radio", "squelchEnabled", "true");
        rig.Start();
        rig.Telemetry("squelchOpen", "false"); // the 20 s squelch check and the 30 s checklist are pending

        rig.Coach.Dispose();
        rig.Advance(TimeSpan.FromMinutes(1));
        rig.Overload(true);
        rig.Coach.SimulateOverloadForTest();

        Assert.IsEmpty(rig.Fired, string.Join(",", rig.Fired));
        Assert.IsNull(rig.Checklist);
        Assert.AreEqual(StatusBarViewModel.DefaultTip, rig.Status.Message);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NeverChangesSettings()
    {
        using var rig = new CoachRig(TestContext);
        rig.Main.Engine.ClearCalls();
        rig.Coach.ChoosePreset = () => Task.CompletedTask;
        rig.Start();
        for (int i = 0; i < 4; i++)
        {
            rig.Overload(true);
            rig.Telemetry("squelchOpen", "false");
            rig.Telemetry("snrDb", "1");
            rig.Advance(TimeSpan.FromSeconds(31));
            rig.Overload(false);
            if (rig.Checklist is { } n)
            {
                foreach (NotificationAction a in n.Actions)
                {
                    rig.Main.Complete(a.Execute());
                }
            }

            rig.Advance(Coach.RepeatAfter);
        }

        rig.Coach.SimulateOverloadForTest();
        rig.Stop();
        rig.Start();
        rig.Advance(TimeSpan.FromMinutes(1));

        Assert.IsNotEmpty(rig.Fired);
        Assert.IsEmpty(rig.Main.CallsOf(SettingCalls), string.Join(" | ", rig.Main.Engine.Calls));
    }
}
