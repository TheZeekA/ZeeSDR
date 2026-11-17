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

    // Stand-in for FrequencyText.Short (Task 9 moves this).
    private static string Hz(double hz)
    {
        if (Math.Abs(hz) >= MaxPlain)
        {
            return hz.ToString("G6", CultureInfo.InvariantCulture).Replace("-", Minus.ToString(), StringComparison.Ordinal) + " Hz";
        }

        (double Div, string Unit)[] units = [(1.0, "Hz"), (1e3, "kHz"), (1e6, "MHz"), (1e9, "GHz")];
        double a = Math.Abs(hz);
        int i = a >= 1e9 ? 3 : a >= 1e6 ? 2 : a >= 1e3 ? 1 : 0;
        double scaled = Math.Round(hz / units[i].Div, 3, MidpointRounding.AwayFromZero);
        if (Math.Abs(scaled) >= 1000 && i < 3)
        {
            i++;
            scaled = Math.Round(hz / units[i].Div, 3, MidpointRounding.AwayFromZero);
        }

        string s = Number(scaled, 3);
        if (s.Contains('.', StringComparison.Ordinal))
        {
            s = s.TrimEnd('0').TrimEnd('.');
        }

        return s + " " + units[i].Unit;
    }
}
