// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text;

namespace ZeeSDR.Shell.Decoders;

/// <summary>What a decoder view shows (protocol 1).</summary>
public enum DecoderViewKind { Table, Log, Image, Meter }

/// <summary>What a table column holds (protocol 1).</summary>
public enum CellKind { Time, Text, Number, Frequency }

/// <summary>An image view's pixels: one byte (grey) or three bytes (red, green, blue) per pixel.</summary>
public enum PixelFormat { Gray8, Rgb8 }

/// <summary>A decoder's telemetry <c>state</c> (P15).</summary>
public enum DecoderState { Off, Waiting, Receiving, OutOfBand }

public sealed record DecoderColumn(string Id, string Title, CellKind Kind);

/// <summary>One view of <c>describe</c>: table and log use the columns and <c>MaxRows</c>; image the size and format; meter the style and keys.</summary>
public sealed record DecoderView(string Id, DecoderViewKind Kind, string Title, bool Sensitive, IReadOnlyList<DecoderColumn> Columns,
    int MaxRows, int Width, PixelFormat Format, int MaxHeight, string? MeterStyle, IReadOnlyDictionary<string, string> MeterKeys)
{
    /// <summary>Bytes per pixel of <see cref="Format"/>.</summary>
    public int BytesPerPixel => Format == PixelFormat.Rgb8 ? 3 : 1;
}

/// <summary>A decoder's <c>describe</c> reply.</summary>
public sealed record DecoderDescription(int Protocol, string Title, IReadOnlyList<DecoderView> Views)
{
    public DecoderView? View(string id) => Views.FirstOrDefault(v => v.Id == id);
}

/// <summary>One table or log cell: text, or a number (time in ms since the Unix epoch, a number, or Hz).</summary>
// Review M-5: decoded content never reaches a log or an exception through ToString (pager privacy, P4).
public readonly record struct DecoderCell(string? Text, double? Number)
{
    public override string ToString() => "DecoderCell (redacted)";
}

public sealed record DecoderRow(long Seq, DateTimeOffset When, IReadOnlyList<DecoderCell> Cells)
{
    public override string ToString() => $"DecoderRow {{ Seq = {Seq}, {Cells.Count} cells (redacted) }}";
}

/// <summary>A <c>rows</c> reply: the generation, the first and last seq the decoder still holds, and the new rows oldest first.</summary>
public sealed record RowBatch(long Generation, long FirstSeq, long LastSeq, IReadOnlyList<DecoderRow> Rows)
{
    public override string ToString() => $"RowBatch {{ Generation = {Generation}, FirstSeq = {FirstSeq}, LastSeq = {LastSeq}, {Rows.Count} rows (redacted) }}";
}

/// <summary>An <c>image</c> reply: <paramref name="Pixels"/> holds <c>RowCount × Width × bpp</c> bytes, rows top to bottom.</summary>
public sealed record ImageChunk(long Generation, int Width, int Height, PixelFormat Format, int FromRow, int RowCount, byte[] Pixels);

/// <summary>
/// Cleans decoded text for the screen (4a M4, after the engine's own <c>cleanText</c>): the bookmark rules
/// (<see cref="Bookmarks.NameSanitizer"/>: C0 controls, DEL, bidi controls, unpaired surrogates), plus C1 controls,
/// U+2028/2029 (each becomes a space), U+FEFF and the zero-width characters, then at most 1 024 UTF-8 bytes.
/// </summary>
public static class DecoderText
{
    public const int MaxBytes = 1024;

    public static string Clean(string? s, int maxBytes = MaxBytes)
    {
        if (string.IsNullOrEmpty(s))
        {
            return "";
        }

        var sb = new StringBuilder(s.Length);
        foreach (char c in s)
        {
            if (c is '\u2028' or '\u2029')
            {
                sb.Append(' ');
            }
            else if (c is (>= '\u0080' and <= '\u009F') or '\uFEFF' or '\u200B' or '\u200C' or '\u200D' or '\u2060')
            {
                // C1 controls, the byte-order mark and the zero-width characters: removed
            }
            else
            {
                sb.Append(c);
            }
        }

        string t = Bookmarks.NameSanitizer.Clean(sb.ToString(), Math.Max(1, sb.Length));
        return ClipUtf8(t, maxBytes);
    }

    /// <summary>At most <paramref name="maxBytes"/> UTF-8 bytes, never splitting a character.</summary>
    public static string ClipUtf8(string s, int maxBytes)
    {
        if (Encoding.UTF8.GetByteCount(s) <= maxBytes)
        {
            return s;
        }

        int bytes = 0;
        int i = 0;
        while (i < s.Length)
        {
            int len = char.IsHighSurrogate(s[i]) && i + 1 < s.Length ? 2 : 1;
            int n = Encoding.UTF8.GetByteCount(s.AsSpan(i, len));
            if (bytes + n > maxBytes)
            {
                break;
            }

            bytes += n;
            i += len;
        }

        return s[..i].TrimEnd();
    }
}
