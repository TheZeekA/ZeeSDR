// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace ZeeSDR.Shell.Decoders;

/// <summary>
/// Decoder protocol 1 (engine → shell), checked again on this side: every shape and limit of the contract. Any
/// violation returns null and counts one in <see cref="Dropped"/>; nothing is thrown to the caller. Unknown extra fields
/// are ignored, so the protocol can grow. Text is cleaned with <see cref="DecoderText.Clean"/>. Pure.
/// </summary>
public static partial class DecoderProtocol
{
    public const int MaxViews = 16;
    public const int MaxColumns = 12;
    public const int MaxTitleBytes = 64;
    public const int MaxLogBytes = 300;
    public const int MaxImageBytes = 393_216;
    public const int MaxJsonBytes = 1 << 20;

    /// <summary>The range of a time cell (ms since the Unix epoch): what <see cref="DateTimeOffset"/> holds.</summary>
    public const double MinTimeMs = -62135596800000d;

    public const double MaxTimeMs = 253402300799999d;

    private static int dropped;

    /// <summary>How many replies (or rows) were dropped for breaking the protocol since start.</summary>
    public static int Dropped => Volatile.Read(ref dropped);

    /// <summary>A <c>describe</c> reply; null unless it is protocol 1 within every limit (a protocol other than 1 is null too).</summary>
    public static DecoderDescription? ParseDescription(string json)
    {
        try
        {
            using JsonDocument doc = Parse(json);
            JsonElement r = doc.RootElement;
            if (r.ValueKind != JsonValueKind.Object || Int(r, "protocol") is not { } protocol || !Str(r, "title", MaxTitleBytes, out string title)
                || !r.TryGetProperty("views", out JsonElement views) || views.ValueKind != JsonValueKind.Array || views.GetArrayLength() > MaxViews)
            {
                return Drop<DecoderDescription>();
            }

            var list = new List<DecoderView>();
            var ids = new HashSet<string>(StringComparer.Ordinal);
            foreach (JsonElement v in views.EnumerateArray())
            {
                if (ParseView(v) is not { } view || !ids.Add(view.Id))
                {
                    return Drop<DecoderDescription>();
                }

                list.Add(view);
            }

            return new DecoderDescription((int)protocol, title, list);
        }
        catch (JsonException)
        {
            return Drop<DecoderDescription>();
        }
    }

    /// <summary>
    /// A <c>rows</c> reply for <paramref name="view"/>. A row whose cells don't follow the columns, whose seq isn't
    /// above <paramref name="sinceSeq"/> and above the row before it (review M-4), is dropped (and counted) on its own; a
    /// malformed reply is null.
    /// </summary>
    public static RowBatch? ParseRows(string json, DecoderView view, long sinceSeq = long.MinValue)
    {
        ArgumentNullException.ThrowIfNull(view);
        if (view.Kind is not (DecoderViewKind.Table or DecoderViewKind.Log))
        {
            return Drop<RowBatch>();
        }

        try
        {
            using JsonDocument doc = Parse(json);
            JsonElement r = doc.RootElement;
            if (r.ValueKind != JsonValueKind.Object || Int(r, "generation") is not { } generation || Int(r, "firstSeq") is not { } first
                || Int(r, "lastSeq") is not { } last || !r.TryGetProperty("rows", out JsonElement rows) || rows.ValueKind != JsonValueKind.Array
                || rows.GetArrayLength() > 2000)
            {
                return Drop<RowBatch>();
            }

            var list = new List<DecoderRow>();
            long previous = sinceSeq;
            foreach (JsonElement row in rows.EnumerateArray())
            {
                if (ParseRow(row, view) is { } ok && ok.Seq > previous)
                {
                    list.Add(ok);
                    previous = ok.Seq;
                }
                else
                {
                    Interlocked.Increment(ref dropped);
                }
            }

            return new RowBatch(generation, first, last, list);
        }
        catch (JsonException)
        {
            return Drop<RowBatch>();
        }
    }

