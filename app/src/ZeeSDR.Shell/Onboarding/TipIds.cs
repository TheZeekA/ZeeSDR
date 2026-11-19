// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Help;

namespace ZeeSDR.Shell.Onboarding;

/// <summary>The ids of the six first-use TeachingTips (plan P4). Each also names the tip's text in the help pack.</summary>
public static class TipIds
{
    public const string Tune = "tune", Vfo = "vfo", Zoom = "zoom", Mode = "mode", Bandwidth = "bandwidth", Gain = "gain";
}

/// <summary>Where a tip points. <c>row:</c> targets name a settings row; <see cref="GainRow"/> means the selected source's <c>gainMode</c> row.</summary>
public static class TipTargets
{
    public const string Waterfall = "waterfall", ModePicker = "mode-picker", BandwidthRow = "row:Radio/bandwidth",
        GainRow = "row:gainMode", SidePanelToggle = "side-panel-toggle";
}

/// <summary>A tip to show: its id, the target it points at, its text, and whether the target is the fallback.</summary>
public sealed record TipRequest(string Id, string Target, TipText Text, bool Fallback);

/// <summary>The ids of the coaching rules (plan P5), as stored in <c>CoachingMuted</c>.</summary>
public static class CoachRules
{
    public const string Overload = "overload", SquelchClosed = "squelch-closed", NothingReceived = "nothing-received";
}
