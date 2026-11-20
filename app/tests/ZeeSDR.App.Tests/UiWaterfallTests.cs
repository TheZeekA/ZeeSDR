// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text.RegularExpressions;
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Input;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.App.Tests;

/// <summary>The waterfall in the real window through UI Automation and real mouse input (FlaUI).</summary>
[TestClass]
public sealed partial class UiWaterfallTests
{
    private static readonly TimeSpan FindTimeout = TimeSpan.FromSeconds(30);

    /// <summary>Generous: WARP on a hosted runner is slow, and the waits end as soon as the counters move.</summary>
    private static readonly TimeSpan DataTimeout = TimeSpan.FromSeconds(45);

    public TestContext TestContext { get; set; } = null!;

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void DoubleClickTunes()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        StartAndWaitForData(s);

        AutomationElement box = s.Find(AutomationIds.FrequencyBox, FindTimeout);
        double before = double.NaN;
        s.WaitUntil(() => double.IsFinite(before = Mhz(box)) && before > 0, FindTimeout, "the frequency box to show a frequency");
        AutomationElement view = s.Find(AutomationIds.WaterfallView, FindTimeout);
        System.Drawing.Rectangle r = view.BoundingRectangle;
        var at = new System.Drawing.Point(r.Left + (int)(r.Width * 0.7), r.Top + (r.Height / 2));

        s.Window.Focus();
        Mouse.MoveTo(at);
        Mouse.DoubleClick(at);

