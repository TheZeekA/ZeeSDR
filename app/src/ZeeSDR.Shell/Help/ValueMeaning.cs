// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.Help;

/// <summary>What a setting's current value means, in plain words ("narrow: walkie-talkies…"), or null.</summary>
public static class ValueMeaning
{
    /// <summary>
    /// An enum gives the chosen option's help; a number or frequency gives the first value hint with value &lt; Below.
    /// Bool, string, file, action, color and read-only settings, and values that can't be read, give null.
    /// </summary>
    public static string? Describe(SettingDescriptor d, JsonElement value, HelpPack pack)
    {
        ArgumentNullException.ThrowIfNull(d);
        ArgumentNullException.ThrowIfNull(pack);
        if (d.ReadOnly)
        {
            return null;
        }

        switch (d.Type)
        {
            case SettingType.Enum:
                {
                    string? raw = value.ValueKind switch
                    {
                        JsonValueKind.String => value.GetString(),
                        JsonValueKind.Number => value.GetRawText(),
                        _ => null,
                    };
                    if (raw is null)
                    {
                        return null;
                    }

                    SettingOption? o = d.Options.FirstOrDefault(o => string.Equals(o.Value, raw, StringComparison.Ordinal));
                    return string.IsNullOrEmpty(o?.Help) ? null : o.Help;
                }

            case SettingType.Int:
            case SettingType.Float:
            case SettingType.Frequency:
                {
                    if (value.ValueKind != JsonValueKind.Number || !value.TryGetDouble(out double x) || !double.IsFinite(x))
                    {
                        return null;
                    }

                    foreach (ValueHint h in pack.ValueHints(d.Id))
                    {
                        if (x < h.Below)
                        {
                            return h.Text;
                        }
                    }

                    return null;
                }

            default:
                return null;
        }
    }
}
