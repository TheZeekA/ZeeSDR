// SPDX-License-Identifier: GPL-3.0-or-later
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Definitions;

namespace ZeeSDR.App.Tests;

/// <summary>The toolbar's gain control (Auto switch and slider) in the real window, with the RTL-SDR source selected on the command line (no dongle needed; a source without gain shows nothing, which the Shell tests cover).</summary>
[TestClass]
public sealed class UiGainTests
{
    private static readonly TimeSpan FindTimeout = TimeSpan.FromSeconds(30);
    private static readonly TimeSpan ReactTimeout = TimeSpan.FromSeconds(15);

    public TestContext TestContext { get; set; } = null!;

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void AutoSwitchShowsTheSliderAndFollowsThePanel()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        string gainRow = AutomationIds.Setting("source.RTL-SDR", "gain");


        Assert.IsNull(s.Window.FindFirstDescendant(cf => cf.ByAutomationId("GainAuto")), "a recording has no gain control: nothing on the toolbar");
        SelectRtlSdr(s);
        AutomationElement auto = s.Find("GainAuto", FindTimeout);
        StringAssert.Contains(auto.Name, "Gain, automatic");
        AssertLabel(s, "GainLabel");
        StringAssert.Contains(auto.Properties.AccessKey.ValueOrDefault ?? "", "A");
        Assert.AreEqual(ToggleState.On, auto.Patterns.Toggle.Pattern.ToggleState.Value, "auto by default");
        Assert.IsNull(s.Window.FindFirstDescendant(cf => cf.ByAutomationId("GainSlider")), "no slider while Auto is on");

        auto.Patterns.Toggle.Pattern.Toggle();
        AutomationElement slider = s.Find("GainSlider", ReactTimeout);
        StringAssert.Contains(slider.Name, "Gain");
        Assert.IsTrue(slider.Patterns.RangeValue.IsSupported, "arrow keys adjust it");
        s.WaitUntil(() => UiSettingsTests.IsShown(s, gainRow), ReactTimeout, "the side panel's Gain row (the same setting)");

        auto.Patterns.Toggle.Pattern.Toggle();
        s.WaitUntil(() => s.Window.FindFirstDescendant(cf => cf.ByAutomationId("GainSlider")) is null, ReactTimeout, "the slider to go again");
        s.WaitUntil(() => !UiSettingsTests.IsShown(s, gainRow), ReactTimeout, "the panel's Gain row to hide again");
        Assert.AreEqual(0, s.Close(), "exit code");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void SquelchSwitchShowsTheSliderAndFollowsThePanel()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        string levelRow = AutomationIds.Setting("Radio", "squelchLevel");

        AutomationElement sw = s.Find("SquelchSwitch", FindTimeout);
        AssertLabel(s, "SquelchLabel");
        StringAssert.Contains(sw.Name, "Squelch");
        StringAssert.Contains(sw.Properties.AccessKey.ValueOrDefault ?? "", "Q");
        Assert.AreEqual(ToggleState.Off, sw.Patterns.Toggle.Pattern.ToggleState.Value, "off by default");
        Assert.IsNull(s.Window.FindFirstDescendant(cf => cf.ByAutomationId("SquelchSlider")), "no slider while it is off");

        sw.Patterns.Toggle.Pattern.Toggle();
        AutomationElement slider = s.Find("SquelchSlider", ReactTimeout);
        StringAssert.Contains(slider.Name, "Squelch level");
        Assert.IsTrue(slider.Patterns.RangeValue.IsSupported, "arrow keys adjust it");
        s.WaitUntil(() => UiSettingsTests.IsShown(s, levelRow), ReactTimeout, "the Radio section's Squelch level row (the same setting)");

        sw.Patterns.Toggle.Pattern.Toggle();
        s.WaitUntil(() => s.Window.FindFirstDescendant(cf => cf.ByAutomationId("SquelchSlider")) is null, ReactTimeout, "the slider to go again");
        Assert.AreEqual(0, s.Close(), "exit code");
    }

    /// <summary>The visible "Gain" or "Squelch" text is on the toolbar; in a narrow window (the "More" button shown, toolbar step 5 and up) the labels are hidden to make room, so only then may it be absent.</summary>
    private static void AssertLabel(UiSession s, string id)
    {
        AutomationElement? label = s.Window.FindFirstDescendant(cf => cf.ByAutomationId(id));
        if (label is null)
        {
            Assert.IsNotNull(s.Window.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.ToolbarOverflow)), id + " missing although the toolbar is not compact");
            return;
        }

        Assert.AreEqual(id == "GainLabel" ? "Gain" : "Squelch", label.Name);
    }

    /// <summary>Picks RTL-SDR in the source picker with the keyboard (the picker is closed: Down moves to the next source).</summary>
    private static void SelectRtlSdr(UiSession s)
    {
        AutomationElement picker = s.Find(AutomationIds.SourcePicker, FindTimeout);
        s.WaitUntil(() => picker.IsEnabled, FindTimeout, "the source picker to be enabled");
        for (int i = 0; i < 4 && UiToolbar.Selected(picker) != "RTL-SDR"; i++)
        {
            picker.Focus();
            FlaUI.Core.Input.Keyboard.Type(FlaUI.Core.WindowsAPI.VirtualKeyShort.DOWN);
            Thread.Sleep(800);
        }

        Assert.AreEqual("RTL-SDR", UiToolbar.Selected(picker), "RTL-SDR selected");
    }
}
