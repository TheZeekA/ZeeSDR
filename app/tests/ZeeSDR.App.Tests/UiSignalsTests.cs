// SPDX-License-Identifier: GPL-3.0-or-later
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Definitions;
using FlaUI.Core.Input;
using FlaUI.Core.WindowsAPI;

namespace ZeeSDR.App.Tests;

/// <summary>The Signal Finder in the real window (Phase 5a Task 11): the file source's carrier at 100.2 MHz.</summary>
[TestClass]
public sealed class UiSignalsTests
{
    private static readonly TimeSpan FindTimeout = TimeSpan.FromSeconds(30);
    private static readonly TimeSpan SignalTimeout = TimeSpan.FromSeconds(20);
    private static readonly TimeSpan ReactTimeout = TimeSpan.FromSeconds(10);

    public TestContext TestContext { get; set; } = null!;

    private static AutomationElement Section(UiSession s)
    {
        AutomationElement? found = null;
        s.WaitUntil(() => (found = s.Window.FindAllDescendants(cf => cf.ByName("Signals"))
            .FirstOrDefault(e => e.Patterns.ExpandCollapse.IsSupported)) is not null, FindTimeout, "the Signals section");
        return found!;
    }

    private static void Expand(UiSession s)
    {
        AutomationElement section = Section(s);
        if (section.Patterns.ExpandCollapse.Pattern.ExpandCollapseState.Value != ExpandCollapseState.Expanded)
        {
            section.Patterns.ExpandCollapse.Pattern.Expand();
        }

        s.FindAnywhere(AutomationIds.SignalsSectionToggle, FindTimeout);
    }

