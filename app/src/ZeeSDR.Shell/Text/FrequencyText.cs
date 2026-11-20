// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text;

namespace ZeeSDR.Shell.Text;

/// <summary>Frequency text as the user types and reads it (P20). Culture-invariant.</summary>
public static class FrequencyText
{
    /// <summary>The highest frequency accepted (the engine's limit, 1 THz).</summary>
    public const double MaxHz = 1e12;

    private const string Dash = "—";
    private const char Minus = '\u2212';
    private const int MaxInputLength = 64;
    private const decimal BareMhzBelow = 10_000m;
    private const double MaxPlain = 1e15;

    private static readonly (string Suffix, decimal Scale)[] Suffixes =
    [
        ("ghz", 1e9m), ("mhz", 1e6m), ("khz", 1e3m), ("hz", 1m), ("g", 1e9m), ("m", 1e6m), ("k", 1e3m),
    ];

    /// <summary>
    /// Reads a frequency the user typed. Accepted suffixes are <c>Hz</c>, <c>k</c>/<c>kHz</c>, <c>M</c>/<c>MHz</c> and
    /// <c>G</c>/<c>GHz</c> (any case). Spaces, <c>_</c>, <c>'</c>, U+2009 and U+202F are ignored. A <c>,</c> is the
    /// decimal separator when it is the only separator, otherwise a thousands separator. A bare number below 10 000 is
    /// MHz, otherwise Hz. Negative, non-finite, exponent and out-of-range (above 1 THz) input is refused.
    /// </summary>
    public static bool TryParse(string text, out double hz) => Parse(text, BareMhzBelow, out hz);

    /// <summary>
    /// Reads a typed value of a setting measured in Hz (a snap interval, a CW tone): like <see cref="TryParse"/>, but a
    /// bare number is always Hz.
    /// </summary>
    public static bool TryParseHz(string text, out double hz) => Parse(text, 0m, out hz);

    private static bool Parse(string text, decimal bareMhzBelow, out double hz)
    {
        hz = 0;
        if (text is null || text.Length > MaxInputLength)
        {
            return false;
        }

        var sb = new StringBuilder(text.Length);
        foreach (char c in text)
        {
            if (c is not (' ' or '_' or '\'' or '\u2009' or '\u202F' or '\u00A0' or '\t'))
            {
                sb.Append(char.ToLowerInvariant(c));
            }
        }

        string s = sb.ToString();
        decimal? scale = null;
        foreach ((string suffix, decimal factor) in Suffixes)
        {
            if (s.EndsWith(suffix, StringComparison.Ordinal))
            {
                scale = factor;
                s = s[..^suffix.Length];
                break;
            }
        }

        if (s.Length == 0)
        {
            return false;
        }

        int dots = 0, commas = 0, digits = 0;
        foreach (char c in s)
        {
            if (c == '.')
            {
                dots++;
            }
            else if (c == ',')
            {
                commas++;
            }
            else if (c is >= '0' and <= '9')
            {
                digits++;
            }
            else
            {
                return false; // signs, exponents, letters, non-ASCII digits
            }
        }

        if (digits == 0 || dots > 1)
        {
            return false;
        }

        s = commas == 1 && dots == 0 ? s.Replace(',', '.') : s.Replace(",", "", StringComparison.Ordinal);
        if (!decimal.TryParse(s, NumberStyles.AllowDecimalPoint, CultureInfo.InvariantCulture, out decimal number))
        {
            return false;
        }

        decimal factorUsed = scale ?? (number < bareMhzBelow ? 1e6m : 1m);
        decimal result;
        try
        {
            result = number * factorUsed;
        }
        catch (OverflowException)
        {
            return false;
        }

        double value = (double)result;
        if (!double.IsFinite(value) || value < 0 || value > MaxHz)
        {
            return false;
        }

        hz = value;
        return true;
    }

    /// <summary>The toolbar form: MHz with 6 decimals grouped by three, for example <c>100.300 000 MHz</c> (U+0020 separators).</summary>
    public static string Toolbar(double hz) => Toolbar(hz, CultureInfo.InvariantCulture);

    /// <summary>The toolbar form with the decimal separator of <paramref name="provider"/> (<c>.</c> or <c>,</c>; anything else gives <c>.</c>): <c>100,300 000 MHz</c>.</summary>
    public static string Toolbar(double hz, IFormatProvider provider)
    {
        if (!double.IsFinite(hz) || Math.Abs(hz) >= MaxPlain)
        {
            return Dash;
        }

        long whole = (long)Math.Round(Math.Abs(hz), MidpointRounding.AwayFromZero); // whole Hz
        long mhz = whole / 1_000_000;
        long rest = whole % 1_000_000;
        string digits = rest.ToString("D6", CultureInfo.InvariantCulture);
        string text = mhz.ToString(CultureInfo.InvariantCulture) + UiFormat.SeparatorOf(provider) + digits[..3] + " " + digits[3..] + " MHz";
        return hz < 0 && whole != 0 ? Minus + text : text;
    }

    /// <summary>The short form: the largest unit that keeps the number at least 1, up to 3 decimals, trailing zeros dropped (<c>100.3 MHz</c>, <c>12.5 kHz</c>, <c>150 kHz</c>).</summary>
#pragma warning disable CA1720 // The shared contract names it Short (the short form), not the type.
    public static string Short(double hz) => Short(hz, CultureInfo.InvariantCulture);

    /// <summary>The short form with the decimal separator of <paramref name="provider"/>: <c>12,5 kHz</c>.</summary>
    public static string Short(double hz, IFormatProvider provider)
#pragma warning restore CA1720
    {
        char sep = UiFormat.SeparatorOf(provider);
        if (!double.IsFinite(hz))
        {
            return Dash;
        }

        if (Math.Abs(hz) >= MaxPlain)
        {
            return hz.ToString("G6", CultureInfo.InvariantCulture).Replace("-", Minus.ToString(), StringComparison.Ordinal).Replace('.', sep) + " Hz";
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

        string s = scaled.ToString("F3", CultureInfo.InvariantCulture);
        if (s[0] == '-')
        {
            s = s.Any(c => c is >= '1' and <= '9') ? Minus + s[1..] : s[1..];
        }

        if (s.Contains('.', StringComparison.Ordinal))
        {
            s = s.TrimEnd('0').TrimEnd('.');
        }

        return s.Replace('.', sep) + " " + units[i].Unit;
    }
}
