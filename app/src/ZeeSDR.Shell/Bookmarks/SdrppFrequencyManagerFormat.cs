// SPDX-License-Identifier: GPL-3.0-or-later
using System.Buffers;
using System.Globalization;
using System.Text;
using System.Text.Json;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Import;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.Bookmarks;

/// <summary>
/// SDR++'s <c>frequency_manager_config.json</c>: <c>{"lists": {"&lt;list&gt;": {"showOnWaterfall": bool,
/// "bookmarks": {"&lt;name&gt;": {"frequency", "bandwidth", "mode" (demodulator index)}}}}, "selectedList",
/// "bookmarkDisplayMode"}</c>.
/// </summary>
public static class SdrppFrequencyManagerFormat
{
    /// <summary>Parses file text (a JSON object with a <c>lists</c> object).</summary>
    public static BookmarkImport Parse(string text, string fallbackListName)
    {
        using JsonDocument doc = JsonDocument.Parse(text, BookmarkFiles.JsonOptions);
        ListBuilder b = Parse(doc.RootElement, fallbackListName, BookmarkFiles.MaxBookmarks)
            ?? throw new BookmarkFileException(ShellText.Get(HelpKeys.BmNoSdrppLists));
        return b.Build();
    }

    /// <summary>
    /// Parses a parsed file's root into a builder (null when it has no <c>lists</c> object). The SDR++ folder import uses
    /// this with its own cap and words its own warnings from the builder's counts.
    /// </summary>
    internal static ListBuilder? Parse(JsonElement root, string fallbackListName, int maxBookmarks)
    {
        if (root.ValueKind != JsonValueKind.Object || !root.TryGetProperty("lists", out JsonElement lists) || lists.ValueKind != JsonValueKind.Object)
        {
            return null;
        }

        var b = new ListBuilder(fallbackListName, maxBookmarks);
        foreach (JsonProperty lp in lists.EnumerateObject())
        {
            if (b.Full)
            {
                b.MarkCapped();
                break;
            }

            JsonElement l = lp.Value;
            if (l.ValueKind != JsonValueKind.Object || !l.TryGetProperty("bookmarks", out JsonElement items) || items.ValueKind != JsonValueKind.Object)
            {
                b.BadLists++;
                continue;
            }

            bool shown = !(l.TryGetProperty("showOnWaterfall", out JsonElement show) && show.ValueKind == JsonValueKind.False);
            string? name = b.OpenList(NameOf(lp), shown, null);
            if (name is null)
            {
                break;
            }

            int n = 0;
            foreach (JsonProperty bp in items.EnumerateObject())
            {
                n++;
                JsonElement e = bp.Value;
                if (e.ValueKind != JsonValueKind.Object || ZeeSdrListFormat.Num(e, "frequency") is not double hz)
                {
                    b.Skipped++;
                    continue;
                }

                string? mode = null;
                if (e.TryGetProperty("mode", out JsonElement me) && me.ValueKind == JsonValueKind.Number)
                {
                    // An index SDR++ doesn't have becomes a name RadioModes refuses, so it is counted as an unknown mode.
                    mode = me.TryGetDouble(out double m) && SdrppMaps.DemodName(m) is { } dn ? dn : "?";
                }

                if (!b.Add(name, NameOf(bp), hz, ZeeSdrListFormat.Num(e, "bandwidth"), mode, null, n) && b.Full)
                {
                    break;
                }
            }
        }

        return b;
    }

    /// <summary>
    /// Writes lists for SDR++. A bookmark without a mode is written as NFM; a missing bandwidth becomes the mode's
    /// default. Duplicate names in a list become <c>Name (2)</c>, <c>Name (3)</c>.
    /// </summary>
    public static string Write(IReadOnlyList<BookmarkList> lists)
    {
        var buf = new ArrayBufferWriter<byte>();
        using (var w = new Utf8JsonWriter(buf, new JsonWriterOptions { Indented = true }))
        {
            w.WriteStartObject();
            w.WriteNumber("bookmarkDisplayMode", 1);
            w.WriteStartObject("lists");
            var listNames = new HashSet<string>(StringComparer.Ordinal);
            foreach (BookmarkList l in lists)
            {
                w.WriteStartObject(Unique(l.Name, listNames));
                w.WriteBoolean("showOnWaterfall", l.Shown);
                w.WriteStartObject("bookmarks");
                var names = new HashSet<string>(StringComparer.Ordinal);
                foreach (Bookmark bm in l.Bookmarks)
                {
                    string mode = RadioModes.Normalize(bm.Mode) ?? "NFM";
                    double bw = bm.BandwidthHz ?? RadioModes.DefaultBandwidthHz(mode) ?? 12_500;
                    w.WriteStartObject(Unique(bm.Name, names));
                    w.WriteNumber("bandwidth", bw);
                    w.WriteNumber("frequency", bm.FrequencyHz);
                    w.WriteNumber("mode", SdrppMaps.DemodIndex(mode) ?? 0);
                    w.WriteEndObject();
                }

                w.WriteEndObject();
                w.WriteEndObject();
            }

            w.WriteEndObject();
            w.WriteString("selectedList", lists.Count > 0 ? lists[0].Name : "");
            w.WriteEndObject();
        }

        return Encoding.UTF8.GetString(buf.WrittenSpan);
    }

    private static string Unique(string name, HashSet<string> taken)
    {
        string n = name;
        for (int i = 2; !taken.Add(n); i++)
        {
            n = string.Create(CultureInfo.InvariantCulture, $"{name} ({i})");
        }

        return n;
    }

    /// <summary>A property's name, or null when it can't be read as text.</summary>
    private static string? NameOf(JsonProperty p)
    {
        try
        {
            return p.Name;
        }
        catch (InvalidOperationException)
        {
            return null;
        }
    }
}
