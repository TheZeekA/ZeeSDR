// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class SquelchToolbarViewModelTests
{
    private const string Radio = "Radio";
    private static readonly SettingId Enabled = new(Radio, "squelchEnabled");
    private static readonly SettingId Level = new(Radio, "squelchLevel");

    public TestContext TestContext { get; set; } = null!;

    private MainViewModelTests.MainRig Rig()
    {
        var rig = new MainViewModelTests.MainRig(TestContext);
        Assert.IsTrue(rig.Init().Ok);
        rig.Engine.ClearCalls();
        return rig;
    }

    private static string[] Writes(MainViewModelTests.MainRig rig) => rig.CallsOf("SetValueAsync", "SetValueCoalesced");

    [TestMethod]
    public void ToolbarLabelsAndNamesComeFromThePack()
    {
        HelpPack p = HelpPack.Embedded;
        Assert.AreEqual("Gain", p.Text(HelpKeys.GainLabel));
        Assert.AreEqual("Squelch", p.Text(HelpKeys.SquelchLabel));
        Assert.AreEqual("Gain, automatic", p.Text(HelpKeys.GainAutoName));
        Assert.AreEqual("Squelch level", p.Text(HelpKeys.SquelchSliderName));
        Assert.AreEqual("Squelch on/off", p.Text(HelpKeys.SquelchOverflowOnOff));
        Assert.AreNotEqual(p.Text("accessKeys.gain"), p.Text("accessKeys.squelch"), "the Alt keys differ");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void StartsOffWithTheRadiosOwnRange()
    {
        using MainViewModelTests.MainRig rig = Rig();
        SquelchToolbarViewModel q = rig.Main.Squelch;
        Assert.IsTrue(q.IsAvailable);
        Assert.IsFalse(q.IsOn, "off by default");
        Assert.IsFalse(q.ShowSlider, "the slider waits for on");
        Assert.IsTrue(rig.Catalog.TryGet(Level, out SettingDescriptor d));
        Assert.AreEqual(d.Min, q.Minimum);
        Assert.AreEqual(d.Max, q.Maximum);
        Assert.IsGreaterThan(0, q.Step);
        StringAssert.Contains(q.Tooltip, "Raise it until the hiss stops");
        Assert.AreEqual("Off", q.SwitchText);
        Assert.IsEmpty(Writes(rig), "showing it sends nothing");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SwitchAndSliderWriteTheRadioAndTheRowFollows()
    {
        using MainViewModelTests.MainRig rig = Rig();
        SquelchToolbarViewModel q = rig.Main.Squelch;

        q.IsOn = true;
        rig.Ui.RunAll();
        CollectionAssert.AreEqual((string[])["SetValueCoalesced(Radio, squelchEnabled, true)"], Writes(rig));
        Assert.AreEqual("true", rig.Catalog.ValueOf(Enabled).GetRawText());
        rig.Ui.RunAll();
        Assert.IsTrue(q.ShowSlider, "the level row shows once the squelch is on");
        Assert.AreEqual("On", q.SwitchText);

        q.LevelDb = -60;
        Assert.AreEqual(-60, rig.Catalog.ValueOf(Level).GetDouble(), 0.001);
        Assert.AreEqual(-60, rig.Panel.Find(Level)!.NumberValue, 0.001, "the Radio section's row shows the same level");
        StringAssert.Contains(q.ValueText, "-60 dB");

        q.LevelDb = 50; // out of range: clamped to the radio's own maximum
        Assert.AreEqual(q.Maximum, rig.Catalog.ValueOf(Level).GetDouble(), 0.001);

        q.IsOn = false;
        Assert.AreEqual("false", rig.Catalog.ValueOf(Enabled).GetRawText());
        Assert.IsFalse(q.ShowSlider);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void FollowsThePanelWithoutWritingBack()
    {
        using MainViewModelTests.MainRig rig = Rig();
        SquelchToolbarViewModel q = rig.Main.Squelch;

        Assert.IsTrue(rig.Complete(rig.Engine.SetValueAsync(Radio, "squelchEnabled", "true")).Ok);
        Assert.IsTrue(rig.Complete(rig.Engine.SetValueAsync(Radio, "squelchLevel", "-70")).Ok);
        rig.Ui.RunAll();
        rig.Engine.ClearCalls();
        Assert.IsTrue(q.IsOn);
        Assert.IsTrue(q.ShowSlider);
        Assert.AreEqual(-70, q.LevelDb, 0.001);

        // The same value again, or the slider echoing a value back, is not a new write.
        q.LevelDb = -70;
        q.LevelDb = -69.5;
        q.IsOn = true;
        rig.Ui.RunAll();
        Assert.IsEmpty(Writes(rig), "no feedback loop");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void HiddenWhereTheRadioShowsNoSquelch()
    {
        using MainViewModelTests.MainRig rig = Rig();
        SquelchToolbarViewModel q = rig.Main.Squelch;
        Assert.IsTrue(q.IsAvailable);

        Assert.IsTrue(rig.Complete(rig.Engine.SetValueAsync(Radio, "mode", "\"CW\"")).Ok);
        Assert.IsFalse(q.IsAvailable, "CW has no squelch: nothing on the toolbar");
        Assert.AreEqual(HelpPack.Embedded.Text(HelpKeys.SquelchUnavailable), q.UnavailableText);
        rig.Engine.ClearCalls();
        q.IsOn = true; // nothing to write to
        q.LevelDb = -50;
        Assert.IsEmpty(Writes(rig));

        Assert.IsTrue(rig.Complete(rig.Engine.SetValueAsync(Radio, "mode", "\"NFM\"")).Ok);
        Assert.IsTrue(q.IsAvailable, "it comes back with a mode that has squelch");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SliderHidesWhileTheLevelRowIsHidden()
    {
        using MainViewModelTests.MainRig rig = Rig();
        SquelchToolbarViewModel q = rig.Main.Squelch;
        q.IsOn = true;
        rig.Ui.RunAll();
        Assert.IsTrue(q.ShowSlider);

        // A tone squelch has no level row: the switch stays, the slider goes.
        Assert.IsTrue(rig.Complete(rig.Engine.SetValueAsync(Radio, "squelchMode", "\"ctcss_mute\"")).Ok);
        Assert.IsTrue(q.IsAvailable);
        Assert.IsTrue(q.IsOn);
        Assert.IsFalse(q.ShowSlider);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void FollowsADifferentRangeFromTheRadio()
    {
        using MainViewModelTests.MainRig rig = Rig();
        SquelchToolbarViewModel q = rig.Main.Squelch;
        rig.Catalog.ReplaceOwner(Radio, [.. rig.Catalog.SettingsOf(Radio).Select(s => s.Id == Level ? s with { Min = -90, Max = -10 } : s)],
            new Dictionary<string, JsonElement>
            {
                [Enabled.Key] = JsonDocument.Parse("false").RootElement.Clone(),
                [Level.Key] = JsonDocument.Parse("-50").RootElement.Clone(),
            });
        Assert.AreEqual(-90, q.Minimum);
        Assert.AreEqual(-10, q.Maximum);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void PresetsSetTheSwitchAndTheToolbarNeverWritesDuringThem()
    {
        using var rig = new PresetRig(TestContext);
        SquelchToolbarViewModel q = rig.Main.Main.Squelch;
        rig.Apply("fm-broadcast");
        rig.SetRadio("squelchEnabled", "true");
        Assert.IsTrue(q.IsOn, "the toolbar shows a squelch turned on elsewhere");

        // A preset that doesn't name a squelch puts it back to off, and the toolbar shows that.
        rig.Apply("marine-vhf");
        rig.Main.Ui.RunAll();
        Assert.AreEqual("false", rig.ValueOf(Radio, "squelchEnabled"));
        Assert.IsFalse(q.IsOn);

        // The toolbar sent nothing of its own: every squelch write came from the preset.
        Assert.IsTrue(q.IsAvailable);
        rig.Engine.ClearCalls();
        rig.Main.Ui.RunAll();
        Assert.IsEmpty(rig.Sent());
    }
}
