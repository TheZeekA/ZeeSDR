// SPDX-License-Identifier: GPL-3.0-or-later
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Definitions;
using FlaUI.Core.Input;
using FlaUI.Core.WindowsAPI;

namespace ZeeSDR.App.Tests;

/// <summary>The Bookmarks section of the side panel in the real window, through UI Automation (FlaUI).</summary>
[TestClass]
public sealed class UiBookmarksTests
{
    private static readonly TimeSpan FindTimeout = UiPaletteTests.FindTimeout;
    private static readonly TimeSpan ReactTimeout = UiPaletteTests.ReactTimeout;

    public TestContext TestContext { get; set; } = null!;

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void ClickTunes()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiSettingsTests.WaitReady(s);
        AutomationElement freq = s.Find(AutomationIds.FrequencyBox, FindTimeout);

        // The empty section says how to get bookmarks.
        s.WaitUntil(() => UiPaletteTests.FindAnywhere(s, BookmarksEmptyText) is not null, FindTimeout, "the empty-bookmarks text");

        // Bookmark 100.2 MHz with the section's button.
        TypeFrequency(s, freq, "100.2");
        s.WaitUntil(() => Text(freq).StartsWith("100.200 000", StringComparison.Ordinal), ReactTimeout, "tuned to 100.2 MHz");
        s.Find(AutomationIds.BookmarkAdd, FindTimeout).Patterns.Invoke.Pattern.Invoke();
        AutomationElement list = s.Find(AutomationIds.BookmarkList, FindTimeout);
        AutomationElement? item = null;
        s.WaitUntil(() => (item = list.FindFirstChild(cf => cf.ByControlType(ControlType.ListItem))) is not null, ReactTimeout, "the new bookmark");
        StringAssert.StartsWith(item!.Name, "100.2 MHz");

        // Tune away, then click the bookmark.
        TypeFrequency(s, freq, "100.05");
        s.WaitUntil(() => Text(freq).StartsWith("100.050 000", StringComparison.Ordinal), ReactTimeout, "tuned away to 100.05 MHz");
        // A click (Invoke, as a screen reader does), or Enter on the focused row when the row has no Invoke pattern.
        item.Patterns.ScrollItem.PatternOrDefault?.ScrollIntoView();
        if (item.Patterns.Invoke.PatternOrDefault is { } invoke)
        {
            invoke.Invoke();
        }
        else
        {
            item.Focus();
            s.WaitUntil(() => item.Properties.HasKeyboardFocus.ValueOrDefault, ReactTimeout, "the bookmark row to take the focus");
            Keyboard.Type(VirtualKeyShort.ENTER);
        }

