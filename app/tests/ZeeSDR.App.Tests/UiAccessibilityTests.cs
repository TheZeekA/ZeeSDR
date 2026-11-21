// SPDX-License-Identifier: GPL-3.0-or-later
using FlaUI.Core;
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Definitions;
using FlaUI.Core.Input;
using FlaUI.Core.WindowsAPI;
using FlaUI.UIA3;

namespace ZeeSDR.App.Tests;

/// <summary>Accessibility I (5a P8): names, landmarks, headings, F6 regions, the waterfall's peer, dialogs, access keys.</summary>
[TestClass]
public sealed class UiAccessibilityTests
{
    private static readonly TimeSpan FindTimeout = TimeSpan.FromSeconds(30);
    private static readonly TimeSpan ReactTimeout = TimeSpan.FromSeconds(15);

    private static readonly ControlType[] Named =
    [
        ControlType.Button, ControlType.CheckBox, ControlType.ComboBox, ControlType.Edit, ControlType.Hyperlink, ControlType.ListItem,
        ControlType.MenuItem, ControlType.RadioButton, ControlType.Slider, ControlType.Spinner, ControlType.Tab, ControlType.TabItem,
        ControlType.Custom,
    ];

    private static readonly string[] RegionIds =
        [AutomationIds.RegionToolbar, AutomationIds.RegionSidePanel, AutomationIds.RegionWaterfall, AutomationIds.RegionOutputPane, AutomationIds.RegionStatusBar];

    public TestContext TestContext { get; set; } = null!;

    /// <summary>The in-process audit (visual tree: main window, decoder pane, About, Import, bookmark editor).</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void SelfTestAuditPasses()
    {
        (int code, string[] lines, string diag) = SelfTestRun.Steps("--self-test-steps a11y-audit", 100, TestContext.CancellationToken);
        CollectionAssert.Contains(lines, "PASS a11y-audit", diag);
        Assert.AreEqual(0, code, diag);
    }

    [TestMethod]
    [Timeout(240000, CooperativeCancellation = true)]
    public void EveryFocusableElementHasAName()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        UiToolbar.SetTier(s, "Advanced");
        ExpandAllSections(s);

        var offenders = new List<string>();
        offenders.AddRange(Audit(s, "main window"));
        Assert.IsGreaterThan(40, LastAudited, "the audit looked at the settings rows and the toolbar");

        // The decoder output pane (pager turned on, notice accepted).
        UiDecodersTests.StartRadio(s);
        UiDecodersTests.Expand(s);
        UiDecodersTests.TurnOnAccepting(s);
        s.FindAnywhere(AutomationIds.DecoderPane, FindTimeout);
        offenders.AddRange(Audit(s, "decoder pane"));

        // The About box, from the status bar.
        s.Find(AutomationIds.AboutButton, FindTimeout).Patterns.Invoke.Pattern.Invoke();
        s.FindAnywhere(AutomationIds.AboutVersion, FindTimeout);
        offenders.AddRange(Audit(s, "About"));
        CloseDialog(s, AutomationIds.AboutVersion);

        // The SDR++ import dialog, from the settings panel.
        s.Find(AutomationIds.ImportLink, FindTimeout).Patterns.Invoke.Pattern.Invoke();
        s.FindAnywhere(AutomationIds.ImportFolderBox, FindTimeout);
        offenders.AddRange(Audit(s, "Import"));
        CloseDialog(s, AutomationIds.ImportFolderBox);

