// SPDX-License-Identifier: GPL-3.0-or-later
using Windows.Globalization.NumberFormatting;
using ZeeSDR.Shell.Text;

namespace ZeeSDR.App.Controls;

/// <summary>
/// The number box format of a plain number setting (5a P7): it shows the display culture's decimal separator
/// (<see cref="UiNumber.Format(double, int)"/>) and reads both <c>0,5</c> and <c>0.5</c> (<see cref="UiNumber.TryParse"/>). Text it
/// can't read gives no number, which the box shows as the owner's value again.
/// </summary>
public sealed partial class CultureNumberFormatter(int decimals) : INumberFormatter2, INumberParser, IReadBackFormatter
{
    private readonly UiNumberFormat core = new(decimals);

    public string FormatDouble(double value) => core.FormatDouble(value);

    public string FormatInt(long value) => core.FormatDouble(value);

    public string FormatUInt(ulong value) => core.FormatDouble(value);

    public double? ParseDouble(string text) => core.ParseDouble(text);

    public long? ParseInt(string text) =>
        core.ParseDouble(text) is double v && Math.Abs(v) <= long.MaxValue ? (long)Math.Round(v, MidpointRounding.AwayFromZero) : null;

    public ulong? ParseUInt(string text) =>
        core.ParseDouble(text) is double v && v >= 0 && v <= ulong.MaxValue ? (ulong)Math.Round(v, MidpointRounding.AwayFromZero) : null;
}
