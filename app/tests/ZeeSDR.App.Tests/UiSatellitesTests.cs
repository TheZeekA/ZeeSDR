// SPDX-License-Identifier: GPL-3.0-or-later
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Definitions;

namespace ZeeSDR.App.Tests;

/// <summary>
/// The Satellites section in the real window. Beta 15 owner report: clicking a pass looked like nothing happened, because its sky
/// plot and Tune and start sat far below the list and the row did not look selected. These tests pin what a click does.
/// </summary>
[TestClass]
public sealed class UiSatellitesTests
{
    private static readonly TimeSpan FindTimeout = UiPaletteTests.FindTimeout;
    private static readonly TimeSpan ReactTimeout = UiPaletteTests.ReactTimeout;

    public TestContext TestContext { get; set; } = null!;

    private static void Expand(UiSession s)
    {
        AutomationElement? section = null;
        s.WaitUntil(() => (section = s.Window.FindAllDescendants(cf => cf.ByName("Satellites"))
            .FirstOrDefault(e => e.Patterns.ExpandCollapse.IsSupported)) is not null, FindTimeout, "the Satellites section");
        if (section!.Patterns.ExpandCollapse.Pattern.ExpandCollapseState.Value != ExpandCollapseState.Expanded)
        {
            section.Patterns.ExpandCollapse.Pattern.Expand();
        }

        s.FindAnywhere(AutomationIds.SatellitesSection, FindTimeout);
    }

    private static void SetLocation(UiSession s, string lat, string lon)
    {
        s.FindAnywhere(AutomationIds.SatellitesLatitude, FindTimeout).Patterns.Value.Pattern.SetValue(lat);
        s.FindAnywhere(AutomationIds.SatellitesLongitude, FindTimeout).Patterns.Value.Pattern.SetValue(lon);
        s.FindAnywhere(AutomationIds.SatellitesSetLocation, FindTimeout).Patterns.Invoke.Pattern.Invoke();
    }

    private static AutomationElement[] PassButtons(UiSession s) =>
        s.Window.FindAllDescendants(cf => cf.ByControlType(ControlType.Button))
            .Where(e => (e.Properties.AutomationId.ValueOrDefault ?? "").StartsWith("SatellitePass:", StringComparison.Ordinal)).ToArray();

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void NoLocationShowsAFriendlyHintAndNoPasses()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s, expandSections: false);
        Expand(s);
        AutomationElement empty = s.FindAnywhere(AutomationIds.SatellitesEmpty, FindTimeout);
        Assert.IsFalse(string.IsNullOrWhiteSpace(empty.Name), "a sentence explains what to do");
        Assert.AreEqual(0, PassButtons(s).Length, "no passes without a location");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void ClickingAPassOpensItsSkyViewAndTuneButtonsRightBelowIt()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s, expandSections: false);
        Expand(s);
        SetLocation(s, "-36.85", "174.76");
        s.WaitUntil(() => PassButtons(s).Length > 0, TimeSpan.FromSeconds(60), "passes to be listed");

        AutomationElement first = PassButtons(s)[0];
        string id = first.Properties.AutomationId.Value;
        first.Patterns.Invoke.Pattern.Invoke();

        AutomationElement sky = s.FindAnywhere(AutomationIds.SkyTrack, ReactTimeout);
        s.WaitUntil(() => !string.IsNullOrWhiteSpace(s.FindAnywhere(AutomationIds.SkyTrackSummary, FindTimeout).Name), ReactTimeout, "the sky summary");
        Assert.IsNotNull(s.TryFindAnywhere(AutomationIds.SatellitesTuneActions), "the Tune and start panel is there");

        // The details sit directly under the clicked pass, not at the far end of the list.
        AutomationElement[] buttons = PassButtons(s);
        int clicked = Array.FindIndex(buttons, b => b.Properties.AutomationId.ValueOrDefault == id);
        Assert.IsTrue(clicked >= 0, "the clicked pass is still listed");
        double passBottom = buttons[clicked].BoundingRectangle.Bottom;
        double skyTop = sky.BoundingRectangle.Top;
        Assert.IsTrue(skyTop >= passBottom - 1, $"the sky view starts below its pass ({skyTop} vs {passBottom})");
        if (clicked + 1 < buttons.Length)
        {
            Assert.IsTrue(skyTop <= buttons[clicked + 1].BoundingRectangle.Top + 1, "and above the next pass");
        }

        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }
}
