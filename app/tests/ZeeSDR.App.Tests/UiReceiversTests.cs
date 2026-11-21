// SPDX-License-Identifier: GPL-3.0-or-later
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Definitions;

namespace ZeeSDR.App.Tests;

/// <summary>The receivers bar at the top of the Radio section in the real window (3c, 3b plan Task 9 without renderer ABI 3).</summary>
[TestClass]
public sealed class UiReceiversTests
{
    private static readonly TimeSpan FindTimeout = UiPaletteTests.FindTimeout;
    private static readonly TimeSpan ReactTimeout = UiPaletteTests.ReactTimeout;

    public TestContext TestContext { get; set; } = null!;

    private static void ExpandRadio(UiSession s)
    {
        AutomationElement? section = null;
        s.WaitUntil(() => (section = s.Window.FindAllDescendants(cf => cf.ByName("Radio"))
            .FirstOrDefault(e => e.Patterns.ExpandCollapse.IsSupported)) is not null, FindTimeout, "the Radio section");
        if (section!.Patterns.ExpandCollapse.Pattern.ExpandCollapseState.Value != ExpandCollapseState.Expanded)
        {
            section.Patterns.ExpandCollapse.Pattern.Expand();
        }

        s.FindAnywhere(AutomationIds.ReceiversBar, FindTimeout);
    }

    /// <summary>What the bar shows, for a failure message.</summary>
    private static string Bar(UiSession s) =>
        string.Join(" | ", s.FindAnywhere(AutomationIds.ReceiversBar, FindTimeout).FindAllDescendants().Select(e => $"{e.Properties.AutomationId.ValueOrDefault}='{e.Properties.Name.ValueOrDefault}'"));

    private static AutomationElement WaitOrDump(UiSession s, string id)
    {
        try
        {
            s.WaitUntil(() => s.TryFindAnywhere(id) is not null, FindTimeout, id);
        }
        catch (AssertFailedException e)
        {
            throw new AssertFailedException($"{e.Message}; the bar shows: {Bar(s)}", e);
        }

        return s.TryFindAnywhere(id)!;
    }

    private static void Invoke(UiSession s, string id) => s.FindAnywhere(id, FindTimeout).Patterns.Invoke.Pattern.Invoke();

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void AddSelectRemove()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        ExpandRadio(s);
        Assert.IsNull(s.TryFindAnywhere(AutomationIds.Receiver("Radio")), "one receiver: only \"Add a receiver\" shows");

        Invoke(s, AutomationIds.ReceiverAdd);
        AutomationElement second = WaitOrDump(s, AutomationIds.Receiver("Radio 2"));
        StringAssert.StartsWith(second.Name, "Radio 2, ");
        StringAssert.EndsWith(s.FindAnywhere(AutomationIds.Receiver("Radio"), FindTimeout).Name, ", selected");

        second.Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.Receiver("Radio 2"))?.Name.EndsWith(", selected", StringComparison.Ordinal) == true,
            ReactTimeout, "Radio 2 selected");
        s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.Setting("Radio 2", "bandwidth")) is not null
            && s.TryFindAnywhere(AutomationIds.Setting("Radio", "bandwidth")) is null, ReactTimeout, "the Radio section shows Radio 2's settings");

        Invoke(s, AutomationIds.ReceiverRemove("Radio 2"));
        s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.Receiver("Radio 2")) is null, ReactTimeout, "Radio 2 removed");
        s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.Setting("Radio", "bandwidth")) is not null, ReactTimeout, "back to Radio's settings");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void AddDisabledAtFour()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        ExpandRadio(s);
        foreach (int n in new[] { 2, 3, 4 })
        {
            s.WaitUntil(() => s.FindAnywhere(AutomationIds.ReceiverAdd, FindTimeout).IsEnabled, ReactTimeout, "Add enabled");
            Invoke(s, AutomationIds.ReceiverAdd);
            WaitOrDump(s, AutomationIds.Receiver($"Radio {n}"));
        }

        AutomationElement add = s.FindAnywhere(AutomationIds.ReceiverAdd, FindTimeout);
        s.WaitUntil(() => !add.IsEnabled, ReactTimeout, "Add disabled at four");
        Assert.AreEqual("Up to 4 receivers at once. Remove one first.", add.Name, "the reason is what a screen reader hears");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void MuteButtonNamesTheReceiver()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        ExpandRadio(s);
        Invoke(s, AutomationIds.ReceiverAdd);
        // --mute starts every stream muted (no test makes sound), so the button offers to unmute.
        AutomationElement mute = WaitOrDump(s, AutomationIds.ReceiverMute("Radio"));
        s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.ReceiverMute("Radio"))?.Name == "Unmute Radio", ReactTimeout,
            $"Radio shown muted (button reads '{mute.Name}')");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }
}
