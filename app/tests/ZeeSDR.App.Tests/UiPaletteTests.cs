// SPDX-License-Identifier: GPL-3.0-or-later
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Definitions;
using FlaUI.Core.Input;
using FlaUI.Core.WindowsAPI;

namespace ZeeSDR.App.Tests;

/// <summary>The Ctrl+K command palette in the real window, through UI Automation (FlaUI).</summary>
[TestClass]
public sealed class UiPaletteTests
{
    /// <summary>Generous: UIA tree refreshes and WARP layout stall on the hosted runner.</summary>
    internal static readonly TimeSpan FindTimeout = TimeSpan.FromSeconds(30);

    /// <summary>The bound for the UI to react to a key or a click (the brief's 5 s, raised for CI; still fails fast on a hang).</summary>
    internal static readonly TimeSpan ReactTimeout = TimeSpan.FromSeconds(15);

    public TestContext TestContext { get; set; } = null!;

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void CtrlKOpensAndTunes()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiSettingsTests.WaitReady(s);
        AutomationElement freq = s.Find(AutomationIds.FrequencyBox, FindTimeout);
        string start = "";
        s.WaitUntil(() => (start = FreqText(freq)).StartsWith("100.000 000", StringComparison.Ordinal), FindTimeout,
            "a fresh session tuned to 100.000 000 MHz");

        AutomationElement box = Open(s);
        Assert.IsTrue(box.Properties.HasKeyboardFocus.ValueOrDefault, "Ctrl+K puts the focus in the search box");
        Keyboard.Type("100.2");
        WaitFirstResult(s, "Tune to");
        Keyboard.Type(VirtualKeyShort.ENTER);

        string now = "";
        s.WaitUntil(() => (now = FreqText(freq)).StartsWith("100.200 000", StringComparison.Ordinal), ReactTimeout,
            $"the frequency box to show 100.200 000 (shows '{now}')");
        WaitClosed(s);
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void EscapeCloses()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiSettingsTests.WaitReady(s);

        // The focus goes back where it was: start in the frequency box.
        AutomationElement freq = s.Find(AutomationIds.FrequencyBox, FindTimeout);
        s.WaitUntil(() => freq.IsEnabled, FindTimeout, "the frequency box to be enabled");
        s.Window.Focus();
        freq.Focus();
        s.WaitUntil(() => freq.Properties.HasKeyboardFocus.ValueOrDefault, ReactTimeout, "the frequency box to have the focus");

        Open(s, focusWindow: false);
        Keyboard.Type(VirtualKeyShort.ESCAPE);
        WaitClosed(s);
        s.WaitUntil(() => freq.Properties.HasKeyboardFocus.ValueOrDefault, ReactTimeout, "the focus to return to the frequency box");

        // The toolbar button (or, in a narrow window, the "More" menu's Search) opens it too.
        UiToolbar.OpenSearch(s);
        s.Find(AutomationIds.PaletteBox, ReactTimeout);
        Keyboard.Type(VirtualKeyShort.ESCAPE);
        WaitClosed(s);
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void ClickOutsideCloses()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiSettingsTests.WaitReady(s);

