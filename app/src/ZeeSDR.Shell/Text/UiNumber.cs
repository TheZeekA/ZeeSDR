// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text;

namespace ZeeSDR.Shell.Text;

/// <summary>
/// A plain number the user reads or types (a setting's number box). It is shown with the display culture's decimal
/// separator (<see cref="UiFormat"/>) and read with the frequency rule (P7, ruling I4): <c>.</c> is always a decimal point;
/// <c>,</c> is a decimal point when it is the only separator, otherwise a thousands separator; anything ambiguous is refused.
/// </summary>
public static class UiNumber
{
    private const int MaxInputLength = 64;

    private static readonly NumberFormatInfo Dot = Info(".");
    private static readonly NumberFormatInfo Comma = Info(",");

    private static NumberFormatInfo Info(string separator)
    {
        var nfi = (NumberFormatInfo)CultureInfo.InvariantCulture.NumberFormat.Clone();
        nfi.NumberDecimalSeparator = separator;
        nfi.NegativeSign = "-";
        return nfi;
    }

    /// <summary>Formats <paramref name="v"/> with <paramref name="decimals"/> places and the display culture's separator, with an ASCII minus (so it reads back).</summary>
    public static string Format(double v, int decimals) => Format(v, decimals, UiFormat.Culture);

    public static string Format(double v, int decimals, IFormatProvider provider)
    {
        if (!double.IsFinite(v))
        {
            return "";
        }

        string s = v.ToString("F" + Math.Clamp(decimals, 0, 15).ToString(CultureInfo.InvariantCulture), UiFormat.SeparatorOf(provider) == ',' ? Comma : Dot);
        return s[0] == '-' && !s.Any(c => c is >= '1' and <= '9') ? s[1..] : s;
    }

    /// <summary>
    /// Reads a typed number. Spaces, underscores, apostrophes and the thin and no-break spaces are ignored; a leading <c>-</c> or U+2212 makes it
    /// negative. Exponents, letters, other separators, <c>1.234,5</c> (a dot before a comma) and <c>1,2,3</c> (thousands groups that
    /// are not three digits) are refused.
    /// </summary>
    public static bool TryParse(string s, out double v)
    {
        v = 0;
        if (s is null || s.Length > MaxInputLength)
        {
            return false;
        }

        var sb = new StringBuilder(s.Length);
        foreach (char c in s)
        {
            if (c is not (' ' or '_' or '\'' or ' ' or ' ' or ' ' or '\t'))
            {
                sb.Append(c);
            }
        }

        string t = sb.ToString();
        bool negative = false;
        if (t.Length > 0 && t[0] is '-' or '−')
        {
            negative = true;
            t = t[1..];
        }

        int dots = 0, commas = 0, digits = 0, lastComma = -1, dotAt = -1;
        for (int i = 0; i < t.Length; i++)
        {
            char c = t[i];
            if (c == '.')
            {
                dots++;
                dotAt = i;
            }
            else if (c == ',')
            {
                commas++;
                lastComma = i;
            }
            else if (c is >= '0' and <= '9')
            {
                digits++;
            }
            else
            {
                return false;
            }
        }

        if (digits == 0 || dots > 1)
        {
            return false;
        }

        string clean;
        if (commas == 0)
        {
            clean = t;
        }
        else if (dots == 0 && commas == 1)
        {
            clean = t.Replace(',', '.');
        }
        else
        {
            // Commas are thousands separators here: they must come before any dot, and every group must be three digits.
            if (dots == 1 && lastComma > dotAt)
            {
                return false;
            }

            string whole = dots == 1 ? t[..dotAt] : t;
            string[] groups = whole.Split(',');
            if (groups[0].Length is < 1 or > 3 || groups.Skip(1).Any(g => g.Length != 3))
            {
                return false;
            }

            clean = t.Replace(",", "", StringComparison.Ordinal);
        }

        if (!double.TryParse(clean, NumberStyles.AllowDecimalPoint, CultureInfo.InvariantCulture, out double x) || !double.IsFinite(x))
        {
            return false;
        }

        v = negative ? -x : x;
        return true;
    }
}