        Assert.IsEmpty(offenders, "\n" + string.Join("\n", offenders));
    }

    /// <summary>The bookmark editor has its own session: it needs a bookmark to edit.</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void BookmarkEditorControlsHaveNames()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken, configRoot: UiBookmarksTests.SeedTwoLists());
        UiToolbar.WaitReady(s);
        OpenBookmarkEditor(s);
        List<string> offenders = Audit(s, "bookmark editor");
        Keyboard.Type(VirtualKeyShort.ESCAPE);
        Assert.IsEmpty(offenders, "\n" + string.Join("\n", offenders));
    }

    /// <summary>
    /// Every section starts as its header only (clean for a beginner); the header reports collapsed to UI Automation, has a
    /// name, and opens when chosen (by the pattern, or by Enter on the focused header). Nothing else opens by itself.
    /// </summary>
    [TestMethod]
    [Timeout(240000, CooperativeCancellation = true)]
    public void SectionsStartCollapsedAndOpenWhenChosen()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s, expandSections: false);
        AutomationElement[] sections = [];
        s.WaitUntil(() => (sections = [.. s.Window.FindAllDescendants().Where(e => e.ControlType != ControlType.ComboBox && e.Patterns.ExpandCollapse.IsSupported
            && (int)e.Properties.HeadingLevel.ValueOrDefault > 80050)]).Length >= 4, FindTimeout, "the section headers");
        Thread.Sleep(2000); // nothing may open one later either
        foreach (AutomationElement section in sections)
        {
            Assert.IsFalse(string.IsNullOrWhiteSpace(section.Name), "a section header has a name");
            Assert.AreEqual(ExpandCollapseState.Collapsed, section.Patterns.ExpandCollapse.Pattern.ExpandCollapseState.Value, section.Name + " starts collapsed");
        }

        AutomationElement radio = sections.First(e => e.Name == "Radio");
        radio.Patterns.ExpandCollapse.Pattern.Expand();
        s.WaitUntil(() => radio.Patterns.ExpandCollapse.Pattern.ExpandCollapseState.Value == ExpandCollapseState.Expanded, ReactTimeout, "Radio to open");
        Assert.AreEqual(sections.Length - 1, sections.Count(e => e.Patterns.ExpandCollapse.Pattern.ExpandCollapseState.Value == ExpandCollapseState.Collapsed),
            "opening one leaves the others closed");

        AutomationElement audio = sections.First(e => e.Name == "Audio");
        BringToFront(s);
        audio.Focus();
        Keyboard.Type(VirtualKeyShort.ENTER);
        s.WaitUntil(() => audio.Patterns.ExpandCollapse.Pattern.ExpandCollapseState.Value == ExpandCollapseState.Expanded, ReactTimeout, "Audio to open on Enter");
        Assert.AreEqual(0, s.Close(), "exit code");
    }

    [TestMethod]
    [Timeout(240000, CooperativeCancellation = true)]
    public void TabReachesRequiredControls()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        string[] optional = [AutomationIds.TierToggle, AutomationIds.PaletteButton, AutomationIds.PresetPicker];
        string[] hidden = [.. optional.Where(id => s.Window.FindFirstDescendant(cf => cf.ByAutomationId(id)) is null)];

        AutomationElement bookmarkSection = s.Window.FindAllDescendants(cf => cf.ByName("Bookmarks")).First(e => e.Patterns.ExpandCollapse.IsSupported);
        if (bookmarkSection.Patterns.ExpandCollapse.Pattern.ExpandCollapseState.Value == ExpandCollapseState.Collapsed)
        {
            bookmarkSection.Patterns.ExpandCollapse.Pattern.Expand(); // the Add button is inside it
        }

        AutomationElement frequency = s.Find(AutomationIds.FrequencyBox, FindTimeout);
        BringToFront(s);
        frequency.Focus();
        s.WaitUntil(() => FocusedId(s) == AutomationIds.FrequencyBox, ReactTimeout, "the frequency box to take the focus");

        var seen = new List<string>();
        bool backAtStart = false;
        for (int i = 0; i < 400 && !backAtStart; i++)
        {
            Keyboard.Type(VirtualKeyShort.TAB);
            Thread.Sleep(40);
            string id = FocusedId(s);
            seen.Add(id);
            backAtStart = id == AutomationIds.FrequencyBox;
        }

        string[] required =
        [
            AutomationIds.StartButton, AutomationIds.SourcePicker, AutomationIds.FrequencyBox, AutomationIds.ModePicker,
            AutomationIds.SidePanelToggle, AutomationIds.WaterfallView, AutomationIds.BookmarkAdd, AutomationIds.SettingControl,
        ];
        string[] missing = [.. required.Concat(optional.Except(hidden)).Where(id => !seen.Contains(id))];
        Assert.IsEmpty(missing, "Tab never reached: " + string.Join(", ", missing) + "\nsaw: " + string.Join(" > ", seen));
        if (hidden.Length > 0)
        {
            CollectionAssert.Contains(seen, AutomationIds.ToolbarOverflow, $"{string.Join(", ", hidden)} are in the More menu, which Tab reaches");
        }

        Assert.IsTrue(backAtStart, "focus comes back to the frequency box (no trap)\nsaw: " + string.Join(" > ", seen));
    }

    [TestMethod]
    [Timeout(240000, CooperativeCancellation = true)]
    public void F6CyclesRegions()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        BringToFront(s);
        s.Find(AutomationIds.FrequencyBox, FindTimeout).Focus();
        s.WaitUntil(() => RegionOfFocus(s) == AutomationIds.RegionToolbar, ReactTimeout, "the frequency box (toolbar) to take the focus");

        string[] order = [AutomationIds.RegionToolbar, AutomationIds.RegionSidePanel, AutomationIds.RegionWaterfall, AutomationIds.RegionStatusBar];
        AssertCycle(s, order, back: false);
        AssertCycle(s, order, back: true);

        // With the output pane open it joins after the waterfall.
        UiDecodersTests.StartRadio(s);
        UiDecodersTests.Expand(s);
        UiDecodersTests.TurnOnAccepting(s);
        s.FindAnywhere(AutomationIds.DecoderPane, FindTimeout);
        BringToFront(s);
        s.Find(AutomationIds.FrequencyBox, FindTimeout).Focus();
        s.WaitUntil(() => RegionOfFocus(s) == AutomationIds.RegionToolbar, ReactTimeout, "the toolbar to take the focus back");
        string[] withPane = [AutomationIds.RegionToolbar, AutomationIds.RegionSidePanel, AutomationIds.RegionWaterfall, AutomationIds.RegionOutputPane, AutomationIds.RegionStatusBar];
        AssertCycle(s, withPane, back: false);
    }

    [TestMethod]
    [Timeout(240000, CooperativeCancellation = true)]
    public void DialogsCloseWithEscapeAndReturnFocus()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken, configRoot: UiBookmarksTests.SeedTwoLists());
        UiToolbar.WaitReady(s);

        // About, from the palette: focus goes back to where Ctrl+K was pressed.
        BringToFront(s);
        s.Find(AutomationIds.FrequencyBox, FindTimeout).Focus();
        s.WaitUntil(() => FocusedId(s) == AutomationIds.FrequencyBox, ReactTimeout, "the frequency box to take the focus");
        UiPaletteTests.Open(s, focusWindow: false);
        Keyboard.Type("about");
        UiPaletteTests.WaitFirstResult(s, "About ZeeSDR");
        Keyboard.Type(VirtualKeyShort.ENTER);
        s.FindAnywhere(AutomationIds.AboutVersion, FindTimeout);
        EscapeClosesAndFocusReturns(s, AutomationIds.AboutVersion, AutomationIds.FrequencyBox);

        // Import, from its link.
        AutomationElement link = s.Find(AutomationIds.ImportLink, FindTimeout);
        link.Focus();
        s.WaitUntil(() => FocusedId(s) == AutomationIds.ImportLink, ReactTimeout, "the import link to take the focus");
        Keyboard.Type(VirtualKeyShort.ENTER);
        s.FindAnywhere(AutomationIds.ImportFolderBox, FindTimeout);
        EscapeClosesAndFocusReturns(s, AutomationIds.ImportFolderBox, AutomationIds.ImportLink);

        // The bookmark editor, from a row's menu: the row had the focus.
        OpenBookmarkEditor(s);
        Keyboard.Type(VirtualKeyShort.ESCAPE);
        s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.BookmarkEditName) is null, ReactTimeout, "the editor to close on Esc");
        s.WaitUntil(() => s.Window.Automation.FocusedElement()?.Properties.ControlType.ValueOrDefault == ControlType.ListItem,
            ReactTimeout, "focus back on the bookmark row (saw '" + FocusedId(s) + "')");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void LandmarksAndHeadings()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        UiDecodersTests.StartRadio(s);
        UiDecodersTests.Expand(s);
        UiDecodersTests.TurnOnAccepting(s);
        s.FindAnywhere(AutomationIds.DecoderPane, FindTimeout);

        // UIA landmark type ids: Custom 80000, Form 80001, Main 80002, Navigation 80003, Search 80004.
        (string Id, int Landmark)[] expected =
        [
            (AutomationIds.RegionToolbar, 80003), (AutomationIds.RegionSidePanel, 80001), (AutomationIds.RegionWaterfall, 80002),
            (AutomationIds.RegionOutputPane, 80000), (AutomationIds.RegionStatusBar, 80000),
        ];
        foreach ((string id, int landmark) in expected)
        {
            AutomationElement e = s.Find(id, FindTimeout);
            Assert.AreEqual(landmark, (int)e.Properties.LandmarkType.ValueOrDefault, $"{id} landmark type");
            Assert.IsFalse(string.IsNullOrWhiteSpace(e.Name), $"{id} has a name");
        }

        // Section headers are level 2 headings (the Bookmarks one stands for them all). UIA: Level1 80051, Level2 80052.
        AutomationElement bookmarks = s.Window.FindAllDescendants(cf => cf.ByName("Bookmarks")).First(e => e.Patterns.ExpandCollapse.IsSupported);
        Assert.AreEqual(80052, (int)bookmarks.Properties.HeadingLevel.ValueOrDefault, "the Bookmarks section header's heading level");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void WaterfallPeerNamed()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        AutomationElement w = s.Find(AutomationIds.WaterfallView, FindTimeout);
        string name = "";
        s.WaitUntil(() => (name = s.Find(AutomationIds.WaterfallView, FindTimeout).Name).StartsWith("Waterfall, ", StringComparison.Ordinal), ReactTimeout, "the name (saw '" + name + "')");
        StringAssert.Contains(name, "in the middle");
        StringAssert.Contains(name, "wide");
        Assert.IsFalse(string.IsNullOrWhiteSpace(w.Properties.HelpText.ValueOrDefault), "the keys are in the help text");
        Assert.AreEqual("waterfall", w.Properties.LocalizedControlType.ValueOrDefault);
        Assert.AreEqual(ControlType.Custom, w.ControlType);
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void AccessKeysComeFromThePack()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        foreach ((string id, string key) in new[]
        {
            (AutomationIds.StartButton, "S"), (AutomationIds.SourcePicker, "O"), (AutomationIds.ModePicker, "M"), (AutomationIds.SidePanelToggle, "B"),
        })
        {
            string actual = s.Find(id, FindTimeout).Properties.AccessKey.ValueOrDefault ?? "";
            StringAssert.Contains(actual, key, $"{id} access key");
        }
    }

    private static void BringToFront(UiSession s)
    {
        s.Window.Focus();
        s.Find(AutomationIds.StatusMessage, FindTimeout).Click(); // a real click gives the window the keyboard
    }

    private static string FocusedId(UiSession s) => s.Window.Automation.FocusedElement()?.Properties.AutomationId.ValueOrDefault ?? "";

    /// <summary>The region (landmark id) the keyboard focus is in now, or "" when none.</summary>
    private static string RegionOfFocus(UiSession s)
    {
        for (AutomationElement? e = s.Window.Automation.FocusedElement(); e is not null; e = e.Parent)
        {
            string id = e.Properties.AutomationId.ValueOrDefault ?? "";
            if (RegionIds.Contains(id))
            {
                return id;
            }

            if (id == AutomationIds.WaterfallView)
            {
                return AutomationIds.RegionWaterfall; // in case the region itself is not in the tree
            }

            if (id == AutomationIds.MainWindow)
            {
                break;
            }
        }

        return "";
    }

    /// <summary>Presses F6 (Shift+F6 when <paramref name="back"/>) round the regions twice, each landing on the next of <paramref name="order"/>.</summary>
    private static void AssertCycle(UiSession s, string[] order, bool back)
    {
        string at = RegionOfFocus(s);
        Assert.IsTrue(order.Contains(at), $"starts in a region (in '{at}')");
        for (int i = 0; i < (order.Length * 2) + 1; i++)
        {
            int index = Array.IndexOf(order, at);
            string want = order[(index + (back ? -1 : 1) + order.Length) % order.Length];
            if (back)
            {
                Keyboard.TypeSimultaneously(VirtualKeyShort.SHIFT, VirtualKeyShort.F6);
            }
            else
            {
                Keyboard.Type(VirtualKeyShort.F6);
            }

            s.WaitUntil(() => RegionOfFocus(s) == want, ReactTimeout, $"{(back ? "Shift+" : "")}F6 to move from {at} to {want} (in '{RegionOfFocus(s)}', focus {FocusedId(s)})");
            at = want;
        }
    }

    private static void EscapeClosesAndFocusReturns(UiSession s, string dialogMarkerId, string openerId)
    {
        Keyboard.Type(VirtualKeyShort.ESCAPE);
        s.WaitUntil(() => s.TryFindAnywhere(dialogMarkerId) is null, ReactTimeout, "the dialog to close on Esc");
        s.WaitUntil(() => FocusedId(s) == openerId, ReactTimeout, $"focus back on {openerId} (saw '{FocusedId(s)}')");
    }

    private static void CloseDialog(UiSession s, string dialogMarkerId)
    {
        Keyboard.Type(VirtualKeyShort.ESCAPE);
        s.WaitUntil(() => s.TryFindAnywhere(dialogMarkerId) is null, ReactTimeout, "the dialog to close on Esc");
    }

    private static void OpenBookmarkEditor(UiSession s)
    {
        BringToFront(s);
        UiBookmarksTests.FocusFirstRow(s);
        Keyboard.TypeSimultaneously(VirtualKeyShort.SHIFT, VirtualKeyShort.F10);
        s.WaitUntil(() => UiBookmarksTests.FindMenuItem(s, "Edit…") is { } e && e.Properties.HasKeyboardFocus.ValueOrDefault, ReactTimeout, "Edit… in the row's menu");
        Keyboard.Type(VirtualKeyShort.ENTER);
        UiBookmarksTests.FindAnywhereById(s, AutomationIds.BookmarkEditName, FindTimeout);
    }

    /// <summary>Opens every section of the settings panel (the ones with an expand button and a heading).</summary>
    private static void ExpandAllSections(UiSession s)
    {
        AutomationElement[] sections = [];
        s.WaitUntil(() => (sections = [.. s.Window.FindAllDescendants().Where(e => e.ControlType != ControlType.ComboBox && e.Patterns.ExpandCollapse.IsSupported
            && (int)e.Properties.HeadingLevel.ValueOrDefault > 80050)]).Length >= 5, FindTimeout, "the section headers");
        foreach (AutomationElement section in sections)
        {
            if (section.Patterns.ExpandCollapse.Pattern.ExpandCollapseState.Value == ExpandCollapseState.Collapsed)
            {
                section.Patterns.ExpandCollapse.Pattern.Expand();
            }
        }

        Thread.Sleep(1500); // the rows realise
    }

    /// <summary>
    /// Every keyboard-focusable element of the kinds a screen reader names must have a name that is not empty, not its
    /// automation id and not a type name. One line per offender: id, control type, parent chain.
    /// </summary>
    private static List<string> Audit(UiSession s, string where)
    {
        LastAudited = 0;
        var found = new List<string>();
        var a = (UIA3Automation)s.Window.Automation;
        var request = new CacheRequest { TreeScope = TreeScope.Element, AutomationElementMode = AutomationElementMode.Full };
        request.Add(a.PropertyLibrary.Element.Name);
        request.Add(a.PropertyLibrary.Element.AutomationId);
        request.Add(a.PropertyLibrary.Element.ControlType);
        request.Add(a.PropertyLibrary.Element.IsKeyboardFocusable);
        request.Add(a.PropertyLibrary.Element.IsOffscreen);
        using (request.Activate())
        {
            AutomationElement[] tops = [s.Window, .. a.GetDesktop().FindAllChildren(cf => cf.ByProcessId(s.Process.Id)).Where(w => w.Properties.AutomationId.ValueOrDefault != AutomationIds.MainWindow)];
            foreach (AutomationElement top in tops)
            {
                foreach (AutomationElement e in top.FindAllDescendants())
                {
                    if (!e.Properties.IsKeyboardFocusable.ValueOrDefault || e.Properties.IsOffscreen.ValueOrDefault || !Named.Contains(e.Properties.ControlType.ValueOrDefault))
                    {
                        continue;
                    }

                    LastAudited++;
                    string name = e.Properties.Name.ValueOrDefault ?? "";
                    string id = e.Properties.AutomationId.ValueOrDefault ?? "";
                    if (string.IsNullOrWhiteSpace(name) || name == id || name.StartsWith("Microsoft.", StringComparison.Ordinal) || name.StartsWith("ZeeSDR.", StringComparison.Ordinal))
                    {
                        found.Add($"{where}: id '{id}', {e.Properties.ControlType.ValueOrDefault}, name '{name}', in {ParentChain(e)}");
                    }
                }
            }
        }

        return found;
    }

    private static int LastAudited;

    private static string ParentChain(AutomationElement e)
    {
        var chain = new List<string>();
        AutomationElement? p = e.Parent;
        for (int i = 0; i < 6 && p is not null; i++, p = p.Parent)
        {
            string id = p.Properties.AutomationId.ValueOrDefault ?? "";
            chain.Add(id.Length > 0 ? id : p.Properties.ControlType.ValueOrDefault.ToString());
        }

        return string.Join(" < ", chain);
    }
}
