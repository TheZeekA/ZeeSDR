// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Presets;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class GainToolbarViewModelTests
{
    private const string Rtl = "source.RTL-SDR";
    private static readonly SettingId Mode = new(Rtl, "gainMode");
    private static readonly SettingId Gain = new(Rtl, "gain");

    public TestContext TestContext { get; set; } = null!;

    private MainViewModelTests.MainRig Rig(string source = "RTL-SDR")
    {
        var rig = new MainViewModelTests.MainRig(TestContext);
        Assert.IsTrue(rig.Init().Ok);
        if (rig.Main.SelectedSource != source)
        {
            rig.Complete(rig.Main.SelectSourceAsync(source));
        }

        rig.Engine.ClearCalls();
        return rig;
    }

    private static string[] Writes(MainViewModelTests.MainRig rig) => rig.CallsOf("SetValueAsync", "SetValueCoalesced");

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void StartsInAutoWithTheSourcesOwnRange()
    {
        using MainViewModelTests.MainRig rig = Rig();
        GainToolbarViewModel g = rig.Main.Gain;
        Assert.IsTrue(g.IsAvailable);
        Assert.IsTrue(g.IsAuto, "auto is the default");
        Assert.IsFalse(g.ShowSlider, "the slider waits for manual");
        Assert.IsTrue(rig.Catalog.TryGet(Gain, out SettingDescriptor d));
        Assert.AreEqual(d.Min, g.Minimum);
        Assert.AreEqual(d.Max, g.Maximum);
        Assert.IsGreaterThan(0, g.Step);
        StringAssert.Contains(g.Tooltip, "smear across the screen");
        Assert.IsEmpty(Writes(rig), "showing it sends nothing");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ManualAndAutoWriteTheSourceAndShowTheSlider()
    {
        using MainViewModelTests.MainRig rig = Rig();
        GainToolbarViewModel g = rig.Main.Gain;

        g.IsAuto = false;
        CollectionAssert.AreEqual((string[])["SetValueCoalesced(source.RTL-SDR, gainMode, \"manual\")"], Writes(rig));
        Assert.AreEqual("\"manual\"", rig.Catalog.ValueOf(Mode).GetRawText());
        Assert.IsTrue(g.ShowSlider);

        g.GainDb = 20;
        Assert.AreEqual(20, rig.Catalog.ValueOf(Gain).GetDouble(), 0.001);
        StringAssert.Contains(g.ValueText, "20.0 dB");

        g.IsAuto = true;
        Assert.AreEqual("\"auto\"", rig.Catalog.ValueOf(Mode).GetRawText());
        Assert.IsFalse(g.ShowSlider);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void FollowsTheSidePanelsSettingWithoutWritingBack()
    {
        using MainViewModelTests.MainRig rig = Rig();
        GainToolbarViewModel g = rig.Main.Gain;
        var seen = new List<string?>();
        g.PropertyChanged += (_, e) => seen.Add(e.PropertyName);

        // The panel (or the engine) changes the setting: the toolbar follows and sends nothing.
        Assert.IsTrue(rig.Complete(rig.Engine.SetValueAsync(Rtl, "gainMode", "\"manual\"")).Ok);
        Assert.IsTrue(rig.Complete(rig.Engine.SetValueAsync(Rtl, "gain", "35")).Ok);
        rig.Engine.ClearCalls();
        Assert.IsFalse(g.IsAuto);
        Assert.IsTrue(g.ShowSlider);
        Assert.AreEqual(35, g.GainDb, 0.001);

        // And the other way: the toolbar's change reaches the panel's row.
        g.GainDb = 12;
        SettingViewModel row = rig.Panel.Find(Gain)!;
        Assert.AreEqual(12, row.NumberValue, 0.001);

        // The slider echoing the value back (or the same value again) is not a new write.
        rig.Engine.ClearCalls();
        g.GainDb = 12;
        g.GainDb = 12.2;
        Assert.IsEmpty(Writes(rig), "no feedback loop");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void HiddenWhenTheSourceHasNoGain()
    {
        using MainViewModelTests.MainRig rig = Rig("File");
        GainToolbarViewModel g = rig.Main.Gain;
        Assert.IsFalse(g.IsAvailable);
        Assert.IsFalse(g.ShowSlider);
        Assert.AreEqual(HelpPack.Embedded.Text(HelpKeys.GainUnavailable), g.UnavailableText);
        g.IsAuto = false; // nothing to write to
        g.GainDb = 10;
        Assert.IsEmpty(Writes(rig));

        rig.Complete(rig.Main.SelectSourceAsync("RTL-SDR"));
        Assert.IsTrue(g.IsAvailable, "it comes back with a source that has gain");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void FollowsADifferentRangeFromTheSource()
    {
        using MainViewModelTests.MainRig rig = Rig();
        GainToolbarViewModel g = rig.Main.Gain;
        Assert.IsTrue(rig.Catalog.TryGet(Gain, out SettingDescriptor d));
        // A tuner that reports a narrower range (another dongle chosen): the toolbar takes it.
        rig.Catalog.ReplaceOwner(Rtl, [.. rig.Catalog.SettingsOf(Rtl).Select(s => s.Id == Gain ? s with { Min = 0.9, Max = 40.2 } : s)],
            new Dictionary<string, JsonElement>
            {
                [Mode.Key] = JsonDocument.Parse("\"auto\"").RootElement.Clone(),
                [Gain.Key] = JsonDocument.Parse("20").RootElement.Clone(),
            });
        Assert.AreEqual(0.9, g.Minimum);
        Assert.AreEqual(40.2, g.Maximum);
        Assert.AreNotEqual(d.Max, g.Maximum);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void PresetsNeverWriteTheGain()
    {
        using var rig = new PresetRig(TestContext);
        foreach (Preset p in rig.Presets.All)
        {
            rig.Engine.ClearCalls();
            rig.Apply(p);
            Assert.IsFalse(rig.Main.CallsOf("SetValueAsync", "SetValueCoalesced")
                .Any(c => c.Contains("gain", StringComparison.OrdinalIgnoreCase)), p.Id + ": " + string.Join(" | ", rig.Engine.Calls));
        }
    }
}