    private static AutomationElement? Row(UiSession s) =>
        s.Window.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.SignalsList)) is { } list
            ? list.FindAllDescendants().FirstOrDefault(e => (e.Properties.AutomationId.ValueOrDefault ?? "").StartsWith("SignalTune:", StringComparison.Ordinal)
                && (e.Name ?? "").Contains("100.2", StringComparison.Ordinal))
            : null;

    private static void Toggle(UiSession s) =>
        s.Find(AutomationIds.SignalsToggle, FindTimeout).Patterns.Toggle.Pattern.Toggle();

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void ToggleShowsCarrierAndTunes()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiWaterfallTests.StartAndWaitForData(s);
        AutomationElement box = s.Find(AutomationIds.FrequencyBox, FindTimeout);
        Expand(s);

        Toggle(s);
        AutomationElement? tune = null;
        s.WaitUntil(() => (tune = Row(s)) is not null, SignalTimeout, "a row for the 100.2 MHz carrier");
        double before = UiWaterfallTests.Mhz(box);
        Assert.AreNotEqual(100.2, before, 0.0005, "the radio starts at the centre");
        tune!.Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => Math.Abs(UiWaterfallTests.Mhz(box) - 100.2) < 0.002, ReactTimeout, $"the frequency box to show 100.200 (shows {box.Patterns.Value.Pattern.Value.Value})");

        Toggle(s);
        s.WaitUntil(() => Row(s) is null && s.Find(AutomationIds.SignalsSection, FindTimeout).FindFirstDescendant(cf => cf.ByName("Find signals")) is not null,
            ReactTimeout, "the list to empty and the section to offer Find signals again");
        Assert.IsNotNull(s.Window.FindFirstDescendant(cf => cf.ByName(
            "The signal finder is off. Turn it on to mark the signals ZeeSDR can see, and list them here.")), "the off text");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void KeyboardNextSignalAnnounces()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiWaterfallTests.StartAndWaitForData(s);
        AutomationElement box = s.Find(AutomationIds.FrequencyBox, FindTimeout);
        Expand(s);

        s.Window.Focus();
        Keyboard.TypeSimultaneously(VirtualKeyShort.CONTROL, VirtualKeyShort.KEY_L);
        Keyboard.Type("99.9");
        Keyboard.Type(VirtualKeyShort.ENTER);
        s.WaitUntil(() => Math.Abs(UiWaterfallTests.Mhz(box) - 99.9) < 0.002, ReactTimeout, $"the keyboard tune to 99.9 (shows {box.Patterns.Value.Pattern.Value.Value})");

        string? notified = null;
        using IDisposable listen = s.Window.RegisterNotificationEvent(TreeScope.Subtree,
            (_, _, _, display, activity) =>
            {
                if (activity == "zeesdr-announce")
                {
                    notified = display;
                }
            });

        Keyboard.TypeSimultaneously(VirtualKeyShort.CONTROL, VirtualKeyShort.SHIFT, VirtualKeyShort.KEY_F);
        s.WaitUntil(() => Row(s) is not null, SignalTimeout, "a row for the carrier after Ctrl+Shift+F");

        Keyboard.TypeSimultaneously(VirtualKeyShort.CONTROL, VirtualKeyShort.OEM_6);
        s.WaitUntil(() => Math.Abs(UiWaterfallTests.Mhz(box) - 100.2) < 0.002, ReactTimeout, $"Ctrl+] to tune the next signal (shows {box.Patterns.Value.Pattern.Value.Value})");

        AutomationElement announcer = s.FindRaw(AutomationIds.Announcer, FindTimeout);
        s.WaitUntil(() => (announcer.Properties.Name.ValueOrDefault ?? "").Contains("100.2", StringComparison.Ordinal), ReactTimeout, $"the announcement (reads {announcer.Properties.Name.ValueOrDefault})");
        string spoken = announcer.Properties.Name.Value;
        s.WaitUntil(() => notified is not null, ReactTimeout, "the UI Automation notification event");
        Assert.AreEqual(spoken, notified, "the notification carries the announcement");

        Keyboard.TypeSimultaneously(VirtualKeyShort.CONTROL, VirtualKeyShort.OEM_6);
        s.WaitUntil(() => (announcer.Properties.Name.ValueOrDefault ?? "").StartsWith("No more signals above", StringComparison.Ordinal), ReactTimeout,
            $"the end-of-list announcement (reads {announcer.Properties.Name.ValueOrDefault})");
        Assert.IsLessThan(100.2 + 0.002, UiWaterfallTests.Mhz(box), "Next at the end tunes nowhere");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void ClickSnapsToCentre()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiWaterfallTests.StartAndWaitForData(s);
        AutomationElement box = s.Find(AutomationIds.FrequencyBox, FindTimeout);
        Expand(s);
        Toggle(s);
        s.WaitUntil(() => Row(s) is not null, SignalTimeout, "a row for the carrier");

        // The radio's own snap grid (100 kHz for WFM) would also land a double-click near 100.2 MHz on 100.2, so the grid is set to
        // 1 Hz first: a double-click then lands on the view's own step (500 Hz here), and only the finder can put it on the carrier.
        UiToolbar.SetTier(s, "Advanced");
        AutomationElement grid = s.Find(AutomationIds.Setting("Radio", "snapInterval"), FindTimeout)
            .FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.SettingControl)) ?? throw new AssertFailedException("the snapInterval row has no control");
        grid.Patterns.RangeValue.Pattern.SetValue(1);
        s.WaitUntil(() => Math.Abs(grid.Patterns.RangeValue.Pattern.Value.Value - 1) < 0.5, ReactTimeout, "the snap interval to read 1");

        // A narrow carrier snaps within 1 kHz (max(width / 2, 1 kHz)): the double-click goes 700 Hz above it.
        s.ClickWaterfallAtHz(100_200_700);
        s.WaitUntil(() => Math.Abs(UiWaterfallTests.Mhz(box) - 100.2) < 0.0003, ReactTimeout,
            $"the double-click to snap to the carrier (shows {box.Patterns.Value.Pattern.Value.Value})");
        double snapped = UiWaterfallTests.Mhz(box);

        // With snapping off (the Advanced row in the Signals section) the same double-click tunes where it lands.
        AutomationElement snap = s.Find(AutomationIds.Setting("app.signals", "snapClicks"), FindTimeout)
            .FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.SettingControl)) ?? throw new AssertFailedException("the snapClicks row has no control");
        Assert.AreEqual(ToggleState.On, snap.Patterns.Toggle.Pattern.ToggleState.Value, "snapping is on by default");
        snap.Patterns.Toggle.Pattern.Toggle();
        s.WaitUntil(() => snap.Patterns.Toggle.Pattern.ToggleState.Value == ToggleState.Off, ReactTimeout, "snapClicks off");

        s.ClickWaterfallAtHz(100_100_000); // away from the carrier first, so the next tune is seen to happen
        s.WaitUntil(() => Math.Abs(UiWaterfallTests.Mhz(box) - 100.1) < 0.003, ReactTimeout,
            $"a double-click away from the carrier (shows {box.Patterns.Value.Pattern.Value.Value})");
        Thread.Sleep(1200); // clear of the last double-click, so this pair is not read as part of it
        s.ClickWaterfallAtHz(100_200_700);
        s.WaitUntil(() => Math.Abs(UiWaterfallTests.Mhz(box) - 100.2) < 0.0025 && Math.Abs(UiWaterfallTests.Mhz(box) - snapped) > 0.0002, ReactTimeout,
            $"the double-click to tune where it landed, not on the carrier (shows {box.Patterns.Value.Pattern.Value.Value}, snapped was {snapped})");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void SectionNamedAndReachable()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiWaterfallTests.StartAndWaitForData(s);
        Expand(s);

        AutomationElement header = Section(s);
        Assert.AreEqual("Signals", header.Name);
        foreach (string id in new[] { AutomationIds.SignalsSectionToggle, AutomationIds.SignalsNext, AutomationIds.SignalsPrevious, AutomationIds.SignalsToggle })
        {
            Assert.IsFalse(string.IsNullOrWhiteSpace(s.FindAnywhere(id, FindTimeout).Name), $"{id} has a name");
        }

        s.Find(AutomationIds.SignalsSectionToggle, FindTimeout).Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => Row(s) is not null, SignalTimeout, "a row for the carrier");

        s.Window.Focus();
        header.Focus();
        bool reached = false;
        for (int i = 0; i < 8 && !reached; i++)
        {
            Keyboard.Type(VirtualKeyShort.TAB);
            AutomationElement? focused = s.Window.Automation.FocusedElement();
            reached = (focused?.Properties.AutomationId.ValueOrDefault ?? "").StartsWith("SignalTune:", StringComparison.Ordinal);
        }

        Assert.IsTrue(reached, "Tab from the section header reaches the first row's Tune");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void SimpleCountUnchanged()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiSettingsTests.WaitReady(s);
        Expand(s); // the Signals section shows in Simple too, and adds no setting rows there
        HashSet<string> ids = [];
        s.WaitUntil(() => (ids = UiSettingsTests.RowIds(s)).Count >= 9, FindTimeout, "the Simple rows");
        Assert.HasCount(9, ids, string.Join(", ", ids)); // 8 before "Reduce hiss & static"
    }
}
