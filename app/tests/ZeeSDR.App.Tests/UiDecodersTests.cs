// SPDX-License-Identifier: GPL-3.0-or-later
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Definitions;

namespace ZeeSDR.App.Tests;

/// <summary>The Decoders section, the pager notice and the output pane in the real window (Phase 4a Task 9).</summary>
[TestClass]
public sealed class UiDecodersTests
{
    private const string Pager = "Pager Decoder";
    private static readonly TimeSpan FindTimeout = UiPaletteTests.FindTimeout;
    private static readonly TimeSpan ReactTimeout = UiPaletteTests.ReactTimeout;

    public TestContext TestContext { get; set; } = null!;

    private static AutomationElement Section(UiSession s)
    {
        AutomationElement? found = null;
        s.WaitUntil(() => (found = s.Window.FindAllDescendants(cf => cf.ByName("Decoders"))
            .FirstOrDefault(e => e.Patterns.ExpandCollapse.IsSupported)) is not null, FindTimeout, "the Decoders section");
        return found!;
    }

    internal static void Expand(UiSession s)
    {
        AutomationElement section = Section(s);
        if (section.Patterns.ExpandCollapse.Pattern.ExpandCollapseState.Value != ExpandCollapseState.Expanded)
        {
            section.Patterns.ExpandCollapse.Pattern.Expand();
        }

        s.FindAnywhere(AutomationIds.DecoderCard(Pager), FindTimeout);
    }

