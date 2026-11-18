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

    /// <summary>Waits for a bookmark row (the list reappears after an undo) and gives it the keyboard focus.</summary>
    private static void FocusFirstRow(UiSession s)
    {
        AutomationElement? row = null;
        s.WaitUntil(() => (row = s.Window.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.BookmarkList))
            ?.FindFirstChild(cf => cf.ByControlType(ControlType.ListItem))) is not null, ReactTimeout, "a bookmark row");
        s.Window.Focus();
        row!.Focus();
        s.WaitUntil(() => row.Properties.HasKeyboardFocus.ValueOrDefault, ReactTimeout, "the bookmark row to take the focus");
    }

    private static AutomationElement? FindMenuItem(UiSession s, string name)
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
