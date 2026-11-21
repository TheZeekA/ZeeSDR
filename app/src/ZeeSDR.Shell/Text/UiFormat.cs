// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;

namespace ZeeSDR.Shell.Text;

/// <summary>
/// The culture text for the user is formatted in (5a P7). It defaults to <see cref="CultureInfo.CurrentCulture"/> (the
/// Windows region) and is changed only by the <c>--culture</c> test switch. Only the culture's decimal separator is taken,
/// and only <c>.</c> or <c>,</c>; digit grouping stays ZeeSDR's. Data (files, JSON, logs, the engine) never uses it.
/// </summary>
public static class UiFormat
{
    private static CultureInfo? culture;

    /// <summary>The display culture.</summary>
    public static CultureInfo Culture
    {
        get => Volatile.Read(ref culture) ?? CultureInfo.CurrentCulture;
        set => Volatile.Write(ref culture, value);
    }

    /// <summary>The culture set explicitly, or null while the display follows the Windows region (tests restore it exactly).</summary>
    internal static CultureInfo? Explicit
    {
        get => Volatile.Read(ref culture);
        set => Volatile.Write(ref culture, value);
    }

    /// <summary><c>'.'</c> or <c>','</c>: the display culture's decimal separator.</summary>
    public static char DecimalSeparator => SeparatorOf(Culture);

    /// <summary>The decimal separator of a format provider, reduced to <c>.</c> or <c>,</c> (anything else gives <c>.</c>).</summary>
    public static char SeparatorOf(IFormatProvider? provider) =>
        string.Equals(NumberFormatInfo.GetInstance(provider).NumberDecimalSeparator, ",", StringComparison.Ordinal) ? ',' : '.';
}
