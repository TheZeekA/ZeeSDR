// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Presets;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class PresetPickerTests
{
    private static readonly bool[] TrueThenFalse = [true, false];

    public TestContext TestContext { get; set; } = null!;

    private static PresetPickerViewModel NewPicker(PresetRig rig, PresetCatalog? presets = null) =>
        new(presets ?? rig.Presets, rig.Applier, rig.Main.Main, rig.Main.Catalog, rig.Main.Store, HelpPack.Embedded);

    private static PresetResult Choose(PresetRig rig, PresetPickerViewModel picker, string id)
    {
        PresetResult? result = null;
        picker.Applied += r => result = r;
        rig.Run(() => picker.ChooseCommand.ExecuteAsync(picker.Items.Single(i => i.Id == id)));
        Assert.IsNotNull(result, "Applied was raised");
        return result;
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void LoadingSendsNothing()
    {
        using var rig = new PresetRig(TestContext);
        using PresetPickerViewModel picker = NewPicker(rig);
        for (int i = 0; i < 10; i++)
        {
            picker.Recompute();
        }

        rig.Main.Store.Update(a => a.LastPreset = "fm-broadcast");
        picker.Recompute();
        rig.Main.Ui.RunAll();

        Assert.IsEmpty(rig.Engine.Calls, string.Join(" | ", rig.Engine.Calls));
        Assert.AreEqual(0, rig.Applier.AppliedCount);
        Assert.AreEqual("fm-broadcast", picker.Current.Id, "WFM at 100 MHz is FM broadcast");
        Assert.HasCount(11, picker.Items);
        Assert.AreSame(picker.Custom, picker.Items[^1]);
        Assert.AreEqual("Custom", picker.Custom.Label);
        Assert.IsTrue(picker.Custom.IsCustom);
        Assert.AreEqual("fm-broadcast", picker.Items[0].Id);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ChoosingCustomSendsNothing()
    {
        using var rig = new PresetRig(TestContext);
        using PresetPickerViewModel picker = NewPicker(rig);
        bool applied = false;
        picker.Applied += _ => applied = true;

        rig.Run(() => picker.ChooseCommand.ExecuteAsync(picker.Custom));

        Assert.IsEmpty(rig.Engine.Calls);
        Assert.IsFalse(applied);
        Assert.IsNull(rig.Main.Store.Current.LastPreset);
        Assert.AreSame(picker.Custom, picker.Current);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void CurrentBecomesCustomWhenTunedAway()
    {
        using var rig = new PresetRig(TestContext);
        using PresetPickerViewModel picker = NewPicker(rig);
        Assert.AreEqual(PresetOutcome.Applied, Choose(rig, picker, "fm-broadcast").Outcome);
        Assert.AreEqual("fm-broadcast", picker.Current.Id);

        rig.Run(() => rig.Main.Main.TuneAsync(95_000_000));
        Assert.AreEqual("fm-broadcast", picker.Current.Id, "still inside the FM band");

        rig.Run(() => rig.Main.Main.TuneAsync(125_000_000));
        Assert.AreSame(picker.Custom, picker.Current);
        Assert.AreEqual("fm-broadcast", rig.Main.Store.Current.LastPreset, "tuning away doesn't forget the last preset");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ChoiceSavesLastPreset()
    {
        using var rig = new PresetRig(TestContext);
        using PresetPickerViewModel picker = NewPicker(rig);
        var applying = new List<bool>();
        picker.PropertyChanged += (_, e) =>
        {
            if (e.PropertyName == nameof(PresetPickerViewModel.IsApplying))
            {
                applying.Add(picker.IsApplying);
            }
        };

        PresetResult r = Choose(rig, picker, "airband");

        Assert.AreEqual(PresetOutcome.Applied, r.Outcome, r.Message);
        Assert.AreEqual("airband", rig.Main.Store.Current.LastPreset);
        Assert.AreEqual("airband", picker.Current.Id);
        CollectionAssert.AreEqual(TrueThenFalse, applying);
        Assert.IsFalse(picker.IsApplying);

        string userDir = TestPaths.NewTempDir("userpresets");
        File.WriteAllText(Path.Combine(userDir, "info.json"),
            "{\"schema\":\"zeesdr-preset/1\",\"id\":\"info\",\"label\":\"Info\",\"description\":\"Just words.\",\"rangesHz\":[[1000000,2000000]],\"infoOnly\":true}");
        using PresetPickerViewModel withInfo = NewPicker(rig, PresetCatalog.Load(PresetCatalogTests.ShippedDir, userDir, _ => { }));
        PresetResult info = Choose(rig, withInfo, "info");
        Assert.AreEqual(PresetOutcome.InfoOnly, info.Outcome);
        Assert.AreEqual("airband", rig.Main.Store.Current.LastPreset, "an info-only preset isn't saved");
        Assert.AreEqual("airband", picker.Current.Id);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void FailedChoiceIsNotSaved()
    {
        using var rig = new PresetRig(TestContext);
        using PresetPickerViewModel picker = NewPicker(rig);
        rig.Engine.FailNext("SetValueAsync", Engine.EngineStatus.Rejected, "nope");

        PresetResult r = Choose(rig, picker, "airband");

        Assert.AreEqual(PresetOutcome.Failed, r.Outcome);
        Assert.IsNull(rig.Main.Store.Current.LastPreset);
        Assert.AreSame(picker.Custom, picker.Current);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NotTunedStillSavesLastPreset()
    {
        using var rig = new PresetRig(TestContext, setup: e => e.CenterLocked = true);
        using PresetPickerViewModel picker = NewPicker(rig);

        PresetResult r = Choose(rig, picker, "airband");

        Assert.AreEqual(PresetOutcome.AppliedNotTuned, r.Outcome, r.Message);
        Assert.AreEqual("airband", rig.Main.Store.Current.LastPreset);
        Assert.AreEqual("airband", picker.Current.Id, "set up for Airband even though the recording can't be tuned there");

        rig.Run(() => rig.Main.Main.TuneAsync(100_200_000));
        Assert.AreSame(picker.Custom, picker.Current, "moving away inside the recording leaves the preset");
    }

    /// <summary>
    /// Owner bug (0.2.0-beta.5): "when I select a new preset from the dropdown it doesn't switch to it". A user's pick while
    /// another is still applying is never dropped: it waits and is applied next, the latest pick winning; two applies
    /// never overlap. A direct ApplyAsync from another path (the wizard) is still refused while one runs.
    /// </summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void PickWhileApplyingIsQueuedLatestWins()
    {
        using var rig = new PresetRig(TestContext);
        using PresetPickerViewModel picker = NewPicker(rig);
        var results = new List<PresetResult>();
        picker.Applied += results.Add;
        var gate = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        rig.Engine.SetValueGate = gate.Task;

        Task first = rig.Start(async () =>
        {
            await picker.ChooseCommand.ExecuteAsync(picker.Items.Single(i => i.Id == "airband")).ConfigureAwait(true);
            return 0;
        });
        Assert.IsTrue(picker.IsApplying, "the first pick is applying");
        int sentBefore = rig.Sent().Length;

        Assert.IsTrue(picker.ChooseCommand.CanExecute(picker.Items.Single(i => i.Id == "marine-vhf")), "the list may pick again at once");
        rig.Run(() => picker.ChooseCommand.ExecuteAsync(picker.Items.Single(i => i.Id == "fm-broadcast")));
        rig.Run(() => picker.ChooseCommand.ExecuteAsync(picker.Items.Single(i => i.Id == "marine-vhf")));
        Assert.AreEqual("marine-vhf", picker.Showing.Id, "the list shows the latest pick while it waits");
        PresetResult direct = rig.Run(() => picker.ApplyAsync(rig.Get("fm-broadcast")));

        Assert.AreEqual(PresetOutcome.Failed, direct.Outcome);
        Assert.AreEqual(PresetPickerViewModel.BusyMessage, direct.Message);
        Assert.AreEqual(sentBefore, rig.Sent().Length, "nothing more was sent while the first apply runs");
        Assert.IsTrue(picker.IsApplying, "a refused apply doesn't clear the running one's flag");

        rig.Engine.SetValueGate = null;
        gate.SetResult();
        rig.Pump(() => first.IsCompleted, "the first pick and the queued one");

        CollectionAssert.AreEqual((string[])["Set up for Airband (AM).", "Set up for Marine VHF."], results.Select(r => r.Message).ToArray(),
            "the first pick, then the latest; the one in between is skipped");
        Assert.AreEqual("marine-vhf", rig.Main.Store.Current.LastPreset);
        Assert.AreEqual("marine-vhf", picker.Current.Id);
        Assert.AreEqual("marine-vhf", picker.Showing.Id);
        Assert.IsFalse(picker.IsApplying);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void CurrentBecomesCustomOnModeChange()
    {
        using var rig = new PresetRig(TestContext);
        using PresetPickerViewModel picker = NewPicker(rig);
        Choose(rig, picker, "fm-broadcast");
        Assert.AreEqual("fm-broadcast", picker.Current.Id);

        rig.SetRadio("mode", "\"AM\"");

        Assert.AreSame(picker.Custom, picker.Current);
        Assert.AreEqual("fm-broadcast", rig.Main.Store.Current.LastPreset);
        rig.SetRadio("mode", "\"WFM\"");
        Assert.AreEqual("fm-broadcast", picker.Current.Id, "back on the preset's mode inside its band");
    }
}
