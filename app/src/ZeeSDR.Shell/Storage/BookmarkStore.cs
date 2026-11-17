// SPDX-License-Identifier: GPL-3.0-or-later
using System.Buffers;
using System.Diagnostics.CodeAnalysis;
using System.Text.Json;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.Storage;

/// <summary>A named group of bookmarks. Only lists with <see cref="Shown"/> set appear on the spectrum.</summary>
public sealed record BookmarkList(string Name, bool Shown, IReadOnlyList<Bookmark> Bookmarks);

/// <summary>
/// The user's bookmarks (<c>bookmarks.json</c>). Every change is saved at once with an atomic write. A damaged file is set
/// aside and the store starts empty. The file is untrusted: at most 4096 bookmarks are shown and 16384 are kept.
/// </summary>
public sealed class BookmarkStore
{
    /// <summary>The most bookmarks <see cref="Shown"/> returns.</summary>
    public const int MaxShown = 4096;

    private const int MaxTotal = 16384;
    private const int MaxLists = 256;
    private const int MaxNameLength = 200;
    private const string DefaultList = "General";

    private readonly object gate = new();
    private readonly AppPaths paths;
    private readonly Action<string> log;
    private readonly List<MutableList> lists = [];

    public BookmarkStore(AppPaths paths, Action<string> log)
    {
        this.paths = paths ?? throw new ArgumentNullException(nameof(paths));
        this.log = log ?? throw new ArgumentNullException(nameof(log));
        Load();
    }

    /// <summary>Raised (on the calling thread) after a successful change.</summary>
    public event Action? Changed;

    public IReadOnlyList<BookmarkList> Lists
    {
        get
        {
            lock (gate)
            {
                return lists.Select(l => new BookmarkList(l.Name, l.Shown, l.Items.ToArray())).ToArray();
            }
        }
    }

    /// <summary>The bookmarks of every shown list, in list order, at most <see cref="MaxShown"/>.</summary>
    public IReadOnlyList<Bookmark> Shown
    {
        get
        {
            lock (gate)
            {
                return lists.Where(l => l.Shown).SelectMany(l => l.Items).Take(MaxShown).ToArray();
            }
        }
    }

    /// <summary>Adds <paramref name="b"/> to its list (<c>"General"</c> when it names none). Invalid bookmarks are ignored.</summary>
    public void Add(Bookmark b)
    {
        ArgumentNullException.ThrowIfNull(b);
        bool changed;
        lock (gate)
        {
            changed = AddLocked(b.List, b) && Save();
        }

        if (changed)
        {
            Changed?.Invoke();
        }
    }

    /// <summary>Removes the bookmark in <paramref name="b"/>'s list with the same name and frequency (within 1 Hz).</summary>
    public void Remove(Bookmark b)
    {
        ArgumentNullException.ThrowIfNull(b);
        bool changed = false;
        lock (gate)
        {
            string listName = ListName(b.List);
            MutableList? l = lists.Find(x => SameName(x.Name, listName));
            int i = l?.Items.FindIndex(x => Same(x, b)) ?? -1;
            if (l is not null && i >= 0)
            {
                l.Items.RemoveAt(i);
                changed = Save();
            }
        }

        if (changed)
        {
            Changed?.Invoke();
        }
    }

    /// <summary>
    /// Merges imported lists: a list with an existing name is merged into it, and a bookmark with the same name and a
    /// frequency within 1 Hz of an existing one is dropped.
    /// </summary>
    public void MergeImported(IEnumerable<BookmarkList> imported)
    {
        ArgumentNullException.ThrowIfNull(imported);
        bool changed = false;
        lock (gate)
        {
            foreach (BookmarkList il in imported)
            {
                if (il is null)
                {
                    continue;
                }

                string name = ListName(il.Name);
                if (lists.Find(x => SameName(x.Name, name)) is null && lists.Count < MaxLists)
                {
                    lists.Add(new MutableList(name, il.Shown));
                    changed = true;
                }

                foreach (Bookmark b in il.Bookmarks ?? [])
                {
                    if (b is not null)
                    {
                        changed |= AddLocked(name, b);
                    }
                }
            }

            if (changed)
            {
                changed = Save();
            }
        }

        if (changed)
        {
            Changed?.Invoke();
        }
    }

    private static string ListName(string? name)
    {
        string n = (name ?? "").Trim();
        return n.Length == 0 ? DefaultList : Clip(n);
    }

    private static string Clip(string s) => s.Length > MaxNameLength ? s[..MaxNameLength] : s;

    private static bool SameName(string a, string b) => string.Equals(a, b, StringComparison.OrdinalIgnoreCase);

    private static bool Same(Bookmark a, Bookmark b) =>
        SameName(a.Name, b.Name) && Math.Abs(a.FrequencyHz - b.FrequencyHz) <= 1;

    private static bool Valid(double v) => double.IsFinite(v) && v > 0;

    /// <summary>Adds to the named list (creating it); false when invalid, a duplicate or over the cap.</summary>
    private bool AddLocked(string? listName, Bookmark b)
    {
        if (!Valid(b.FrequencyHz) || lists.Sum(l => l.Items.Count) >= MaxTotal)
        {
            return false;
        }

        string name = ListName(listName);
        MutableList? l = lists.Find(x => SameName(x.Name, name));
        if (l is null)
        {
            if (lists.Count >= MaxLists)
            {
                return false;
            }

            l = new MutableList(name, true);
            lists.Add(l);
        }

        Bookmark clean = new(Clip(b.Name ?? ""), b.FrequencyHz, b.BandwidthHz is { } bw && Valid(bw) ? bw : null,
            string.IsNullOrWhiteSpace(b.Mode) ? null : Clip(b.Mode), l.Name);
        if (l.Items.Any(x => Same(x, clean)))
        {
            return false;
        }

        l.Items.Add(clean);
        return true;
    }