        double after = before;
        s.WaitUntil(() => double.IsFinite(after = Mhz(box)) && after != before, TimeSpan.FromSeconds(5),
            $"the frequency box to change after a double-click at {at} in {r} (was {before} MHz)");
        Assert.IsGreaterThan(before, after, $"70 % of the width is above the centre: {before} -> {after} MHz");
    }

    /// <summary>A smoke test: Ctrl+wheel notches over the waterfall (the zoom, since the plain wheel tunes) crash nothing and drawing goes on (it does not prove the zoom).</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void WheelZoomKeepsRunning()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        StartAndWaitForData(s);

        AutomationElement view = s.Find(AutomationIds.WaterfallView, FindTimeout);
        System.Drawing.Rectangle r = view.BoundingRectangle;
        var at = new System.Drawing.Point(r.Left + (r.Width / 2), r.Top + (r.Height / 2));
        s.Window.Focus();
        Mouse.MoveTo(at);
        using (Keyboard.Pressing(FlaUI.Core.WindowsAPI.VirtualKeyShort.CONTROL))
        {
            for (int i = 0; i < 3; i++)
            {
                Mouse.Scroll(1);
            }
        }

        Assert.IsNotNull(s.Find(AutomationIds.StartButton, FindTimeout), "the app still responds");
        long first = Frames(s);
        long now = first;
        s.WaitUntil(() => (now = Frames(s)) > first, DataTimeout, $"the frame count to rise after zooming (stuck at {first})");
        Assert.IsGreaterThan(first, now);
    }

    /// <summary>The owner's wish: the plain mouse wheel over the waterfall tunes the selected receiver by its step (up is higher).</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void WheelTunes()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        StartAndWaitForData(s);

        AutomationElement box = s.Find(AutomationIds.FrequencyBox, FindTimeout);
        double before = double.NaN;
        s.WaitUntil(() => double.IsFinite(before = Mhz(box)) && before > 0, FindTimeout, "the frequency box to show a frequency");

        // Settled first: the same frequency for a second, so no move from the start can be mistaken for the notch's.
        double seen = before;
        DateTime since = DateTime.UtcNow;
        s.WaitUntil(() =>
        {
            double now = Mhz(box);
            if (now != seen)
            {
                seen = now;
                since = DateTime.UtcNow;
            }

            return DateTime.UtcNow - since > TimeSpan.FromSeconds(1);
        }, FindTimeout, "the frequency to settle");
        before = seen;

        AutomationElement view = s.Find(AutomationIds.WaterfallView, FindTimeout);
        System.Drawing.Rectangle r = view.BoundingRectangle;
        var at = new System.Drawing.Point(r.Left + (r.Width / 2), r.Top + (r.Height / 2));
        s.Window.Focus();
        Mouse.MoveTo(at);
        Mouse.Scroll(1);

        double after = before;
        s.WaitUntil(() => double.IsFinite(after = Mhz(box)) && after != before, TimeSpan.FromSeconds(5), $"the frequency to change after a wheel notch up (was {before} MHz)");
        Assert.IsGreaterThan(before, after, $"a notch up tunes higher: {before} -> {after} MHz");
        Assert.AreEqual(Math.Round(before, 1) + 0.1, after, 1e-6, $"one step (100 kHz in WFM) up: {before} -> {after} MHz");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void StatsAreHiddenFromScreenReaders()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        AutomationElement stats = s.FindRaw(AutomationIds.Stats, FindTimeout);
        StringAssert.StartsWith(stats.Name, "frames=");
        Assert.IsNull(s.Window.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.Stats)),
            "the statistics are not in the Control view a screen reader walks");
        Assert.IsTrue(s.Find(AutomationIds.WaterfallView, FindTimeout).Properties.IsKeyboardFocusable.ValueOrDefault,
            "the waterfall takes keyboard focus");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void RendererCreateFailureIsPlain()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("--adapter 99", TestContext.CancellationToken);
        s.WaitUntil(() => s.Window.FindFirstDescendant(cf => cf.ByName("The waterfall couldn't start")) is not null, FindTimeout,
            "the waterfall's start failure to be shown");
        Assert.IsNotNull(s.Window.FindFirstDescendant(cf => cf.ByName(
            "Your graphics driver couldn't start the waterfall. Updating the graphics driver may help.")),
            "plain words, not the renderer's own message");
        Assert.IsNotNull(s.Find(AutomationIds.StartButton, FindTimeout), "the rest of the window works");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void RefusedSavedPaletteIsSetAsideAndReported()
    {
        UiSession.RequireDesktop();
        CancellationToken ct = TestContext.CancellationToken;
        string root = TestPaths.NewTempDir("ui-badpal");
        string palettes = Path.Combine(root, "palettes");
        Directory.CreateDirectory(palettes);
        string bad = Path.Combine(palettes, "broken.json");
        File.WriteAllText(bad, "{\"name\":\"Broken\",\"stops\":[]}");
        File.WriteAllText(Path.Combine(palettes, "fine.json"), "{\"name\":\"Fine\",\"map\":[\"#000000\",\"#FFFFFF\"]}");

        using UiSession s = UiSession.Start("", ct, root);
        s.WaitUntil(() => File.Exists(bad + ".bad") && !File.Exists(bad), FindTimeout, "the refused palette's file to be set aside");
        Assert.IsTrue(File.Exists(Path.Combine(palettes, "fine.json")), "an accepted palette stays");
        s.WaitUntil(() => s.Window.FindFirstDescendant(cf => cf.ByName("A saved colour scheme was set aside")) is not null, FindTimeout,
            "the user to be told");
    }

    /// <summary>Starts the radio and waits until the waterfall has taken in FFT frames and drawn some.</summary>
    internal static void StartAndWaitForData(UiSession s)
    {
        AutomationElement start = s.Find(AutomationIds.StartButton, FindTimeout);
        s.WaitUntil(() => start.Name == "Start" && start.IsEnabled, FindTimeout, "the Start button to be ready");
        start.Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => start.Name == "Stop", TimeSpan.FromSeconds(15), "the radio to start");

        s.FindRaw(AutomationIds.Stats, FindTimeout);
        string seen = "";
        try
        {
            s.WaitUntil(() =>
            {
                seen = s.TryFindRaw(AutomationIds.Stats)?.Name ?? "";
                Match m = StatsText().Match(seen);
                return m.Success && long.Parse(m.Groups[1].Value, CultureInfo.InvariantCulture) > 0
                    && long.Parse(m.Groups[2].Value, CultureInfo.InvariantCulture) > 0;
            }, DataTimeout, "the waterfall to draw data");
        }
        catch (AssertFailedException e)
        {
            throw new AssertFailedException($"{e.Message} (last stats: '{seen}')", e);
        }
    }

    /// <summary>The frame count from a fresh read of the hidden statistics (-1 when unreadable).</summary>
    private static long Frames(UiSession s)
    {
        Match m = StatsText().Match(s.TryFindRaw(AutomationIds.Stats)?.Name ?? "");
        return m.Success ? long.Parse(m.Groups[1].Value, CultureInfo.InvariantCulture) : -1;
    }

    /// <summary>The toolbar's "100.200 000 MHz" as MHz (NaN when it is not a frequency yet).</summary>
    internal static double Mhz(AutomationElement box)
    {
        string text = (box.Patterns.Value.Pattern.Value.Value ?? "").Replace(" MHz", "", StringComparison.Ordinal).Replace(" ", "", StringComparison.Ordinal);
        return double.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out double v) ? v : double.NaN;
    }

    [GeneratedRegex(@"^frames=(\d+) ingested=(\d+)$")]
    private static partial Regex StatsText();
}