        string now = "";
        s.WaitUntil(() => (now = Text(freq)).StartsWith("100.200 000", StringComparison.Ordinal), ReactTimeout,
            $"clicking the bookmark to tune back to 100.2 MHz (shows '{now}')");
    }

    /// <summary>Delete on a focused row removes it (with Undo), and Shift+F10 on the row opens "Remove".</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void KeyboardRemovesWithUndo()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiSettingsTests.WaitReady(s);
        AutomationElement add = s.Find(AutomationIds.BookmarkAdd, FindTimeout);
        s.WaitUntil(() => add.IsEnabled, FindTimeout, "the add button");
        add.Patterns.Invoke.Pattern.Invoke();

        // Delete.
        FocusFirstRow(s);
        Keyboard.Type(VirtualKeyShort.DELETE);
        s.WaitUntil(() => UiPaletteTests.FindAnywhere(s, BookmarksEmptyText) is not null, ReactTimeout, "Delete to remove the bookmark");

        // Undo, from the notification.
        AutomationElement area = s.Find(AutomationIds.NotificationArea, FindTimeout);
        AutomationElement? undo = null;
        s.WaitUntil(() => (undo = area.FindFirstDescendant(cf => cf.ByName("Undo").And(cf.ByControlType(ControlType.Button)))) is not null,
            ReactTimeout, "an Undo button in the notifications");
        undo!.Patterns.Invoke.Pattern.Invoke();

        // Shift+F10 on the row itself, then Remove.
        FocusFirstRow(s);
        Keyboard.TypeSimultaneously(VirtualKeyShort.SHIFT, VirtualKeyShort.F10);
        AutomationElement? remove = null;
        s.WaitUntil(() => (remove = FindMenuItem(s, "Remove")) is not null, ReactTimeout, "the row's context menu with Remove");
        remove!.Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => UiPaletteTests.FindAnywhere(s, BookmarksEmptyText) is not null, ReactTimeout, "Remove to remove the bookmark");
    }

    /// <summary>Add this frequency, then Edit from the row's menu: the new name shows in the row and names the station on the toolbar.</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void EditRenamesAndLabelFollows()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiSettingsTests.WaitReady(s);
        AutomationElement add = s.Find(AutomationIds.BookmarkAdd, FindTimeout);
        s.WaitUntil(() => add.IsEnabled, FindTimeout, "the add button");
        add.Patterns.Invoke.Pattern.Invoke();

        FocusFirstRow(s);
        Keyboard.TypeSimultaneously(VirtualKeyShort.SHIFT, VirtualKeyShort.F10);
        AutomationElement? edit = null;
        s.WaitUntil(() => (edit = FindMenuItem(s, "Edit…")) is not null, ReactTimeout, "the row's context menu with Edit…");
        edit!.Patterns.Invoke.Pattern.Invoke();

        AutomationElement name = FindAnywhereById(s, AutomationIds.BookmarkEditName, FindTimeout);
        name.Patterns.Value.Pattern.SetValue("Test station");
        AutomationElement save = FindAnywhereById(s, AutomationIds.BookmarkEditSave, FindTimeout);
        s.WaitUntil(() => save.IsEnabled, ReactTimeout, "Save to be enabled");
        save.Patterns.Invoke.Pattern.Invoke();

        s.WaitUntil(() => FirstRowName(s).StartsWith("Test station", StringComparison.Ordinal), ReactTimeout, "the row to show the new name");
        // The label uses only the room the toolbar leaves over (22ffd2f1): give it a wide window.
        s.Window.Patterns.Window.Pattern.SetWindowVisualState(WindowVisualState.Maximized);
        string help = "";
        s.WaitUntil(() => (help = s.Window.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.StationName))?.Properties.HelpText.ValueOrDefault ?? "")
            .StartsWith("Test station", StringComparison.Ordinal), ReactTimeout, $"the toolbar to name the station from the bookmark (reads '{help}')");
    }

    /// <summary>The list picker shows one list; the eye hides that list on the waterfall and the choice is saved.</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void ListPickerFiltersAndEyeHides()
    {
        UiSession.RequireDesktop();
        string root = SeedTwoLists();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken, configRoot: root);
        UiSettingsTests.WaitReady(s);
        AutomationElement list = s.Find(AutomationIds.BookmarkList, FindTimeout);
        s.WaitUntil(() => list.FindAllChildren(cf => cf.ByControlType(ControlType.ListItem)).Length == 3, ReactTimeout, "all three bookmarks");

        AutomationElement picker = s.Find(AutomationIds.BookmarkListPicker, FindTimeout);
        picker.Patterns.ExpandCollapse.Pattern.Expand();
        AutomationElement? marine = null;
        s.WaitUntil(() => (marine = picker.FindFirstDescendant(cf => cf.ByName("Marine").And(cf.ByControlType(ControlType.ListItem)))) is not null,
            ReactTimeout, "the Marine choice");
        marine!.Patterns.SelectionItem.Pattern.Select();
        picker.Patterns.ExpandCollapse.PatternOrDefault?.Collapse();
        s.WaitUntil(() => list.FindAllChildren(cf => cf.ByControlType(ControlType.ListItem)) is { Length: 1 } rows
            && rows[0].Name.StartsWith("Ch16", StringComparison.Ordinal), ReactTimeout, "only the Marine bookmark");

        AutomationElement eye = s.Find(AutomationIds.BookmarkListShown, FindTimeout);
        s.WaitUntil(() => eye.IsEnabled && eye.Patterns.Toggle.Pattern.ToggleState.Value == ToggleState.On, ReactTimeout, "the eye on for a shown list");
        eye.Patterns.Toggle.Pattern.Toggle();
        s.WaitUntil(() => eye.Patterns.Toggle.Pattern.ToggleState.Value == ToggleState.Off, ReactTimeout, "the eye off");
        string json = "";
        s.WaitUntil(() =>
        {
            try
            {
                json = File.ReadAllText(Path.Combine(root, "bookmarks.json"));
                using var doc = System.Text.Json.JsonDocument.Parse(json);
                return doc.RootElement.GetProperty("lists").EnumerateArray()
                    .Any(l => l.GetProperty("name").GetString() == "Marine" && !l.GetProperty("shown").GetBoolean());
            }
            catch (Exception e) when (e is IOException or System.Text.Json.JsonException or KeyNotFoundException or InvalidOperationException)
            {
                return false;
            }
        }, ReactTimeout, "the hidden list to be saved");
    }

    /// <summary>Tab to a row, Shift+F10, Enter on Edit…, type a name, Enter: saved without the mouse.</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void KeyboardOnlyEdit()
    {
        UiSession.RequireDesktop();
        string root = SeedTwoLists();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken, configRoot: root);
        UiSettingsTests.WaitReady(s);
        FocusFirstRow(s);
        Keyboard.TypeSimultaneously(VirtualKeyShort.SHIFT, VirtualKeyShort.F10);
        s.WaitUntil(() => FindMenuItem(s, "Edit…") is { } e && e.Properties.HasKeyboardFocus.ValueOrDefault, ReactTimeout, "Edit… focused in the row's menu");
        Keyboard.Type(VirtualKeyShort.ENTER);
        AutomationElement name = FindAnywhereById(s, AutomationIds.BookmarkEditName, FindTimeout);
        s.WaitUntil(() => name.Properties.HasKeyboardFocus.ValueOrDefault, ReactTimeout, "the name box to take the focus");
        Keyboard.Type("Keyed name");
        Keyboard.Type(VirtualKeyShort.ENTER);
        try
        {
            s.WaitUntil(() => FirstRowName(s).StartsWith("Keyed name", StringComparison.Ordinal), ReactTimeout, "the row renamed from the keyboard");
        }
        catch (AssertFailedException e)
        {
            throw new AssertFailedException($"{e.Message} (first row '{FirstRowName(s)}', dialog {s.TryFindAnywhere(AutomationIds.BookmarkEditDialog) is not null})\n"
                + File.ReadAllText(Path.Combine(root, "bookmarks.json")) + "\n" + LogTail(s), e);
        }
    }

    /// <summary>
    /// A fresh config root offers starter lists; "More…" lists them all; adding Marine VHF copies its channels into an
    /// ordinary list, and after a restart the offer stays away.
    /// </summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void StarterOfferAddsList()
    {
        UiSession.RequireDesktop();
        string root;
        using (UiSession s = UiSession.Start("", TestContext.CancellationToken))
        {
            root = s.ConfigRoot;
            UiSettingsTests.WaitReady(s);
            AutomationElement offer = s.Find(AutomationIds.BookmarkStarterOffer, FindTimeout);
            AutomationElement more = offer.FindFirstDescendant(cf => cf.ByName("More…"))
                ?? throw new AssertFailedException("the offer has no More… link");
            more.Patterns.Invoke.Pattern.Invoke();
            AutomationElement dialog = FindAnywhereById(s, AutomationIds.StarterListsDialog, FindTimeout);
            AutomationElement? add = null;
            s.WaitUntil(() => (add = dialog.FindFirstDescendant(cf => cf.ByName("Add Marine VHF channels").And(cf.ByControlType(ControlType.Button)))) is not null,
                ReactTimeout, "the Add button for Marine VHF channels");
            add!.Patterns.Invoke.Pattern.Invoke();
            s.WaitUntil(() => !add.IsEnabled, ReactTimeout, "the list to be added");
            dialog.FindFirstDescendant(cf => cf.ByName("Close").And(cf.ByControlType(ControlType.Button)))?.Patterns.Invoke.Pattern.Invoke();
            s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.BookmarkStarterOffer) is null, ReactTimeout, "the offer to go once there are bookmarks");
            s.WaitUntil(() => FirstRowName(s).StartsWith("Ch 1,", StringComparison.Ordinal), ReactTimeout, "the marine channels in the section");
            Assert.AreEqual(0, s.Close(), "exit code");
        }

        using var doc = System.Text.Json.JsonDocument.Parse(File.ReadAllText(Path.Combine(root, "bookmarks.json")));
        System.Text.Json.JsonElement marine = doc.RootElement.GetProperty("lists").EnumerateArray().Single(l => l.GetProperty("name").GetString() == "Marine VHF channels");
        Assert.IsGreaterThan(50, marine.GetProperty("bookmarks").GetArrayLength());

        using UiSession again = UiSession.Start("", TestContext.CancellationToken, configRoot: root);
        UiSettingsTests.WaitReady(again);
        again.Find(AutomationIds.BookmarkList, FindTimeout);
        Assert.IsNull(again.TryFindAnywhere(AutomationIds.BookmarkStarterOffer), "no offer after a restart");
    }

    private static AutomationElement BookmarksSection(UiSession s)
    {
        AutomationElement? found = null;
        s.WaitUntil(() => (found = s.Window.FindAllDescendants(cf => cf.ByName("Bookmarks"))
            .FirstOrDefault(e => e.Patterns.ExpandCollapse.IsSupported)) is not null, FindTimeout, "the Bookmarks section");
        return found!;
    }

    private static ExpandCollapseState State(AutomationElement section) => section.Patterns.ExpandCollapse.Pattern.ExpandCollapseState.Value;

    /// <summary>
    /// Owner bug (0.2.0-beta.2), as the owner's files had it: a large window, Radio and Source saved open, Bookmarks saved
    /// closed and holding a 30-station list. The section showed open although its saved state (and view-model) said closed.
    /// </summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void SavedClosedSectionOpensClosedInALargeWindow()
    {
        UiSession.RequireDesktop();
        string root = ZeeSDR.Tests.Shared.TestPaths.NewTempDir("ui-bm");
        File.WriteAllText(Path.Combine(root, "shell.json"), """
            {"version": 1, "window": {"x": 40, "y": 20, "width": 1700, "height": 1000, "maximized": false},
             "sidePanelWidth": 345, "sidePanelOpen": true, "sectionOrder": [],
             "sectionExpanded": {"radio": true, "source": true, "bookmarks": false},
             "firstRunCompleted": true, "starterListsOffered": true}
            """);
        string rows = string.Join(",", Enumerable.Range(0, 30).Select(i =>
            $$"""{"name": "Station {{i}}", "frequency": {{144_000_000 + (i * 25_000)}}, "bandwidth": 12500, "mode": "NFM"}"""));
        File.WriteAllText(Path.Combine(root, "bookmarks.json"),
            $$"""{"version": 2, "lists": [{"name": "Test stations", "shown": true, "color": "#8B5CF6", "bookmarks": [{{rows}}]}]}""");

        using UiSession s = UiSession.Start("", TestContext.CancellationToken, configRoot: root);
        UiSettingsTests.WaitReady(s);
        BookmarksSection(s);
        Thread.Sleep(2000); // let the sections settle: nothing may open it later either
        Assert.AreEqual(ExpandCollapseState.Collapsed, State(BookmarksSection(s)), "saved closed, so shown closed");
        Assert.AreEqual(ExpandCollapseState.Expanded, State(s.Window.FindAllDescendants(cf => cf.ByName("Radio"))
            .First(e => e.Patterns.ExpandCollapse.IsSupported)), "saved open, so shown open");
        Assert.AreEqual(0, s.Close(), "exit code");
        StringAssert.Matches(File.ReadAllText(Path.Combine(root, "shell.json")), new System.Text.RegularExpressions.Regex(@"""bookmarks""\s*:\s*false"));
    }

    /// <summary>
    /// Owner bug (0.2.0-beta.2): the Bookmarks section, holding a starter list, opened fully expanded on every launch. It
    /// keeps the state the user left it in, like the other sections.
    /// </summary>
    [TestMethod]
    [Timeout(240000, CooperativeCancellation = true)]
    public void CollapsedSectionStaysCollapsedAfterRestart()
    {
        UiSession.RequireDesktop();
        string root;
        using (UiSession s = UiSession.Start("", TestContext.CancellationToken))
        {
            root = s.ConfigRoot;
            UiSettingsTests.WaitReady(s);
            AutomationElement section = BookmarksSection(s);
            s.WaitUntil(() => State(section) == ExpandCollapseState.Expanded, ReactTimeout, "the section open at first");

            // The owner's case: the section holds the APRS starter list.
            AutomationElement offer = s.Find(AutomationIds.BookmarkStarterOffer, FindTimeout);
            (offer.FindFirstDescendant(cf => cf.ByName("More…")) ?? throw new AssertFailedException("no More… link")).Patterns.Invoke.Pattern.Invoke();
            AutomationElement dialog = FindAnywhereById(s, AutomationIds.StarterListsDialog, FindTimeout);
            AutomationElement? add = null;
            s.WaitUntil(() => (add = dialog.FindFirstDescendant(cf => cf.ByName("Add APRS and the space station").And(cf.ByControlType(ControlType.Button)))) is not null,
                ReactTimeout, "the Add button for APRS");
            add!.Patterns.Invoke.Pattern.Invoke();
            s.WaitUntil(() => !add.IsEnabled, ReactTimeout, "the list to be added");
            dialog.FindFirstDescendant(cf => cf.ByName("Close").And(cf.ByControlType(ControlType.Button)))?.Patterns.Invoke.Pattern.Invoke();
            s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.BookmarkStarterOffer) is null, ReactTimeout, "the offer to go");
            section.Patterns.ExpandCollapse.Pattern.Collapse();
            s.WaitUntil(() => State(section) == ExpandCollapseState.Collapsed, ReactTimeout, "the section collapsed");
            Assert.AreEqual(0, s.Close(), "exit code");
        }

        string shell = File.ReadAllText(Path.Combine(root, "shell.json"));
        StringAssert.Matches(shell, new System.Text.RegularExpressions.Regex(@"""bookmarks""\s*:\s*false"), shell);

        using UiSession again = UiSession.Start("", TestContext.CancellationToken, configRoot: root);
        UiSettingsTests.WaitReady(again);
        BookmarksSection(again);
        Thread.Sleep(2000); // let startup settle: nothing may open it later either
        Assert.AreEqual(ExpandCollapseState.Collapsed, State(BookmarksSection(again)), "collapsed after a restart");
        Assert.AreEqual(0, again.Close(), "exit code");
    }

    /// <summary>The last lines of the app's log, for a failure message.</summary>
    private static string LogTail(UiSession s)
    {
        try
        {
            string dir = Path.Combine(s.ConfigRoot, "logs");
            string? file = Directory.Exists(dir) ? Directory.GetFiles(dir).OrderByDescending(File.GetLastWriteTimeUtc).FirstOrDefault() : null;
            if (file is null)
            {
                return "(no log)";
            }

            using var fs = new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            using var r = new StreamReader(fs);
            return string.Join("\n", r.ReadToEnd().Split('\n').TakeLast(15));
        }
        catch (IOException e)
        {
            return "(log unreadable: " + e.Message + ")";
        }
    }

    /// <summary>A config root with bookmarks.json v2: FM (2 bookmarks) and Marine (1, amber).</summary>
    internal static string SeedTwoLists()
    {
        string root = global::ZeeSDR.Tests.Shared.TestPaths.NewTempDir("ui-bm");
        File.WriteAllText(Path.Combine(root, "bookmarks.json"),
            "{\"version\":2,\"lists\":[{\"name\":\"FM\",\"shown\":true,\"bookmarks\":[{\"name\":\"Hauraki\",\"frequency\":99000000,\"mode\":\"WFM\"},"
            + "{\"name\":\"Rock\",\"frequency\":90200000,\"mode\":\"WFM\"}]},{\"name\":\"Marine\",\"shown\":true,\"color\":\"#F59E0B\",\"bookmarks\":"
            + "[{\"name\":\"Ch16\",\"frequency\":156800000,\"mode\":\"NFM\"}]}]}");
        return root;
    }

    private static string FirstRowName(UiSession s) =>
        s.Window.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.BookmarkList))?.FindFirstDescendant(cf => cf.ByControlType(ControlType.ListItem))?.Name ?? "";

    /// <summary>An element by automation id in the window or in a popup of the app (a ContentDialog's own window).</summary>
    internal static AutomationElement FindAnywhereById(UiSession s, string id, TimeSpan timeout)
    {
        AutomationElement? found = null;
        s.WaitUntil(() =>
        {
            found = s.Window.FindFirstDescendant(cf => cf.ByAutomationId(id));
            if (found is null)
            {
                foreach (AutomationElement w in s.Window.Automation.GetDesktop().FindAllChildren(cf => cf.ByProcessId(s.Process.Id)))
                {
                    if ((found = w.FindFirstDescendant(cf => cf.ByAutomationId(id))) is not null)
                    {
                        break;
                    }
                }
            }

            return found is not null;
        }, timeout, $"the element '{id}'");
        return found!;
    }

    /// <summary>Waits for a bookmark row (the list reappears after an undo) and gives it the keyboard focus.</summary>
    internal static void FocusFirstRow(UiSession s)
    {
        AutomationElement? row = null;
        s.WaitUntil(() => (row = s.Window.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.BookmarkList))
            ?.FindFirstChild(cf => cf.ByControlType(ControlType.ListItem))) is not null, ReactTimeout, "a bookmark row");
        s.Window.Focus();
        row!.Focus();
        s.WaitUntil(() => row.Properties.HasKeyboardFocus.ValueOrDefault, ReactTimeout, "the bookmark row to take the focus");
    }

    internal static AutomationElement? FindMenuItem(UiSession s, string name)
    {
        AutomationElement? e = s.Window.FindFirstDescendant(cf => cf.ByName(name).And(cf.ByControlType(ControlType.MenuItem)));
        if (e is not null)
        {
            return e;
        }

        foreach (AutomationElement w in s.Window.Automation.GetDesktop().FindAllChildren(cf => cf.ByProcessId(s.Process.Id)))
        {
            if (w.FindFirstDescendant(cf => cf.ByName(name).And(cf.ByControlType(ControlType.MenuItem))) is { } found)
            {
                return found;
            }
        }

        return null;
    }

    private const string BookmarksEmptyText ="No bookmarks yet. Add one here, or import them from SDR++.";

    private static void TypeFrequency(UiSession s, AutomationElement box, string text)
    {
        s.WaitUntil(() => box.IsEnabled, FindTimeout, "the frequency box to be enabled");
        s.Window.Focus();
        box.Focus();
        box.Patterns.Value.Pattern.SetValue(text);
        Keyboard.Type(VirtualKeyShort.ENTER);
    }

    private static string Text(AutomationElement box) => box.Patterns.Value.Pattern.Value.ValueOrDefault ?? "";
}
