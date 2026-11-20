// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Text;

/// <summary>A number box's text format: what it shows for a value and how it reads text back. The read-back guard needs both.</summary>
public interface IReadBackFormatter
{
    string FormatDouble(double value);

    double? ParseDouble(string text);
}

/// <summary>
/// A number box re-reads its own text when it loses focus, and the displayed text has fewer decimals than the owner's value
/// (<c>1 000 500 Hz</c> shows as <c>1 001 000</c>, <c>0.25</c> as <c>0,3</c>). That is not an edit: the user typed nothing.
/// Only the text tells the two apart: the unchanged display text of the owner's value is a read-back, while other text that
/// parses to the same number is a real edit.
/// </summary>
public static class ReadBackGuard
{
    public static bool IsReadBack(IReadBackFormatter formatter, string boxText, double ownerValue, double boxValue)
    {
        ArgumentNullException.ThrowIfNull(formatter);
        return double.IsFinite(ownerValue) && !ownerValue.Equals(boxValue)
            && string.Equals(boxText, formatter.FormatDouble(ownerValue), StringComparison.Ordinal)
            && formatter.ParseDouble(boxText) is double shown && shown.Equals(boxValue);
    }
}

/// <summary>The plain-number box format (<see cref="UiNumber"/>) with a fixed number of decimals, for the setting rows' number boxes.</summary>
public sealed class UiNumberFormat(int decimals) : IReadBackFormatter
{
    public int Decimals { get; } = decimals;

    public string FormatDouble(double value) => UiNumber.Format(value, Decimals, UiFormat.Culture);

    public double? ParseDouble(string text) => UiNumber.TryParse(text, out double v) ? v : null;
}
