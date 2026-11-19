// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text;
using System.Text.Json;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Text;

namespace ZeeSDR.Shell.Help;

/// <summary>The hover tooltip of a setting row: label, short help, then "Now: value — meaning" (P3).</summary>
public static class TooltipText
{
    public static string Build(SettingDescriptor d, JsonElement value, HelpPack pack)
    {
        ArgumentNullException.ThrowIfNull(d);
        ArgumentNullException.ThrowIfNull(pack);
        var sb = new StringBuilder(d.Label);
        string shortHelp = HelpResolver.Resolve(d, pack).Short;
        if (shortHelp.Length > 0)
        {
            sb.Append('\n').Append(shortHelp);
        }

        if (value.ValueKind is not (JsonValueKind.Undefined or JsonValueKind.Null) && d.Type != SettingType.Action)
        {
            sb.Append('\n').Append("Now: ").Append(ValueText.Format(d, value));
            string? meaning = ValueMeaning.Describe(d, value, pack);
            if (meaning is not null)
            {
                sb.Append(CultureInfo.InvariantCulture, $" — {meaning}");
            }
        }

        return sb.ToString();
    }
}
