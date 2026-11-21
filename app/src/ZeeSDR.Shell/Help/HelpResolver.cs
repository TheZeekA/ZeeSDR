// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.Help;

/// <summary>
/// The help shown for a setting: the descriptor's, with each non-empty field of the pack's override winning (P2). With the
/// pseudo pack (<c>qps-ploc</c>), the descriptor's own English (label, enum labels, help) is passed through the pseudo
/// transform too, so it shows up in the pseudo audit (5a P5).
/// </summary>
public static class HelpResolver
{
    public static SettingHelp Resolve(SettingDescriptor d, HelpPack pack)
    {
        ArgumentNullException.ThrowIfNull(d);
        ArgumentNullException.ThrowIfNull(pack);
        SettingHelp h = d.Help ?? SettingHelp.Empty;
        if (pack.IsPseudo)
        {
            h = HelpPack.PseudoHelp(h);
        }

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

    /// <summary>The setting's label as shown: the descriptor's, pseudo for the pseudo pack.</summary>
    public static string Label(SettingDescriptor d, HelpPack pack)
    {
        ArgumentNullException.ThrowIfNull(d);
        ArgumentNullException.ThrowIfNull(pack);
        return Display(d.Label, pack);
    }

    /// <summary>An enum choice as shown (its <see cref="SettingOption.Value"/> never changes).</summary>
    public static SettingOption Option(SettingOption o, HelpPack pack)
    {
        ArgumentNullException.ThrowIfNull(o);
        ArgumentNullException.ThrowIfNull(pack);
        return pack.IsPseudo ? o with { Label = PseudoLocale.Transform(o.Label), Help = PseudoLocale.Transform(o.Help) } : o;
    }

    /// <summary>Any descriptor-owned English text as shown: unchanged, or pseudo for the pseudo pack.</summary>
    public static string Display(string english, HelpPack pack)
    {
        ArgumentNullException.ThrowIfNull(english);
        ArgumentNullException.ThrowIfNull(pack);
        return pack.IsPseudo ? PseudoLocale.Transform(english) : english;
    }

    private static string Pick(string over, string own) => string.IsNullOrEmpty(over) ? own : over;
}
