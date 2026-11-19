// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Presets;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class PresetPickerTests
{
    private static readonly bool[] TrueThenFalse = [true, false];

    public TestContext TestContext { get; set; } = null!;

    private static PresetPickerViewModel NewPicker(PresetRig rig) =>
        new(rig.Presets, rig.Applier, rig.Main.Main, rig.Main.Catalog, rig.Main.Store, HelpPack.Embedded);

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

        PresetResult info = Choose(rig, picker, "adsb");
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
