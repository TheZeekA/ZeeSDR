// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Onboarding;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Tests;

/// <summary>A radio check for the wizard: each probe takes <see cref="Delay"/> of fake time, then reports <see cref="Next"/>.</summary>
internal sealed class FakeDriverSetup(TimeProvider time) : IDriverSetup
{
    private RadioFinding finding = RadioFinding.Looking;

    public event PropertyChangedEventHandler? PropertyChanged;

    public RadioFinding Next { get; set; } = RadioFinding.Ready;

    public TimeSpan Delay { get; set; }

    public int Probes { get; private set; }

    public int InFlight { get; private set; }

    public int MaxInFlight { get; private set; }

    public List<DateTimeOffset> Starts { get; } = [];

    public List<DateTimeOffset> Ends { get; } = [];

    public RadioFinding Finding
    {
        get => finding;
        set
        {
            finding = value;
            PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(Finding)));
        }
    }

    public async Task RefreshAsync()
    {
        Probes++;
        InFlight++;
        MaxInFlight = Math.Max(MaxInFlight, InFlight);
        Starts.Add(time.GetUtcNow());
        if (Delay > TimeSpan.Zero)
        {
            await Task.Delay(Delay, time).ConfigureAwait(true);
        }

        InFlight--;
        Ends.Add(time.GetUtcNow());
        Finding = Next;
    }
}

[TestClass]
public class FirstRunWizardViewModelTests
{
    private static readonly string[] Mutating = ["SetValueAsync", "SetValueCoalesced", "TuneVfoAsync", "InvokeActionAsync", "SelectSourceAsync", "StartAsync", "StopAsync"];

    public TestContext TestContext { get; set; } = null!;

    /// <summary>A <see cref="PresetRig"/> (fake engine, shipped presets, applier) with a tip scheduler, a fake radio check and the wizard.</summary>
    private sealed class WizardRig : IDisposable
    {
        public WizardRig(TestContext tc, RadioFinding found = RadioFinding.Ready, Action<FakeEngine>? setup = null)
        {
            Presets = new PresetRig(tc, setup: setup);
            Driver = new FakeDriverSetup(Main.Time) { Next = found };
            // As the composition does: tips wait while the wizard is pending and are enabled when it closes.
            Tips = new TipScheduler(Main.Main, Main.Catalog, Main.Store, HelpPack.Embedded, Main.Ui, Main.Time) { Enabled = false };
            Tips.ShowRequested += r => Events.Add("tip:" + r.Id);
            Picker = new PresetPickerViewModel(Presets.Presets, Presets.Applier, Main.Main, Main.Catalog, Main.Store, HelpPack.Embedded);
            Wizard = new FirstRunWizardViewModel(Main.Main, Driver, Presets.Presets, Picker, Tips, Main.Store, HelpPack.Embedded, Main.Ui, Main.Time);
            Wizard.Closed += () =>
            {
                Events.Add("closed");
                Tips.Enabled = true;
            };
            Wizard.Log = l => Events.Add("log:" + l);
        }

        public PresetRig Presets { get; }

        public MainViewModelTests.MainRig Main => Presets.Main;

        public FakeEngine Engine => Presets.Engine;

        public FakeDriverSetup Driver { get; }

        public TipScheduler Tips { get; }

        public PresetPickerViewModel Picker { get; }

        public FirstRunWizardViewModel Wizard { get; }

        public List<string> Events { get; } = [];

        public void Next() => Presets.Run(() => Wizard.NextCommand.ExecuteAsync(null));

        public void Back() => Presets.Run(() => Wizard.BackCommand.ExecuteAsync(null));

        public void Finish() => Presets.Run(() => Wizard.FinishCommand.ExecuteAsync(null));

        public void Skip() => Presets.Run(() => Wizard.SkipCommand.ExecuteAsync(null));

        public void UseNetwork() => Presets.Run(() => Wizard.UseNetworkCommand.ExecuteAsync(null));

        public void Choose(string id) => Wizard.Chosen = Wizard.Choices.Single(c => c.Id == id);

        /// <summary>Moves fake time on and runs what it posted.</summary>
        public void Advance(TimeSpan by)
        {
            Main.Time.Advance(by);
            Presets.Pump(() => true, "advance");
        }

