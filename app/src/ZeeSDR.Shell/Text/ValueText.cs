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

        if (d.Type == SettingType.Frequency)
        {
            return Hz(x);
        }

        if (ControlKindMapper.Map(d) == ControlKind.Percent)
        {
            return Number(Math.Round(x * 100), 0) + " %";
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

    // Stand-in for FrequencyText.Short (Task 9 moves this).
    private static string Hz(double hz)
    {
        double a = Math.Abs(hz);
        (double div, string unit) = a >= 1e9 ? (1e9, "GHz") : a >= 1e6 ? (1e6, "MHz") : a >= 1e3 ? (1e3, "kHz") : (1.0, "Hz");
        string s = Number(hz / div, 3);
        if (s.Contains('.', StringComparison.Ordinal))
        {
            s = s.TrimEnd('0').TrimEnd('.');
        }

        return s + " " + unit;
    }
}