        Open(s);
        // Low on the waterfall, well away from the card at the top centre.
        System.Drawing.Rectangle r = s.Find(AutomationIds.WaterfallView, FindTimeout).BoundingRectangle;
        Mouse.Click(new System.Drawing.Point(r.Left + (r.Width * 3 / 4), r.Bottom - 40));
        WaitClosed(s);
    }

    /// <summary>
    /// A click on the title-bar row (40 DIP left of the caption buttons, where the window would otherwise drag) closes the
    /// palette: while it is open the whole row passes clicks through to its smoke layer (P12).
    /// </summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void TitleBarClickCloses()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiSettingsTests.WaitReady(s);

        Open(s);
        System.Drawing.Rectangle client = s.Find(AutomationIds.MainWindow, FindTimeout).BoundingRectangle;
        double scale = UiShellTests.ScaleOf(s);
        int captionLeft = client.Right - (int)Math.Round(UiShellTests.CaptionButtonsDip * scale);
        var point = new System.Drawing.Point(captionLeft - (int)Math.Round(40 * scale), client.Top + (int)Math.Round(24 * scale));
        Mouse.Click(point);
        WaitClosed(s);
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void ArrowKeysAnnounceTheSelection()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiSettingsTests.WaitReady(s);

        AutomationElement box = Open(s);
        AutomationElement[] controlled = box.Properties.ControllerFor.ValueOrDefault ?? [];
        Assert.IsTrue(controlled.Any(e => e.Properties.AutomationId.ValueOrDefault == AutomationIds.PaletteResults),
            "the search box tells screen readers it controls the results list");

        var heard = new System.Collections.Concurrent.ConcurrentQueue<string>();
        using var handler = s.Window.RegisterNotificationEvent(TreeScope.Subtree, (_, _, _, text, _) => heard.Enqueue(text ?? ""));
        Keyboard.Type("mode");
        s.WaitUntil(() => box.Patterns.Value.Pattern.Value.ValueOrDefault == "mode", ReactTimeout, "the typed query");
        AutomationElement list = s.Find(AutomationIds.PaletteResults, FindTimeout);
        AutomationElement[] rows = [];
        s.WaitUntil(() => heard.Any(h => h.Contains(" results. ", StringComparison.Ordinal)), ReactTimeout, $"the result count to be announced (heard: {string.Join(" | ", heard)})");
        s.WaitUntil(() => (rows = list.FindAllChildren(cf => cf.ByControlType(ControlType.ListItem))).Length >= 2, ReactTimeout, "two results for mode");
        string second = rows[1].Name;

        Keyboard.Type(VirtualKeyShort.DOWN);
        s.WaitUntil(() => heard.Contains(second), ReactTimeout, $"Narrator to hear '{second}' (heard: {string.Join(" | ", heard)})");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void AdvancedSettingOffersPin()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiSettingsTests.WaitReady(s);
        string fft = AutomationIds.Setting("core", "fft.size");
        Assert.IsFalse(UiSettingsTests.IsShown(s, fft), "FFT size is an Advanced setting");

        Open(s);
        Keyboard.Type("fft size");
        WaitFirstResult(s, "FFT size");
        Keyboard.Type(VirtualKeyShort.ENTER);

        AutomationElement? pin = null;
        s.WaitUntil(() => (pin = s.Window.FindFirstDescendant(cf => cf.ByName("Pin to Simple").And(cf.ByControlType(ControlType.Button)))) is not null,
            ReactTimeout, "the 'Pin to Simple' button");
        AutomationElement? bar = s.Window.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.AdvancedRevealBar));
        Assert.IsNotNull(bar, "the offer is an InfoBar at the top of the side panel");
        Assert.IsNotNull(s.Window.FindFirstDescendant(cf => cf.ByName("Show Advanced").And(cf.ByControlType(ControlType.Button))));

        pin!.Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => UiSettingsTests.IsShown(s, fft), ReactTimeout, "core/fft.size to show in Simple after pinning");
        Assert.IsTrue(UiToolbar.IsTierSelected(s, "Simple"), "pinning keeps the window in Simple");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void AboutShowsCredit()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiSettingsTests.WaitReady(s);

        Open(s);
        Keyboard.Type("about");
        WaitFirstResult(s, "About ZeeSDR");
        Keyboard.Type(VirtualKeyShort.ENTER);

        const string credit = "ZeeSDR is built on SDR++ by Alexandre Rouma (AlexandreRouma) and its contributors.";
        s.WaitUntil(() => FindAnywhere(s, credit) is not null, ReactTimeout, "the About dialog's credit");
        Assert.IsNotNull(FindAnywhere(s, "Free software under the GNU GPL v3"), "the licence notice");
    }

    /// <summary>Ctrl+K, then waits for the palette's search box to have the focus.</summary>
    /// <remarks>
    /// Ctrl+K is sent again every 3 s while the palette is not there (a hosted runner can lose a key press while the
    /// window comes to the foreground), at most five times: a 15 s bound in all.
    /// </remarks>
    internal static AutomationElement Open(UiSession s, bool focusWindow = true)
    {
        if (focusWindow)
        {
            s.Window.Focus();
        }

        AutomationElement? box = null;
        bool Ready() => (box = s.Window.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.PaletteBox))) is not null
            && box.Properties.HasKeyboardFocus.ValueOrDefault;
        for (int attempt = 1; ; attempt++)
        {
            if (box is null)
            {
                Keyboard.TypeSimultaneously(VirtualKeyShort.CONTROL, VirtualKeyShort.KEY_K);
            }

            try
            {
                s.WaitUntil(Ready, TimeSpan.FromSeconds(3), "Ctrl+K to open the palette with the focus in its box");
                return box!;
            }
            catch (AssertFailedException) when (attempt < 5)
            {
                // Try again.
            }
        }
    }

    /// <summary>Waits until the first result's text starts with <paramref name="title"/> (the search has caught up with the typing).</summary>
    internal static void WaitFirstResult(UiSession s, string title)
    {
        string seen = "";
        s.WaitUntil(() =>
        {
            AutomationElement? list = s.Window.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.PaletteResults));
            AutomationElement? first = list?.FindFirstChild(cf => cf.ByControlType(ControlType.ListItem));
            seen = first?.Name ?? "(none)";
            return seen.StartsWith(title, StringComparison.Ordinal);
        }, ReactTimeout, $"the first result to be '{title}…' (saw '{seen}')");
    }

    internal static void WaitClosed(UiSession s) =>
        s.WaitUntil(() => s.Window.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.PaletteBox)) is null, ReactTimeout,
            "the palette to close");

    /// <summary>An element named <paramref name="name"/> in the window or in any popup of the app (a dialog).</summary>
    internal static AutomationElement? FindAnywhere(UiSession s, string name)
    {
        AutomationElement? e = s.Window.FindFirstDescendant(cf => cf.ByName(name));
        if (e is not null)
        {
            return e;
        }

        foreach (AutomationElement w in s.Window.Automation.GetDesktop().FindAllChildren(cf => cf.ByProcessId(s.Process.Id)))
        {
            if (w.FindFirstDescendant(cf => cf.ByName(name)) is { } found)
            {
                return found;
            }
        }

        return null;
    }

    private static string FreqText(AutomationElement box) => box.Patterns.Value.Pattern.Value.ValueOrDefault ?? "";
}