        public string[] MutatingCalls() => Main.CallsOf(Mutating);

        public void Dispose()
        {
            Wizard.Dispose();
            Picker.Dispose();
            Tips.Dispose();
            Presets.Dispose();
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ShouldShowOnlyOnFirstRun()
    {
        Assert.IsTrue(FirstRunWizardViewModel.ShouldShowAtStartup(new AppSettings(), skipOnboarding: false));
        Assert.IsFalse(FirstRunWizardViewModel.ShouldShowAtStartup(new AppSettings(), skipOnboarding: true));
        Assert.IsFalse(FirstRunWizardViewModel.ShouldShowAtStartup(new AppSettings { FirstRunCompleted = true }, skipOnboarding: false));
        Assert.IsFalse(FirstRunWizardViewModel.ShouldShowAtStartup(new AppSettings { FirstRunCompleted = true }, skipOnboarding: true));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SkipMarksCompleteAndSendsNothing()
    {
        using var rig = new WizardRig(TestContext);
        rig.Next();
        Assert.AreEqual(WizardStep.Radio, rig.Wizard.Step);

        rig.Skip();

        Assert.IsTrue(rig.Main.Store.Current.FirstRunCompleted);
        CollectionAssert.AreEqual((string[])["closed"], rig.Events, "closed, and no tip");
        Assert.IsEmpty(rig.MutatingCalls(), string.Join(" | ", rig.Engine.Calls));
        Assert.IsNull(rig.Main.Store.Current.LastPreset);
        Assert.IsFalse(rig.Wizard.NextCommand.CanExecute(null));
        Assert.IsFalse(rig.Wizard.SkipCommand.CanExecute(null), "once only");
        int probes = rig.Driver.Probes;
        rig.Advance(TimeSpan.FromSeconds(10));
        Assert.AreEqual(probes, rig.Driver.Probes, "no probing after it closed");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NothingSentBeforeFinish()
    {
        using var rig = new WizardRig(TestContext);
        Assert.AreEqual(WizardStep.Welcome, rig.Wizard.Step);
        Assert.IsFalse(rig.Wizard.BackCommand.CanExecute(null));
        Assert.AreEqual("fm-broadcast", rig.Wizard.Chosen?.Id);

        rig.Next();
        Assert.AreEqual(RadioFinding.Ready, rig.Wizard.Finding);
        rig.Next();
        Assert.AreEqual(WizardStep.Listen, rig.Wizard.Step);
        rig.Choose("airband");
        rig.Next();
        Assert.AreEqual(WizardStep.Ready, rig.Wizard.Step);
        Assert.IsFalse(rig.Wizard.NextCommand.CanExecute(null), "Finish, not Next, on the last page");
        Assert.IsTrue(rig.Wizard.FinishCommand.CanExecute(null));
        StringAssert.Contains(rig.Wizard.Summary, "Airband");
        Assert.AreEqual("Start listening", rig.Wizard.FinishText);
        rig.Back();
        rig.Back();
        rig.Back();
        Assert.AreEqual(WizardStep.Welcome, rig.Wizard.Step);
        rig.Next();
        rig.Next();
        rig.Choose("custom");
        rig.Next();
        rig.Advance(TimeSpan.FromSeconds(30));

        Assert.IsEmpty(rig.MutatingCalls(), string.Join(" | ", rig.Engine.Calls));
        Assert.IsGreaterThanOrEqualTo(2, rig.Driver.Probes, "only the radio is probed, on each visit to its page");
        Assert.IsFalse(rig.Main.Store.Current.FirstRunCompleted);
        Assert.IsNull(rig.Main.Store.Current.LastPreset);
        Assert.IsEmpty(rig.Events);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ReadyDongleFinishSelectsRtlSdrAppliesPresetAndStarts()
    {
        using var rig = new WizardRig(TestContext);
        Assert.AreEqual("File", rig.Main.Main.SelectedSource);
        rig.Next();
        rig.Next();
        rig.Next();

        rig.Finish();

        string[] calls = rig.MutatingCalls();
        int select = Array.IndexOf(calls, "SelectSourceAsync(RTL-SDR)");
        int mode = Array.IndexOf(calls, "SetValueAsync(Radio, mode, \"WFM\")");
        int bandwidth = Array.IndexOf(calls, "SetValueAsync(Radio, bandwidth, 150000)");
        int start = Array.IndexOf(calls, "StartAsync");
        Assert.IsTrue(select == 0 && mode > select && bandwidth > mode && start > bandwidth && start == calls.Length - 1, string.Join(" | ", calls));
        Assert.AreEqual("RTL-SDR", rig.Main.Main.SelectedSource);
        Assert.AreEqual(RunState.Running, rig.Main.Main.RunState);
        Assert.IsTrue(rig.Main.Store.Current.FirstRunCompleted);
        Assert.AreEqual("fm-broadcast", rig.Main.Store.Current.LastPreset, "the picker shows what the wizard applied");
        CollectionAssert.AreEqual((string[])["closed", "tip:tune"], rig.Events);
    }

    /// <summary>The window closing (the wizard disposed) while Finish applies the preset: the engine is never started.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ClosedMidFinishNeverStarts()
    {
        using var rig = new WizardRig(TestContext);
        rig.Next();
        rig.Next();
        rig.Next();
        var gate = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        rig.Engine.SetValueGate = gate.Task;

        Task finish = rig.Presets.Start(async () =>
        {
            await rig.Wizard.FinishCommand.ExecuteAsync(null).ConfigureAwait(true);
            return 0;
        });
        rig.Presets.Pump(() => rig.Engine.CountCalls("SetValueAsync") > 0, "the preset to start applying");

        rig.Wizard.Dispose(); // the window closes
        rig.Engine.SetValueGate = null;
        gate.SetResult();
        rig.Presets.Pump(() => finish.IsCompleted, "Finish");

        Assert.AreEqual(0, rig.Engine.CountCalls("StartAsync"), string.Join(" | ", rig.MutatingCalls()));
        Assert.AreEqual(RunState.Stopped, rig.Main.Main.RunState);
        Assert.IsFalse(rig.Events.Contains("closed"), "a disposed wizard raises nothing");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void JustExploreStartsWithoutPreset()
    {
        using var rig = new WizardRig(TestContext);
        rig.Next();
        rig.Next();
        rig.Choose("custom");
        Assert.AreEqual("Just explore", rig.Wizard.Chosen?.Label);
        Assert.IsTrue(rig.Wizard.Chosen?.IsCustom);
        rig.Next();
        StringAssert.Contains(rig.Wizard.Summary, "explore");

        rig.Finish();

        CollectionAssert.AreEqual((string[])["SelectSourceAsync(RTL-SDR)", "StartAsync"], rig.MutatingCalls());
        Assert.IsNull(rig.Main.Store.Current.LastPreset);
        Assert.IsTrue(rig.Main.Store.Current.FirstRunCompleted);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ChoicesAreBeginnerPresetsThenJustExplore()
    {
        using var rig = new WizardRig(TestContext);
        string[] ids = [.. rig.Wizard.Choices.Select(c => c.Id)];
        Assert.AreEqual("fm-broadcast", ids[0]);
        Assert.AreEqual("custom", ids[^1]);
        CollectionAssert.DoesNotContain(ids, "adsb", "info-only presets aren't a choice");
        Assert.HasCount(11, ids);
        Assert.ThrowsExactly<ArgumentException>(() => rig.Wizard.Chosen = new Presets.PresetItem("x", "x", "", false));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NeedsDriverShowsDriverPage()
    {
        using var rig = new WizardRig(TestContext, RadioFinding.NeedsDriver);
        rig.Next();

        Assert.AreEqual(RadioFinding.NeedsDriver, rig.Wizard.Finding);
        Assert.AreSame(rig.Driver, rig.Wizard.Driver, "the inline driver page is the radio check itself");
        Assert.AreEqual(HelpPack.Embedded.Text(HelpKeys.WizardRadioNeedsDriver), rig.Wizard.FindingText);
        Assert.AreEqual("Set it up later", rig.Wizard.NextText);
        Assert.IsTrue(rig.Wizard.NextCommand.CanExecute(null));
        rig.Advance(TimeSpan.FromSeconds(10));
        Assert.AreEqual(1, rig.Driver.Probes, "a found dongle isn't probed again");

        // The driver page installs and re-probes: the wizard follows it.
        rig.Driver.Next = RadioFinding.Ready;
        rig.Driver.Finding = RadioFinding.Ready;
        Assert.AreEqual(RadioFinding.Ready, rig.Wizard.Finding);
        Assert.AreEqual("Next", rig.Wizard.NextText);
        rig.Driver.Finding = RadioFinding.NeedsDriver;

        rig.Next();
        rig.Next();
        Assert.AreEqual("Finish", rig.Wizard.FinishText);
        rig.Finish();
        string[] calls = rig.MutatingCalls();
        Assert.IsFalse(calls.Any(c => c.StartsWith("SelectSourceAsync", StringComparison.Ordinal) || c == "StartAsync"), string.Join(" | ", calls));
        CollectionAssert.Contains(calls, "SetValueAsync(Radio, mode, \"WFM\")", "the preset still applies");
        Assert.IsTrue(rig.Main.Store.Current.FirstRunCompleted);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NotFoundLooksAgainEveryTwoSeconds()
    {
        using var rig = new WizardRig(TestContext, RadioFinding.NotFound);
        rig.Next();
        Assert.AreEqual(RadioFinding.NotFound, rig.Wizard.Finding);
        Assert.AreEqual("Continue without a radio", rig.Wizard.NextText);
        Assert.IsTrue(rig.Wizard.NextCommand.CanExecute(null));
        Assert.AreEqual(1, rig.Driver.Probes);

        rig.Advance(TimeSpan.FromSeconds(2));
        rig.Advance(TimeSpan.FromSeconds(2));
        Assert.AreEqual(3, rig.Driver.Probes, "3 probes in 4 s");

        rig.Driver.Next = RadioFinding.Ready;
        rig.Advance(TimeSpan.FromSeconds(2));
        Assert.AreEqual(RadioFinding.Ready, rig.Wizard.Finding, "plugged in: found on the next look");
        Assert.AreEqual(HelpPack.Embedded.Text(HelpKeys.WizardRadioReady), rig.Wizard.FindingText);
        rig.Advance(TimeSpan.FromSeconds(10));
        Assert.AreEqual(4, rig.Driver.Probes, "found: no more looking");

        rig.Driver.Next = RadioFinding.NotFound;
        rig.Back();
        rig.Next();
        Assert.AreEqual(RadioFinding.NotFound, rig.Wizard.Finding);
        rig.Next();
        Assert.AreEqual(WizardStep.Listen, rig.Wizard.Step);
        int probes = rig.Driver.Probes;
        rig.Advance(TimeSpan.FromSeconds(10));
        Assert.AreEqual(probes, rig.Driver.Probes, "it stops after leaving the step");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SlowProbesNeverOverlap()
    {
        using var rig = new WizardRig(TestContext, RadioFinding.NotFound);
        rig.Driver.Delay = TimeSpan.FromSeconds(4);
        rig.Next();
        Assert.AreEqual(RadioFinding.Looking, rig.Wizard.Finding);
        Assert.IsFalse(rig.Wizard.NextCommand.CanExecute(null), "Next waits for the first look");
        Assert.AreEqual(1, rig.Driver.InFlight);

        for (int s = 0; s < 30; s++)
        {
            rig.Advance(TimeSpan.FromSeconds(1));
        }

        Assert.AreEqual(1, rig.Driver.MaxInFlight, "never two probes at once");
        Assert.IsGreaterThanOrEqualTo(4, rig.Driver.Probes);
        for (int i = 1; i < rig.Driver.Starts.Count; i++)
        {
            Assert.AreEqual(rig.Driver.Ends[i - 1] + FirstRunWizardViewModel.LookAgainEvery, rig.Driver.Starts[i],
                $"probe {i} starts 2 s after probe {i - 1} completed");
        }

        // Leaving and coming back while a probe is out doesn't start a second one.
        rig.Back();
        rig.Next();
        rig.Advance(TimeSpan.FromSeconds(10));
        Assert.AreEqual(1, rig.Driver.MaxInFlight);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NetworkChoiceSelectsRtlTcpRevealsHostAndDoesNotStart()
    {
        const string schema = "{\"owner\":\"source.RTL-TCP\",\"settings\":[{\"default\":\"localhost\",\"group\":\"Network\"," +
            "\"help\":{\"detail\":\"d\",\"effect\":\"e\",\"short\":\"The computer running rtl_tcp.\",\"whenToChange\":\"w\"},\"key\":\"host\"," +
            "\"label\":\"Server\",\"max\":0,\"min\":0,\"options\":[],\"readOnly\":false,\"related\":[],\"step\":0,\"tier\":\"simple\",\"type\":\"string\"," +
            "\"unit\":\"\",\"value\":\"localhost\",\"visible\":true,\"visibleWhen\":\"\"}]}";
        using var rig = new WizardRig(TestContext, RadioFinding.NotFound, e =>
        {
            e.SourceNames.Add("RTL-TCP");
            e.SetSchema("source.RTL-TCP", schema);
        });
        var revealed = new List<SettingId>();
        rig.Main.Panel.RevealRequested += vm => revealed.Add(vm.Id);
        rig.Next();
        Assert.AreEqual(RadioFinding.NotFound, rig.Wizard.Finding);

        rig.UseNetwork();

        Assert.AreEqual(RadioFinding.Network, rig.Wizard.Finding);
        Assert.AreEqual("Next", rig.Wizard.NextText);
        int probes = rig.Driver.Probes;
        rig.Advance(TimeSpan.FromSeconds(10));
        Assert.AreEqual(probes, rig.Driver.Probes, "no more looking for a USB dongle");
        rig.Next();
        rig.Next();
        StringAssert.Contains(rig.Wizard.Summary, "rtl_tcp");

        rig.Finish();

        string[] calls = rig.MutatingCalls();
        Assert.AreEqual("SelectSourceAsync(RTL-TCP)", calls[0], string.Join(" | ", calls));
        Assert.IsFalse(calls.Contains("StartAsync"), "it doesn't start: the host comes first");
        Assert.AreEqual("RTL-TCP", rig.Main.Main.SelectedSource);
        CollectionAssert.AreEqual(new[] { new SettingId("source.RTL-TCP", "host") }, revealed);
        Assert.IsTrue(rig.Main.Store.Current.FirstRunCompleted);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void FinishRequestsTuneTip()
    {
        using var rig = new WizardRig(TestContext);
        var shown = new List<TipRequest>();
        rig.Tips.ShowRequested += shown.Add;
        rig.Next();
        rig.Next();
        rig.Next();

        rig.Finish();

        TipRequest tip = shown.Single();
        Assert.AreEqual(TipIds.Tune, tip.Id);
        Assert.AreEqual(TipTargets.Waterfall, tip.Target);
        Assert.AreEqual("Click a bright line to tune to it.", tip.Text.Text);
        CollectionAssert.AreEqual((string[])["closed", "tip:tune"], rig.Events, "the tip follows the close");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void FinishWithFailedStartStillCompletes()
    {
        using var rig = new WizardRig(TestContext);
        rig.Engine.FailNext("StartAsync", EngineStatus.Device, "usb_claim_interface error -3");
        rig.Next();
        rig.Next();
        rig.Next();

        rig.Finish();

        Assert.AreEqual(1, rig.Engine.CountCalls("StartAsync"));
        Assert.AreEqual(RunState.Stopped, rig.Main.Main.RunState);
        Assert.IsTrue(rig.Main.Store.Current.FirstRunCompleted);
        CollectionAssert.Contains(rig.Events, "closed");
        Assert.IsTrue(rig.Main.Main.Notifications.Visible.Any(n => n.Id == "start-failed"), "the start-failed notification takes over");
        Assert.IsFalse(rig.Wizard.FinishCommand.CanExecute(null));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void BackKeepsChoice()
    {
        using var rig = new WizardRig(TestContext);
        rig.Next();
        rig.Next();
        rig.Choose("marine-vhf");
        rig.Next();
        StringAssert.Contains(rig.Wizard.Summary, "Marine VHF");

        rig.Back();
        Assert.AreEqual(WizardStep.Listen, rig.Wizard.Step);
        Assert.AreEqual("marine-vhf", rig.Wizard.Chosen?.Id);
        rig.Back();
        Assert.AreEqual(WizardStep.Radio, rig.Wizard.Step);
        rig.Next();
        rig.Next();
        Assert.AreEqual("marine-vhf", rig.Wizard.Chosen?.Id);

        rig.Finish();
        CollectionAssert.Contains(rig.MutatingCalls(), "SetValueAsync(Radio, mode, \"NFM\")");
        Assert.AreEqual("marine-vhf", rig.Main.Store.Current.LastPreset);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void FinishShowsPresetInPicker()
    {
        // No radio, so nothing starts after the preset: a start's own changes would recompute the picker by chance.
        // The radio starts in AM, so the apply waits for the WFM echo and nothing else arrives after LastPreset is saved.
        using var rig = new WizardRig(TestContext, RadioFinding.NotFound);
        rig.Presets.SetRadio("mode", "\"AM\"");
        rig.Engine.ClearCalls();
        Assert.AreSame(rig.Picker.Custom, rig.Picker.Current);
        Assert.AreEqual(100_000_000d, rig.Main.Main.TunedHz, "the default centre is inside the FM band");
        rig.Next();
        rig.Next();
        rig.Next();

        rig.Finish();

        Assert.AreEqual(RunState.Stopped, rig.Main.Main.RunState);
        Assert.AreEqual("fm-broadcast", rig.Main.Store.Current.LastPreset);
        Assert.AreEqual("fm-broadcast", rig.Picker.Current.Id, "the picker shows what the wizard applied");
        Assert.IsFalse(rig.Picker.IsApplying);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void FinishOnFixedCentreKeepsNotTunedPresetCurrent()
    {
        using var rig = new WizardRig(TestContext, RadioFinding.NotFound, e => e.CenterLocked = true);
        rig.Next();
        rig.Next();
        rig.Choose("airband");
        rig.Next();

        rig.Finish();

        Assert.AreEqual("File", rig.Main.Main.SelectedSource);
        Assert.AreEqual("airband", rig.Main.Store.Current.LastPreset);
        Assert.AreEqual("airband", rig.Picker.Current.Id, "set up for Airband even though the recording can't be tuned there (R9)");

        rig.Presets.Run(() => rig.Main.Main.TuneAsync(100_200_000));
        Assert.AreSame(rig.Picker.Custom, rig.Picker.Current, "moving inside the recording leaves the preset");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NetworkThenBackAndNextLooksAgain()
    {
        using var rig = new WizardRig(TestContext, RadioFinding.NotFound);
        rig.Next();
        rig.UseNetwork();
        Assert.AreEqual(RadioFinding.Network, rig.Wizard.Finding);
        int probes = rig.Driver.Probes;

        rig.Back();
        Assert.AreEqual(WizardStep.Welcome, rig.Wizard.Step);
        rig.Next();

        Assert.AreEqual(probes + 1, rig.Driver.Probes, "the radio page probes again on entry");
        Assert.AreEqual(RadioFinding.NotFound, rig.Wizard.Finding, "the network choice is reset, and the probe's answer shows");
        rig.Advance(FirstRunWizardViewModel.LookAgainEvery);
        Assert.AreEqual(probes + 2, rig.Driver.Probes, "and it keeps looking");

        rig.Driver.Next = RadioFinding.Ready;
        rig.Advance(FirstRunWizardViewModel.LookAgainEvery);
        Assert.AreEqual(RadioFinding.Ready, rig.Wizard.Finding);
        Assert.IsTrue(rig.Wizard.UseNetworkCommand.CanExecute(null), "the network can be chosen again");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void DisposedWizardRaisesNothing()
    {
        using var rig = new WizardRig(TestContext, RadioFinding.NotFound);
        rig.Next();
        int probes = rig.Driver.Probes;
        var changed = new List<string?>();
        rig.Wizard.PropertyChanged += (_, e) => changed.Add(e.PropertyName);

        rig.Wizard.Dispose();
        rig.Advance(TimeSpan.FromSeconds(10));
        rig.Skip();
        rig.Driver.Finding = RadioFinding.Ready;

        Assert.AreEqual(probes, rig.Driver.Probes, "the look-again timer stopped");
        Assert.IsEmpty(rig.Events, string.Join(",", rig.Events));
        Assert.IsEmpty(changed, string.Join(",", changed));
        Assert.IsFalse(rig.Main.Store.Current.FirstRunCompleted);
    }
}