    /// <summary>An <c>image</c> reply for <paramref name="view"/>; null on any size, format or base64 mismatch.</summary>
    public static ImageChunk? ParseImage(string json, DecoderView view)
    {
        ArgumentNullException.ThrowIfNull(view);
        if (view.Kind != DecoderViewKind.Image)
        {
            return Drop<ImageChunk>();
        }

        try
        {
            using JsonDocument doc = Parse(json);
            JsonElement r = doc.RootElement;
            if (r.ValueKind != JsonValueKind.Object || Int(r, "generation") is not { } generation || Int(r, "width") is not { } width
                || Int(r, "height") is not { } height || Int(r, "fromRow") is not { } fromRow || Int(r, "rowCount") is not { } rowCount
                || !r.TryGetProperty("format", out JsonElement f) || f.ValueKind != JsonValueKind.String || Format(f.GetString()) is not { } format
                || !r.TryGetProperty("data", out JsonElement data) || data.ValueKind != JsonValueKind.String)
            {
                return Drop<ImageChunk>();
            }

            int bpp = format == PixelFormat.Rgb8 ? 3 : 1;
            if (width != view.Width || format != view.Format || height < 0 || height > view.MaxHeight || fromRow < 0 || rowCount < 0
                || rowCount > Math.Max(0, height - fromRow) || rowCount * width * bpp > MaxImageBytes)
            {
                return Drop<ImageChunk>();
            }

            int expected = (int)(rowCount * width * bpp);
            byte[] pixels = new byte[expected];
            string b64 = data.GetString() ?? "";
            if (expected == 0 ? b64.Length != 0 : !Convert.TryFromBase64String(b64, pixels, out int written) || written != expected
                || Base64Length(b64) != expected)
            {
                return Drop<ImageChunk>();
            }

            return new ImageChunk(generation, (int)width, (int)height, format, (int)fromRow, (int)rowCount, pixels);
        }
        catch (JsonException)
        {
            return Drop<ImageChunk>();
        }
    }

    /// <summary>A telemetry <c>state</c>; anything unknown (or null) reads as <see cref="DecoderState.Off"/>.</summary>
    public static DecoderState ParseState(string? value) => value switch
    {
        "waiting" => DecoderState.Waiting,
        "receiving" => DecoderState.Receiving,
        "outOfBand" => DecoderState.OutOfBand,
        _ => DecoderState.Off,
    };

    private static JsonDocument Parse(string json)
    {
        if (json is null || json.Length > MaxJsonBytes)
        {
            throw new JsonException("too large");
        }

        return JsonDocument.Parse(json, new JsonDocumentOptions { MaxDepth = 16 });
    }

    private static T? Drop<T>()
        where T : class
    {
        Interlocked.Increment(ref dropped);
        return null;
    }

