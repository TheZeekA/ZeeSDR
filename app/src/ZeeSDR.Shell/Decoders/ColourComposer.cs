// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Decoders;

/// <summary>
/// Builds the Meteor false-colour picture from two channel pictures (4b Q4.4, composed in the shell, not the engine).
/// Red and green come from channel 2 (APID 65) and blue from channel 1 (APID 64): the usual "2-2-1" composite
/// (planner's reading; checked against SatDump's composite list at the real-pass check). Rows are aligned by row index.
/// </summary>
public static class ColourComposer
{
    /// <summary>The view ids of the two channels (view <c>ch1</c> is APID 64, <c>ch2</c> is APID 65).</summary>
    public const string BlueChannelView = "ch1";

    public const string GreenChannelView = "ch2";

    /// <summary>
    /// The RGB bytes of rows <paramref name="fromRow"/> up to the number of rows both channels have, or null when either
    /// channel has no rows yet (a colour picture needs both) or there is nothing new. <paramref name="rows"/> is how many rows
    /// the result holds. Never reads past either channel's rows.
    /// </summary>
    public static byte[]? Compose(ReadOnlySpan<byte> blue, int blueRows, ReadOnlySpan<byte> green, int greenRows, int width, int fromRow, out int rows)
    {
        rows = 0;
        if (width <= 0 || blueRows <= 0 || greenRows <= 0 || fromRow < 0)
        {
            return null;
        }

        int common = Math.Min(blueRows, greenRows);
        common = (int)Math.Min(common, Math.Min(blue.Length, green.Length) / (long)width);
        if (fromRow >= common)
        {
            return null;
        }

        rows = common - fromRow;
        var o = new byte[checked(rows * width * 3)];
        int src = fromRow * width;
        for (int i = 0; i < rows * width; i++)
        {
            byte g = green[src + i];
            o[i * 3] = g;
            o[i * 3 + 1] = g;
            o[i * 3 + 2] = blue[src + i];
        }

        return o;
    }
}