    internal static void StartRadio(UiSession s)
    {
        s.Find(AutomationIds.StartButton, FindTimeout).Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => s.Find(AutomationIds.StartButton, FindTimeout).Name == "Stop", ReactTimeout, "the radio to run");
    }

    private static AutomationElement NoticeButton(UiSession s, string id, string part)
    {
        AutomationElement dialog = s.FindAnywhere(AutomationIds.PagerNoticeDialog, FindTimeout);
        AutomationElement? b = null;
        s.WaitUntil(() => (b = s.TryFindAnywhere(id)
            ?? dialog.FindFirstDescendant(cf => cf.ByAutomationId(part).And(cf.ByControlType(ControlType.Button)))) is not null, FindTimeout, id);
        return b!;
    }

    private static string ToggleName(UiSession s) => s.FindAnywhere(AutomationIds.DecoderToggle(Pager), FindTimeout).Properties.Name.ValueOrDefault ?? "";

    /// <summary>Turns the pager decoder on through the notice ("I understand").</summary>
    internal static void TurnOnAccepting(UiSession s)
    {
        s.FindAnywhere(AutomationIds.DecoderToggle(Pager), FindTimeout).Patterns.Invoke.Pattern.Invoke();
        AutomationElement text = s.FindAnywhere(AutomationIds.PagerNoticeText, FindTimeout);
        StringAssert.StartsWith(text.Name, "Pager messages are private.");
        NoticeButton(s, AutomationIds.PagerNoticeAccept, "PrimaryButton").Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => ToggleName(s).StartsWith("Turn off", StringComparison.Ordinal), ReactTimeout, $"the decoder on (toggle reads '{ToggleName(s)}')");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void SectionShowsCardsCollapsedByDefault()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s, expandSections: false);
        AutomationElement section = Section(s);
        Assert.AreEqual(ExpandCollapseState.Collapsed, section.Patterns.ExpandCollapse.Pattern.ExpandCollapseState.Value, "collapsed by default");
        Expand(s);
        StringAssert.StartsWith(ToggleName(s), "Turn on");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void PagerNoticeCancelLeavesOff()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        StartRadio(s);
        Expand(s);
        s.FindAnywhere(AutomationIds.DecoderToggle(Pager), FindTimeout).Patterns.Invoke.Pattern.Invoke();
        NoticeButton(s, AutomationIds.PagerNoticeCancel, "CloseButton").Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.PagerNoticeDialog) is null, ReactTimeout, "the notice to close");
        StringAssert.StartsWith(ToggleName(s), "Turn on", "still off");
        Assert.IsNull(s.TryFindAnywhere(AutomationIds.DecoderTab(Pager)), "no output tab");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    /// <summary>The pager tab offers nothing to copy or save, and the pane goes when the decoder is turned off.</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void SensitiveTableHasNoCopyOrSaveAndPaneHidesWhenAllOff()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        StartRadio(s);
        Expand(s);
        TurnOnAccepting(s);
        AutomationElement pane = s.FindAnywhere(AutomationIds.DecoderPane, FindTimeout);
        AutomationElement table = s.FindAnywhere(AutomationIds.DecoderTable(Pager, "messages"), FindTimeout);
        Assert.IsFalse(pane.FindAllDescendants(cf => cf.ByControlType(ControlType.Button))
            .Any(b => (b.Properties.Name.ValueOrDefault ?? "").Contains("Save", StringComparison.OrdinalIgnoreCase)
                || (b.Properties.Name.ValueOrDefault ?? "").Contains("Copy", StringComparison.OrdinalIgnoreCase)), "no Save or Copy in the pager tab");
        Assert.IsFalse(table.Patterns.Selection.IsSupported && table.Patterns.Selection.Pattern.CanSelectMultiple.ValueOrDefault, "no multi-select");

        // Ctrl+A then Ctrl+C on the table selects nothing and copies nothing (review: privacy, P4).
        const string sentinel = "ZEESDR-CLIPBOARD-SENTINEL";
        TestClipboard.SetText(sentinel);
        s.Window.Focus();
        table.Focus();
        FlaUI.Core.Input.Keyboard.TypeSimultaneously(FlaUI.Core.WindowsAPI.VirtualKeyShort.CONTROL, FlaUI.Core.WindowsAPI.VirtualKeyShort.KEY_A);
        FlaUI.Core.Input.Keyboard.TypeSimultaneously(FlaUI.Core.WindowsAPI.VirtualKeyShort.CONTROL, FlaUI.Core.WindowsAPI.VirtualKeyShort.KEY_C);
        Thread.Sleep(300); // an absence: there is no event to wait on
        Assert.AreEqual(sentinel, TestClipboard.GetText(), "nothing was copied");
        if (table.Patterns.Selection.IsSupported)
        {
            Assert.IsEmpty(table.Patterns.Selection.Pattern.Selection.ValueOrDefault ?? [], "Ctrl+A selected nothing");
        }

        Assert.IsFalse(table.FindAllDescendants(cf => cf.ByControlType(ControlType.ListItem))
            .Any(i => i.Patterns.SelectionItem.IsSupported && i.Patterns.SelectionItem.Pattern.IsSelected.ValueOrDefault), "no row is selected");

        s.FindAnywhere(AutomationIds.DecoderToggle(Pager), FindTimeout).Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => ToggleName(s).StartsWith("Turn on", StringComparison.Ordinal), ReactTimeout, "the decoder off");
        s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.DecoderTab(Pager)) is null, ReactTimeout, "the pane to hide");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void CloseWhileDecodingExitsCleanly()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        StartRadio(s);
        Expand(s);
        TurnOnAccepting(s);
        s.FindAnywhere(AutomationIds.DecoderTab(Pager), FindTimeout);
        Assert.AreEqual(0, s.Close(), "exit code with a decoder on");
    }

    /// <summary>Task 10 (compass only): the VOR receiver's tab shows its bearing as a compass, with words while there is no beacon.</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void VorCompassShows()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        StartRadio(s);
        Expand(s);
        const string Vor = "VOR Receiver";
        s.FindAnywhere(AutomationIds.DecoderToggle(Vor), FindTimeout).Patterns.Invoke.Pattern.Invoke(); // no notice for VOR
        AutomationElement compass = s.FindAnywhere(AutomationIds.DecoderMeter(Vor, "bearing"), FindTimeout);
        Assert.IsNotNull(compass);
        StringAssert.Contains(compass.Name, "No lock", "no beacon in the test, so the compass says no lock");
        Assert.IsNull(s.TryFindAnywhere(AutomationIds.PagerNoticeDialog), "the notice is only for pagers");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }
}