    private static DecoderView? ParseView(JsonElement v)
    {
        if (v.ValueKind != JsonValueKind.Object || !v.TryGetProperty("id", out JsonElement idEl) || idEl.ValueKind != JsonValueKind.String
            || idEl.GetString() is not { } id || !ViewId().IsMatch(id) || !Str(v, "title", MaxTitleBytes, out string title)
            || !v.TryGetProperty("kind", out JsonElement kindEl) || kindEl.ValueKind != JsonValueKind.String)
        {
            return null;
        }

        bool sensitive = v.TryGetProperty("sensitive", out JsonElement s) && s.ValueKind == JsonValueKind.True;
        if (v.TryGetProperty("sensitive", out s) && s.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
        {
            return null;
        }

        var none = new Dictionary<string, string>(StringComparer.Ordinal);
        switch (kindEl.GetString())
        {
            case "table":
            case "log":
            {
                bool table = kindEl.GetString() == "table";
                if (Int(v, "maxRows") is not { } maxRows || maxRows is < 1 or > 2000)
                {
                    return null;
                }

                var columns = new List<DecoderColumn>();
                if (table)
                {
                    if (!v.TryGetProperty("columns", out JsonElement cols) || cols.ValueKind != JsonValueKind.Array || cols.GetArrayLength() is < 1 or > MaxColumns)
                    {
                        return null;
                    }

                    var colIds = new HashSet<string>(StringComparer.Ordinal);
                    foreach (JsonElement c in cols.EnumerateArray())
                    {
                        if (c.ValueKind != JsonValueKind.Object || !c.TryGetProperty("id", out JsonElement cid) || cid.ValueKind != JsonValueKind.String
                            || cid.GetString() is not { } colId || !ViewId().IsMatch(colId) || !colIds.Add(colId)
                            || !Str(c, "title", MaxTitleBytes, out string ct) || !c.TryGetProperty("kind", out JsonElement ck)
                            || ck.ValueKind != JsonValueKind.String || Cell(ck.GetString()) is not { } cellKind)
                        {
                            return null;
                        }

                        columns.Add(new DecoderColumn(colId, ct, cellKind));
                    }
                }
                else
                {
                    columns.Add(new DecoderColumn("text", title, CellKind.Text));
                }

                return new DecoderView(id, table ? DecoderViewKind.Table : DecoderViewKind.Log, title, sensitive, columns, (int)maxRows, 0,
                    PixelFormat.Gray8, 0, null, none);
            }

            case "image":
            {
                if (Int(v, "width") is not { } width || width is < 1 or > 4096 || !v.TryGetProperty("format", out JsonElement f)
                    || f.ValueKind != JsonValueKind.String || Format(f.GetString()) is not { } format)
                {
                    return null;
                }

                long maxHeight = v.TryGetProperty("maxHeight", out JsonElement mh) ? (Int(v, "maxHeight") ?? -1) : 8192;
                if (maxHeight is < 1 or > 16384)
                {
                    return null;
                }

                return new DecoderView(id, DecoderViewKind.Image, title, sensitive, [], 0, (int)width, format, (int)maxHeight, null, none);
            }

            case "meter":
            {
                if (!v.TryGetProperty("style", out JsonElement st) || st.ValueKind != JsonValueKind.String || st.GetString() is not ("compass" or "level")
                    || !v.TryGetProperty("keys", out JsonElement keys) || keys.ValueKind != JsonValueKind.Object)
                {
                    return null;
                }

                var map = new Dictionary<string, string>(StringComparer.Ordinal);
                foreach (JsonProperty p in keys.EnumerateObject())
                {
                    if (p.Value.ValueKind != JsonValueKind.String || p.Value.GetString() is not { } key || !ViewId().IsMatch(key)
                        || !ViewId().IsMatch(p.Name) || map.Count >= 8)
                    {
                        return null;
                    }

                    map[p.Name] = key;
                }

                return new DecoderView(id, DecoderViewKind.Meter, title, sensitive, [], 0, 0, PixelFormat.Gray8, 0, st.GetString(), map);
            }

            default:
                return null;
        }
    }

    private static DecoderRow? ParseRow(JsonElement row, DecoderView view)
    {
        if (row.ValueKind != JsonValueKind.Object || Int(row, "seq") is not { } seq || !row.TryGetProperty("whenMs", out JsonElement w)
            || w.ValueKind != JsonValueKind.Number || !w.TryGetDouble(out double whenMs) || !double.IsFinite(whenMs)
            || !row.TryGetProperty("cells", out JsonElement cells) || cells.ValueKind != JsonValueKind.Array
            || cells.GetArrayLength() != view.Columns.Count)
        {
            return null;
        }

        var list = new List<DecoderCell>(view.Columns.Count);
        int i = 0;
        foreach (JsonElement c in cells.EnumerateArray())
        {
            CellKind kind = view.Columns[i++].Kind;
            if (c.ValueKind == JsonValueKind.Null)
            {
                list.Add(new DecoderCell(kind == CellKind.Text ? "" : null, null)); // a missing value shows as "" (review M-2)
                continue;
            }

            if (kind == CellKind.Text)
            {
                if (c.ValueKind != JsonValueKind.String)
                {
                    return null;
                }

                list.Add(new DecoderCell(DecoderText.Clean(c.GetString(), view.Kind == DecoderViewKind.Log ? MaxLogBytes : DecoderText.MaxBytes), null));
            }
            else
            {
                if (c.ValueKind != JsonValueKind.Number || !c.TryGetDouble(out double n) || !double.IsFinite(n)
                    || (kind == CellKind.Time && n is < MinTimeMs or > MaxTimeMs))
                {
                    return null; // review M-3: a time outside what a date can hold drops the row
                }

                list.Add(new DecoderCell(null, n));
            }
        }

        DateTimeOffset when;
        try
        {
            when = DateTimeOffset.FromUnixTimeMilliseconds((long)Math.Clamp(whenMs, -62135596800000d, 253402300799999d));
        }
        catch (ArgumentOutOfRangeException)
        {
            return null;
        }

        return new DecoderRow(seq, when, list);
    }

    private static long? Int(JsonElement o, string key) =>
        o.TryGetProperty(key, out JsonElement v) && v.ValueKind == JsonValueKind.Number && v.TryGetInt64(out long n) ? n : null;

    private static bool Str(JsonElement o, string key, int maxBytes, out string value)
    {
        value = "";
        if (!o.TryGetProperty(key, out JsonElement v) || v.ValueKind != JsonValueKind.String || v.GetString() is not { } s
            || Encoding.UTF8.GetByteCount(s) > maxBytes)
        {
            return false;
        }

        value = DecoderText.Clean(s, maxBytes);
        return true;
    }

    private static PixelFormat? Format(string? s) => s switch { "gray8" => PixelFormat.Gray8, "rgb8" => PixelFormat.Rgb8, _ => null };

    private static CellKind? Cell(string? s) => s switch
    {
        "time" => CellKind.Time,
        "text" => CellKind.Text,
        "number" => CellKind.Number,
        "frequency" => CellKind.Frequency,
        _ => null,
    };

    /// <summary>The byte count a base64 string decodes to (padding counted), or -1 when its length isn't a multiple of 4.</summary>
    private static long Base64Length(string b64)
    {
        if (b64.Length % 4 != 0)
        {
            return -1;
        }

        int pad = b64.EndsWith("==", StringComparison.Ordinal) ? 2 : b64.EndsWith('=') ? 1 : 0;
        return (b64.Length / 4 * 3L) - pad;
    }

    [GeneratedRegex("^[a-z][a-zA-Z0-9]{0,31}$", RegexOptions.CultureInvariant)]
    private static partial Regex ViewId();
}
