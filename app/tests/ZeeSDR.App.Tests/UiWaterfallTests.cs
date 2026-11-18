// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text.RegularExpressions;
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Input;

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
        for (int i = 0; i < 3; i++)
        {
            Mouse.Scroll(1);
        }

        Assert.IsNotNull(s.Find(AutomationIds.StartButton, FindTimeout), "the app still responds");
        AutomationElement stats = s.Find(AutomationIds.Stats, FindTimeout);
        long first = Frames(stats);
        long now = first;
        s.WaitUntil(() => (now = Frames(stats)) > first, DataTimeout, $"the frame count to rise after zooming (stuck at {first})");
        Assert.IsGreaterThan(first, now);
    }

    /// <summary>Starts the radio and waits until the waterfall has taken in FFT frames and drawn some.</summary>
    private static void StartAndWaitForData(UiSession s)
    {
        AutomationElement start = s.Find(AutomationIds.StartButton, FindTimeout);
        s.WaitUntil(() => start.Name == "Start" && start.IsEnabled, FindTimeout, "the Start button to be ready");
        start.Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => start.Name == "Stop", TimeSpan.FromSeconds(15), "the radio to start");

        AutomationElement stats = s.Find(AutomationIds.Stats, FindTimeout);
        string seen = "";
        try
        {
            s.WaitUntil(() =>
            {
                seen = stats.Name;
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

    private static long Frames(AutomationElement stats)
    {
        Match m = StatsText().Match(stats.Name);
        return m.Success ? long.Parse(m.Groups[1].Value, CultureInfo.InvariantCulture) : -1;
    }

    /// <summary>The toolbar's "100.200 000 MHz" as MHz (NaN when it is not a frequency yet).</summary>
    private static double Mhz(AutomationElement box)
    {
        string text = (box.Patterns.Value.Pattern.Value.Value ?? "").Replace(" MHz", "", StringComparison.Ordinal).Replace(" ", "", StringComparison.Ordinal);
        return double.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out double v) ? v : double.NaN;
    }

    [GeneratedRegex(@"^frames=(\d+) ingested=(\d+)$")]
    private static partial Regex StatsText();
}
