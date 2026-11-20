// SPDX-License-Identifier: GPL-3.0-or-later
using Windows.Globalization.NumberFormatting;
using ZeeSDR.Shell.Text;

namespace ZeeSDR.App.Controls;

/// <summary>
/// The number box format of a setting measured in Hz (a snap interval, a CW tone): it reads <c>100 kHz</c>, not
/// <c>100000</c> (<see cref="FrequencyText.Short"/>), and takes <c>100k</c>, <c>12.5 kHz</c> or a bare number of Hz
/// (<see cref="FrequencyText.TryParseHz"/>). Text it can't read gives no number, which the box shows as the owner's
/// value again.
/// </summary>
public sealed partial class HzNumberFormatter : INumberFormatter2, INumberParser, IReadBackFormatter
{
    public static HzNumberFormatter Instance { get; } = new();

    public string FormatDouble(double value) => FrequencyText.Short(value, UiFormat.Culture);

    public string FormatInt(long value) => FrequencyText.Short(value, UiFormat.Culture);

    public string FormatUInt(ulong value) => FrequencyText.Short(value, UiFormat.Culture);

    public double? ParseDouble(string text) => FrequencyText.TryParseHz(text, out double hz) ? hz : null;

    public long? ParseInt(string text) =>
        FrequencyText.TryParseHz(text, out double hz) && hz <= long.MaxValue ? (long)Math.Round(hz, MidpointRounding.AwayFromZero) : null;

    public ulong? ParseUInt(string text) =>
        FrequencyText.TryParseHz(text, out double hz) && hz <= ulong.MaxValue ? (ulong)Math.Round(hz, MidpointRounding.AwayFromZero) : null;
}
