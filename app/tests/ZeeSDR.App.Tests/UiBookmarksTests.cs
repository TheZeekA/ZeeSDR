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

    private const string BookmarksEmptyText = "No bookmarks yet. Add one here, or import them from SDR++.";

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
