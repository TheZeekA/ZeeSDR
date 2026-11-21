// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Storage;

namespace ZeeSDR.Shell.Settings;

/// <summary>The shell-owned <c>app.help</c> settings (plan P4, P5): coaching on or off, and "Show the tips again". Both are advanced.</summary>
public static class AppHelpSchema
{
    public const string Owner = "app.help";
    public const string CoachingKey = "coaching";
    public const string ResetTipsKey = "resetTips";
    private const string Group = "Help";

    private static readonly IReadOnlyList<string> None = [];

    public static (IReadOnlyList<SettingDescriptor> Settings, IReadOnlyDictionary<string, JsonElement> Values) Build(AppSettings current)
    {
        ArgumentNullException.ThrowIfNull(current);
        JsonElement on = Bool(current.Coaching);
        SettingDescriptor[] settings =
        [
            new(new SettingId(Owner, CoachingKey), Group, "Coaching tips in the status bar", "", SettingType.Bool, "bool", 0, 0, 0, [],
                Bool(true), Tier.Advanced, "",
                new SettingHelp(
                    "Short advice in the status bar when something needs your attention.",
                    "While the radio runs, ZeeSDR watches for common problems: a signal that clips, a squelch that mutes everything, or nothing coming in after you press Start.",
                    "On: a one-line hint appears for a few seconds when it spots one; each hint repeats at most every five minutes. Off: no hints.",
                    "Leave it on while you learn. Turn it off once you know your way around."),
                None, true, false, None),
            new(new SettingId(Owner, ResetTipsKey), Group, "Show the tips again", "", SettingType.Action, "action", 0, 0, 0, [],
                default, Tier.Advanced, "",
                new SettingHelp(
                    "Shows the first-use tips again, and the coaching hints you turned off.",
                    "ZeeSDR shows each first-use tip once. This forgets which ones you have seen, and which coaching hints you asked not to see again.",
                    "The tips come back one at a time as you use the radio. Your settings don't change.",
                    "Use it when you want a refresher, or after someone else has used ZeeSDR on this computer."),
                None, true, false, None),
        ];
        var values = new Dictionary<string, JsonElement>(StringComparer.Ordinal) { [CoachingKey] = on };
        return (settings, values);
    }

    private static JsonElement Bool(bool b)
    {
        using JsonDocument doc = JsonDocument.Parse(b ? "true" : "false");
        return doc.RootElement.Clone();
    }
}
