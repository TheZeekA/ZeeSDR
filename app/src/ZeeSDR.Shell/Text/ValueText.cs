// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text.Json;
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.Text;

/// <summary>Formats a setting value for display.</summary>
public static class ValueText
{
    private const string Dash = "—";
    private const char Minus = '−';
    private const double MaxPlain = 1e15;

    /// <summary>True for a number setting measured in Hz, which reads as a frequency (<see cref="FrequencyText.Short"/>).</summary>
    public static bool IsHz(SettingDescriptor d) =>
        d is not null && d.Type is SettingType.Int or SettingType.Float && string.Equals(d.Unit, "Hz", StringComparison.Ordinal);

    public static string Format(SettingDescriptor d, JsonElement v)
    {
        ArgumentNullException.ThrowIfNull(d);
        switch (v.ValueKind)
        {
            case JsonValueKind.Undefined:
            case JsonValueKind.Null:
                return Dash;
            case JsonValueKind.True:
                return "On";
            case JsonValueKind.False:
                return "Off";
        }

        if (d.Type == SettingType.Enum)
        {
            string raw = v.ValueKind == JsonValueKind.String ? v.GetString() ?? "" : v.GetRawText();
            foreach (SettingOption o in d.Options)
            {
                if (string.Equals(o.Value, raw, StringComparison.Ordinal))
                {
                    return o.Label;
                }
            }

            return raw;
        }

        if (v.ValueKind != JsonValueKind.Number)
        {
            return v.ValueKind == JsonValueKind.String ? v.GetString() ?? "" : v.GetRawText();
        }

        double x = v.GetDouble();
        if (!double.IsFinite(x))
        {
            return Dash;
        }

        if (d.Type == SettingType.Frequency || IsHz(d))
        {
            // A frequency, or a number measured in Hz (a snap interval): "100 kHz", not "100000 Hz".
            return FrequencyText.Short(x);
        }

        if (d.Type == SettingType.Float && d.Min == 0 && d.Max == 1 && d.Unit.Length == 0)
        {
            return Number(Math.Round(x * 100, MidpointRounding.AwayFromZero), 0) + " %";
        }

        if (Math.Abs(x) >= MaxPlain)
        {
            string g = x.ToString("G6", CultureInfo.InvariantCulture).Replace("-", Minus.ToString(), StringComparison.Ordinal);
            return d.Unit.Length > 0 ? g + " " + d.Unit : g;
        }

        int decimals = d.Step > 0 ? (int)Math.Clamp(Math.Ceiling(-Math.Log10(d.Step)), 0, 3) : 1;
        string text = Number(x, decimals);
        return d.Unit.Length > 0 ? text + " " + d.Unit : text;
    }

    private static string Number(double x, int decimals)
    {
        string s = x.ToString("F" + decimals.ToString(CultureInfo.InvariantCulture), CultureInfo.InvariantCulture);
        if (s[0] == '-')
        {
            s = s.Any(c => c is >= '1' and <= '9') ? Minus + s[1..] : s[1..];
        }

        return s;
    }
}
