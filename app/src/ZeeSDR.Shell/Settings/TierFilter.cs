// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Settings;

/// <summary>Decides which settings the Simple/Advanced tier shows. An engine-invisible setting is never shown.</summary>
public static class TierFilter
{
    /// <summary>True when <paramref name="d"/> is shown for <paramref name="uiTier"/> (Advanced shows all, Simple shows Simple ones and pinned ones).</summary>
    public static bool IsShown(SettingDescriptor d, Tier uiTier, bool pinned)
    {
        ArgumentNullException.ThrowIfNull(d);
        return d.Visible && (uiTier == Tier.Advanced || d.Tier == Tier.Simple || pinned);
    }

    /// <summary>True when the user may pin <paramref name="d"/> into Simple mode.</summary>
    public static bool CanPin(SettingDescriptor d)
    {
        ArgumentNullException.ThrowIfNull(d);
        return d.Tier == Tier.Advanced && !d.ReadOnly && !Connections.LanGuard.IsLanSwitch(d); // "Allow other computers" is never pinned (ruling I2)
    }
}
