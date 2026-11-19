// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.Help;

/// <summary>The help shown for a setting: the descriptor's, with each non-empty field of the pack's override winning (P2).</summary>
public static class HelpResolver
{
    public static SettingHelp Resolve(SettingDescriptor d, HelpPack pack)
    {
        ArgumentNullException.ThrowIfNull(d);
        ArgumentNullException.ThrowIfNull(pack);
        SettingHelp h = d.Help ?? SettingHelp.Empty;
        SettingHelp? o = pack.Override(d.Id);
        if (o is null)
        {
            return h;
        }

        return new SettingHelp(
            Pick(o.Short, h.Short),
            Pick(o.Detail, h.Detail),
            Pick(o.Effect, h.Effect),
            Pick(o.WhenToChange, h.WhenToChange));
    }

    private static string Pick(string over, string own) => string.IsNullOrEmpty(over) ? own : over;
}
