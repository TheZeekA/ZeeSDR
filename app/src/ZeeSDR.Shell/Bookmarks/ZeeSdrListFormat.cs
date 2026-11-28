// SPDX-License-Identifier: GPL-3.0-or-later
using System.Buffers;
using System.Text;
using System.Text.Json;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.Bookmarks;

/// <summary>One list of a ZeeSDR list file with the fields a store list doesn't keep (starter lists use them).</summary>
public sealed record ZeeSdrListEntry(BookmarkList List, string? Description, IReadOnlyList<string> Regions);

/// <summary>A parsed ZeeSDR list file: the import, and each list's description and regions.</summary>
public sealed record ZeeSdrListFile(BookmarkImport Import, IReadOnlyList<ZeeSdrListEntry> Entries);

/// <summary>
/// ZeeSDR's list format: <c>{"schema": "zeesdr-bookmarks/1", "lists": [{"name", "color"?, "description"?,
/// "regions"? [ISO-2], "shown"?, "bookmarks": [{"name", "frequency" (Hz), "bandwidth"? (Hz), "mode"?, "notes"?}]}]}</c>.
/// Unknown fields are ignored on read. <c>"shown"</c> is written only when false.
/// </summary>
public static class ZeeSdrListFormat
{
    public const string Schema = "zeesdr-bookmarks/1";

    private const int MaxRegions = 32;
    private const int MaxDescription = 500;

    public static ZeeSdrListFile Parse(string text, string fallbackListName)
    {
        using JsonDocument doc = JsonDocument.Parse(text, BookmarkFiles.JsonOptions);
        JsonElement root = doc.RootElement;
        if (root.ValueKind != JsonValueKind.Object
            || !root.TryGetProperty("schema", out JsonElement s) || s.ValueKind != JsonValueKind.String || s.GetString() != Schema)
        {
            throw new BookmarkFileException(ShellText.Get(HelpKeys.BmNotZeeSdrList));
        }

        var b = new ListBuilder(fallbackListName);
        var meta = new Dictionary<string, (string? Description, List<string> Regions)>(StringComparer.OrdinalIgnoreCase);
        if (!root.TryGetProperty("lists", out JsonElement lists) || lists.ValueKind != JsonValueKind.Array)
        {
            throw new BookmarkFileException(ShellText.Get(HelpKeys.BmZeeSdrNoLists));
        }

        foreach (JsonElement le in lists.EnumerateArray())
        {
            if (le.ValueKind != JsonValueKind.Object)
            {
                b.BadLists++;
                continue;
            }

            bool shown = !(le.TryGetProperty("shown", out JsonElement sh) && sh.ValueKind == JsonValueKind.False);
            string? name = b.OpenList(Str(le, "name"), shown, Str(le, "color"));
            if (name is null)
            {
                break;
            }

            if (!meta.TryGetValue(name, out var m))
            {
                m = (null, []);
            }

            string description = NameSanitizer.Clean(Str(le, "description"), MaxDescription);
            if (m.Description is null && description.Length > 0)
            {
                m.Description = description;
            }

            if (le.TryGetProperty("regions", out JsonElement regions) && regions.ValueKind == JsonValueKind.Array)
            {
                foreach (JsonElement r in regions.EnumerateArray())
                {
                    if (r.ValueKind == JsonValueKind.String && r.GetString() is { Length: 2 } code && code.All(char.IsAsciiLetter)
                        && m.Regions.Count < MaxRegions && !m.Regions.Contains(code, StringComparer.OrdinalIgnoreCase))
                    {
                        m.Regions.Add(code.ToUpperInvariant());
                    }
                }
            }

            meta[name] = m;
            if (!le.TryGetProperty("bookmarks", out JsonElement items) || items.ValueKind != JsonValueKind.Array)
            {
                continue;
            }

            int n = 0;
            foreach (JsonElement be in items.EnumerateArray())
            {
                n++;
                if (be.ValueKind != JsonValueKind.Object || Num(be, "frequency") is not double hz)
                {
                    b.Skipped++;
                    continue;
                }

                if (!b.Add(name, Str(be, "name"), hz, Num(be, "bandwidth"), Str(be, "mode"), Str(be, "notes"), n) && b.Full)
                {
                    break;
                }
            }
        }

        BookmarkImport import = b.Build();
        ZeeSdrListEntry[] entries = import.Lists
            .Select(l => meta.TryGetValue(l.Name, out var m) ? new ZeeSdrListEntry(l, m.Description, m.Regions.ToArray()) : new ZeeSdrListEntry(l, null, []))
            .ToArray();
        return new ZeeSdrListFile(import, entries);
    }

    public static string Write(IReadOnlyList<BookmarkList> lists)
    {
        var buf = new ArrayBufferWriter<byte>();
        using (var w = new Utf8JsonWriter(buf, new JsonWriterOptions { Indented = true }))
        {
            w.WriteStartObject();
            w.WriteString("schema", Schema);
            w.WriteStartArray("lists");
            foreach (BookmarkList l in lists)
            {
                w.WriteStartObject();
                w.WriteString("name", l.Name);
                if (l.Color is { } c)
                {
                    w.WriteString("color", c);
                }

                if (!l.Shown)
                {
                    w.WriteBoolean("shown", false);
                }

                w.WriteStartArray("bookmarks");
                foreach (Bookmark bm in l.Bookmarks)
                {
                    w.WriteStartObject();
                    w.WriteString("name", bm.Name);
                    w.WriteNumber("frequency", bm.FrequencyHz);
                    if (bm.BandwidthHz is { } bw)
                    {
                        w.WriteNumber("bandwidth", bw);
                    }

                    if (bm.Mode is { } mode)
                    {
                        w.WriteString("mode", mode);
                    }

                    if (bm.Notes is { } notes)
                    {
                        w.WriteString("notes", notes);
                    }

                    w.WriteEndObject();
                }

                w.WriteEndArray();
                w.WriteEndObject();
            }

            w.WriteEndArray();
            w.WriteEndObject();
        }

        return Encoding.UTF8.GetString(buf.WrittenSpan);
    }

    /// <summary>A string property, or null when absent, not a string or not valid text.</summary>
    internal static string? Str(JsonElement obj, string key)
    {
        if (!obj.TryGetProperty(key, out JsonElement v) || v.ValueKind != JsonValueKind.String)
        {
            return null;
        }

        try
        {
            return v.GetString();
        }
        catch (InvalidOperationException)
        {
            return null; // a lone surrogate escape
        }
    }

    internal static double? Num(JsonElement obj, string key) =>
        obj.TryGetProperty(key, out JsonElement v) && v.ValueKind == JsonValueKind.Number && v.TryGetDouble(out double d) && double.IsFinite(d) ? d : null;
}