    private void Load()
    {
        try
        {
            string? text = AtomicFile.ReadAllTextBounded(paths.BookmarksJson);
            if (text is null)
            {
                return;
            }

            ParseInto(text);
        }
        catch (Exception e) when (e is InvalidDataException or JsonException)
        {
            log($"bookmarks.json is damaged ({e.Message}); starting with no bookmarks.");
            lists.Clear();
            CorruptFile.MoveAside(paths.BookmarksJson, TimeProvider.System, log);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            log($"bookmarks.json could not be read ({e.Message}); starting with no bookmarks.");
            lists.Clear();
        }
    }

    private void ParseInto(string text)
    {
        using JsonDocument doc = JsonDocument.Parse(text, new JsonDocumentOptions { MaxDepth = SchemaParser.MaxDepth });
        if (doc.RootElement.ValueKind != JsonValueKind.Object)
        {
            throw new JsonException("The top level is not an object.");
        }

        if (!doc.RootElement.TryGetProperty("lists", out JsonElement arr) || arr.ValueKind != JsonValueKind.Array)
        {
            return;
        }

        int skipped = 0;
        foreach (JsonElement le in arr.EnumerateArray())
        {
            if (le.ValueKind != JsonValueKind.Object || lists.Count >= MaxLists)
            {
                skipped++;
                continue;
            }

            string name = ListName(le.TryGetProperty("name", out JsonElement n) && n.ValueKind == JsonValueKind.String ? n.GetString() : null);
            bool shown = !(le.TryGetProperty("shown", out JsonElement s) && s.ValueKind == JsonValueKind.False);
            MutableList l = lists.Find(x => SameName(x.Name, name)) ?? new MutableList(name, shown);
            if (!lists.Contains(l))
            {
                lists.Add(l);
            }

            if (!le.TryGetProperty("bookmarks", out JsonElement items) || items.ValueKind != JsonValueKind.Array)
            {
                continue;
            }

            foreach (JsonElement be in items.EnumerateArray())
            {
                if (!TryReadBookmark(be, l.Name, out Bookmark? b) || !AddLocked(l.Name, b))
                {
                    skipped++;
                }
            }
        }

        if (skipped > 0)
        {
            log($"bookmarks.json: skipped {skipped} unusable entries.");
        }
    }

    private static bool TryReadBookmark(JsonElement e, string list, [NotNullWhen(true)] out Bookmark? b)
    {
        b = null;
        if (e.ValueKind != JsonValueKind.Object
            || !e.TryGetProperty("name", out JsonElement n) || n.ValueKind != JsonValueKind.String
            || !e.TryGetProperty("frequency", out JsonElement f) || f.ValueKind != JsonValueKind.Number
            || !f.TryGetDouble(out double freq) || !Valid(freq))
        {
            return false;
        }

        double? bw = e.TryGetProperty("bandwidth", out JsonElement w) && w.ValueKind == JsonValueKind.Number && w.TryGetDouble(out double bwv) && Valid(bwv) ? bwv : null;
        string? mode = e.TryGetProperty("mode", out JsonElement m) && m.ValueKind == JsonValueKind.String ? m.GetString() : null;
        b = new Bookmark(n.GetString() ?? "", freq, bw, mode, list);
        return true;
    }

    /// <summary>Writes the file. Called with the lock held. False (and logged) on failure.</summary>
    private bool Save()
    {
        try
        {
            var buf = new ArrayBufferWriter<byte>();
            using (var w = new Utf8JsonWriter(buf, new JsonWriterOptions { Indented = true }))
            {
                w.WriteStartObject();
                w.WriteNumber("version", 1);
                w.WriteStartArray("lists");
                foreach (MutableList l in lists)
                {
                    w.WriteStartObject();
                    w.WriteString("name", l.Name);
                    w.WriteBoolean("shown", l.Shown);
                    w.WriteStartArray("bookmarks");
                    foreach (Bookmark b in l.Items)
                    {
                        w.WriteStartObject();
                        w.WriteString("name", b.Name);
                        w.WriteNumber("frequency", b.FrequencyHz);
                        if (b.BandwidthHz is { } bw)
                        {
                            w.WriteNumber("bandwidth", bw);
                        }

                        if (b.Mode is { } mode)
                        {
                            w.WriteString("mode", mode);
                        }

                        w.WriteEndObject();
                    }

                    w.WriteEndArray();
                    w.WriteEndObject();
                }

                w.WriteEndArray();
                w.WriteEndObject();
            }

            AtomicFile.WriteAllText(paths.BookmarksJson, System.Text.Encoding.UTF8.GetString(buf.WrittenSpan));
            return true;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            log($"bookmarks.json could not be saved: {e.Message}");
            return false;
        }
    }

    private sealed class MutableList(string name, bool shown)
    {
        public string Name { get; } = name;

        public bool Shown { get; } = shown;

        public List<Bookmark> Items { get; } = [];
    }
}
