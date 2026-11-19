// SPDX-License-Identifier: GPL-3.0-or-later
using System.Buffers;
using System.Text;
using System.Text.Encodings.Web;
using System.Text.Json;

namespace ZeeSDR.Shell.Waterfall;

/// <summary>
/// A bookmark chip as the waterfall draws it: name, frequency, colour (<c>#RRGGBB</c>, null for the default), label
/// priority (0–9; the tuned station is 9) and a hover hint.
/// </summary>
public sealed record WaterfallBookmark(string Name, double FrequencyHz, string? Color, int Priority, string? Hint);

/// <summary>
/// The renderer's bookmark JSON (ruling B3): <c>[{"name", "frequency", "color"?, "priority", "hint"?}]</c>, at most
/// <see cref="MaxCount"/> entries and <see cref="MaxBytes"/> bytes, the order kept (so the matched bookmark stays
/// first). A hint is cut to <see cref="MaxHintBytes"/> bytes at a UTF-8 boundary; when the whole would be too large the
/// hints go first, then entries from the end.
/// </summary>
public static class WaterfallBookmarkJson
{
    public const int MaxCount = 4096;
    public const int MaxBytes = 900_000;
    public const int MaxHintBytes = 160;

    private static readonly JsonWriterOptions Options = new() { Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping };

    public static string Write(IReadOnlyList<WaterfallBookmark> items, bool includeHints)
    {
        ArgumentNullException.ThrowIfNull(items);
        List<byte[]> parts = Serialize(items, includeHints);
        if (includeHints && Total(parts) > MaxBytes)
        {
            parts = Serialize(items, false);
        }

        var sb = new StringBuilder("[");
        long size = 2;
        for (int i = 0; i < parts.Count; i++)
        {
            long add = parts[i].Length + (i > 0 ? 1 : 0);
            if (size + add > MaxBytes)
            {
                break;
            }

            if (i > 0)
            {
                sb.Append(',');
            }

            sb.Append(Encoding.UTF8.GetString(parts[i]));
            size += add;
        }

        return sb.Append(']').ToString();
    }

    /// <summary><paramref name="s"/> cut to at most <paramref name="maxBytes"/> UTF-8 bytes without splitting a character.</summary>
    public static string ClipUtf8(string s, int maxBytes)
    {
        ArgumentNullException.ThrowIfNull(s);
        if (Encoding.UTF8.GetByteCount(s) <= maxBytes)
        {
            return s;
        }

        int bytes = 0;
        int i = 0;
        while (i < s.Length)
        {
            int len = char.IsSurrogatePair(s, i) ? 2 : 1;
            int b = Encoding.UTF8.GetByteCount(s.AsSpan(i, len));
            if (bytes + b > maxBytes)
            {
                break;
            }

            bytes += b;
            i += len;
        }

        return s[..i];
    }

    private static long Total(List<byte[]> parts) => 2 + parts.Sum(p => (long)p.Length) + Math.Max(0, parts.Count - 1);

    private static List<byte[]> Serialize(IReadOnlyList<WaterfallBookmark> items, bool includeHints)
    {
        var parts = new List<byte[]>(Math.Min(items.Count, MaxCount));
        var buf = new ArrayBufferWriter<byte>();
        foreach (WaterfallBookmark b in items)
        {
            if (parts.Count >= MaxCount)
            {
                break;
            }

            if (b is null || !double.IsFinite(b.FrequencyHz))
            {
                continue;
            }

            buf.ResetWrittenCount();
            using (var w = new Utf8JsonWriter(buf, Options))
            {
                w.WriteStartObject();
                w.WriteString("name", b.Name ?? "");
                w.WriteNumber("frequency", b.FrequencyHz);
                if (b.Color is { } c)
                {
                    w.WriteString("color", c);
                }

                w.WriteNumber("priority", Math.Clamp(b.Priority, 0, 9));
                if (includeHints && !string.IsNullOrEmpty(b.Hint))
                {
                    w.WriteString("hint", ClipUtf8(b.Hint, MaxHintBytes));
                }

                w.WriteEndObject();
            }

            parts.Add(buf.WrittenSpan.ToArray());
        }

        return parts;
    }
}
