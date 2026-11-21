// SPDX-License-Identifier: GPL-3.0-or-later
using System.Buffers;
using System.Diagnostics.CodeAnalysis;
using System.Text;
using System.Text.Json;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.Storage;

/// <summary>
/// A named group of bookmarks. Only lists with <see cref="Shown"/> set appear on the spectrum. <see cref="Color"/> is
/// <c>#RRGGBB</c> or null (the default colour).
/// </summary>
public sealed record BookmarkList(string Name, bool Shown, IReadOnlyList<Bookmark> Bookmarks, string? Color = null);

/// <summary>
/// The user's bookmarks (<c>bookmarks.json</c>). A change is applied in memory at once and written atomically on the
/// thread pool, in order. A damaged file is set aside and the store starts empty. A file that cannot be read at all
/// (locked, access denied) is never overwritten: saving is paused, and the next save or <see cref="Flush"/> retries the
/// read first and then applies the changes made meanwhile on top of the file's contents. The file is untrusted: at most
/// 4096 bookmarks are shown and 16384 are kept.
/// File version 2 adds a list's <c>"color"</c> and a bookmark's <c>"notes"</c>; version 1 files load unchanged, and a
/// file with a newer version is read for what it understands and copied aside before the first save.
/// List names compare case-insensitively. Every list operation returns false and changes nothing when its input is
/// invalid, names a missing list, would duplicate a list or bookmark, or would go over a cap.
/// </summary>
public sealed class BookmarkStore
{
    /// <summary>The most bookmarks <see cref="Shown"/> returns.</summary>
    public const int MaxShown = 4096;

    private const int MaxTotal = 16384;
    private const int MaxLists = 256;
    private const int MaxNameLength = 200;
    private const int MaxNotesLength = 500;
    private const int FileVersion = 2;
    private const int MaxPending = 1000;
    private const string DefaultList = "General";

    private static readonly SearchValues<char> HexDigits = SearchValues.Create("0123456789abcdefABCDEF");

    private readonly object gate = new();
    private readonly AppPaths paths;
    private readonly Action<string> log;
    private readonly TimeProvider time = TimeProvider.System;
    private readonly List<MutableList> lists = [];
    private readonly List<Func<bool>> pending = [];
    private bool loadFailed;
    private bool dirty;
    private int backupPending;
    private int failing;
    private Task writeChain = Task.CompletedTask;

    public BookmarkStore(AppPaths paths, Action<string> log)
    {
        this.paths = paths ?? throw new ArgumentNullException(nameof(paths));
        this.log = log ?? throw new ArgumentNullException(nameof(log));
        CorruptFile.SweepTemps(paths.BookmarksJson, time);
        lock (gate)
        {
            loadFailed = !ReloadLocked();
        }
    }

    /// <summary>
    /// Raised on the calling thread, after the change is applied in memory (even if saving it failed), with no lock held.
    /// A subscriber that throws is ignored.
    /// </summary>
    public event Action? Changed;

    /// <summary>Raised once per failure streak, with a plain message, on a thread-pool or the calling thread.</summary>
    public event Action<string>? SaveFailed;

    public IReadOnlyList<BookmarkList> Lists
    {
        get
        {
            lock (gate)
            {
                return lists.Select(Snapshot).ToArray();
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
        Mutate(() => AddLocked(b.List, b));
    }

    /// <summary>Removes the bookmark in <paramref name="b"/>'s list with the same name and frequency (within 1 Hz).</summary>
    public void Remove(Bookmark b)
    {
        ArgumentNullException.ThrowIfNull(b);
        Mutate(() =>
        {
            string listName = ListName(b.List);
            MutableList? l = lists.Find(x => SameName(x.Name, listName));
            int i = l?.Items.FindIndex(x => Same(x, b)) ?? -1;
            if (l is null || i < 0)
            {
                return false;
            }

            l.Items.RemoveAt(i);
            return true;
        });
    }

    /// <summary>The list called <paramref name="name"/> (case-insensitive), or null.</summary>
    public BookmarkList? GetList(string name)
    {
        if (!NameUsable(name))
        {
            return null;
        }

        lock (gate)
        {
            MutableList? l = FindLocked(name);
            return l is null ? null : Snapshot(l);
        }
    }

    /// <summary>Creates an empty, shown list. False when the name is empty or taken, the colour invalid, or at the cap.</summary>
    public bool CreateList(string name, string? color)
    {
        if (!ColorValid(color) || !NameUsable(name))
        {
            return false;
        }

        return Mutate(() =>
        {
            string n = ListName(name);
            if (FindLocked(n) is not null || lists.Count >= MaxLists)
            {
                return false;
            }

            lists.Add(new MutableList(n, true) { Color = color });
            return true;
        });
    }

    /// <summary>Renames a list (and its bookmarks' list). Refused when another list already has the new name.</summary>
    public bool RenameList(string from, string to)
    {
        if (!NameUsable(from) || !NameUsable(to))
        {
            return false;
        }

        return Mutate(() =>
        {
            MutableList? l = FindLocked(from);
            string n = ListName(to);
            if (l is null || string.Equals(l.Name, n, StringComparison.Ordinal))
            {
                return false;
            }

            MutableList? other = FindLocked(n);
            if (other is not null && other != l)
            {
                return false;
            }

            l.Name = n;
            for (int i = 0; i < l.Items.Count; i++)
            {
                l.Items[i] = l.Items[i] with { List = n };
            }

            return true;
        });
    }

    /// <summary>Deletes a list and its bookmarks.</summary>
    public bool DeleteList(string name)
    {
        if (!NameUsable(name))
        {
            return false;
        }

        return Mutate(() =>
        {
            MutableList? l = FindLocked(name);
            return l is not null && lists.Remove(l);
        });
    }

    /// <summary>Shows or hides a list on the spectrum.</summary>
    public bool SetListShown(string name, bool shown)
    {
        if (!NameUsable(name))
        {
            return false;
        }

        return Mutate(() =>
        {
            MutableList? l = FindLocked(name);
            if (l is null || l.Shown == shown)
            {
                return false;
            }

            l.Shown = shown;
            return true;
        });
    }

    /// <summary>Sets a list's colour (<c>#RRGGBB</c>), or clears it with null.</summary>
    public bool SetListColor(string name, string? color)
    {
        if (!ColorValid(color) || !NameUsable(name))
        {
            return false;
        }

        return Mutate(() =>
        {
            MutableList? l = FindLocked(name);
            if (l is null || string.Equals(l.Color, color, StringComparison.Ordinal))
            {
                return false;
            }

            l.Color = color;
            return true;
        });
    }

    /// <summary>
    /// Replaces <paramref name="existing"/> (found by list, name and frequency within 1 Hz) with
    /// <paramref name="updated"/>, keeping its position. When <paramref name="updated"/> names another list it moves to
    /// the end of that list (created when missing). Refused when it would duplicate another bookmark in the target list.
    /// </summary>
    public bool Update(Bookmark existing, Bookmark updated)
    {
        ArgumentNullException.ThrowIfNull(existing);
        ArgumentNullException.ThrowIfNull(updated);
        if (!Valid(updated.FrequencyHz))
        {
            return false;
        }

        return Mutate(() =>
        {
            MutableList? from = FindLocked(existing.List);
            int i = from?.Items.FindIndex(x => Same(x, existing)) ?? -1;
            if (from is null || i < 0)
            {
                return false;
            }

            string targetName = ListName(updated.List);
            MutableList? to = FindLocked(targetName);
            if (to is null && lists.Count >= MaxLists)
            {
                return false;
            }

            Bookmark clean = CleanBookmark(updated, to?.Name ?? targetName);
            if (to == from && clean == from.Items[i])
            {
                return false;
            }

            if (to is not null && to.Items.HasDuplicate(clean, to == from ? from.Items[i] : null))
            {
                return false;
            }

            if (to == from)
            {
                from.Items[i] = clean;
                return true;
            }

            if (to is null)
            {
                to = new MutableList(targetName, true);
                lists.Add(to);
            }

            from.Items.RemoveAt(i);
            to.Items.Add(clean);
            return true;
        });
    }

    /// <summary>
    /// Adds a whole list (a starter list, the FM finder's result). With <paramref name="replaceExisting"/> false it merges
    /// like <see cref="MergeImported"/>; with true an existing list of that name keeps its position but takes the new
    /// list's bookmarks, shown flag and colour. Returns how many bookmarks were added.
    /// </summary>
    public int AddList(BookmarkList list, bool replaceExisting)
    {
        ArgumentNullException.ThrowIfNull(list);
        Bookmark[] items = (list.Bookmarks ?? []).Where(b => b is not null).ToArray();
        string? color = ColorValid(list.Color) ? list.Color : null;
        int added = 0;
        Mutate(() =>
        {
            added = 0; // a change replayed after a failed load counts again from zero
            string name = ListName(list.Name);
            MutableList? l = FindLocked(name);
            bool changed = false;
            if (l is null)
            {
                if (lists.Count >= MaxLists)
                {
                    return false;
                }

                l = new MutableList(name, list.Shown) { Color = color };
                lists.Add(l);
                changed = true;
            }
            else if (replaceExisting)
            {
                changed = l.Items.Count > 0 || l.Shown != list.Shown || !string.Equals(l.Color, color, StringComparison.Ordinal);
                l.Items.Clear();
                l.Shown = list.Shown;
                l.Color = color;
            }

            foreach (Bookmark b in items)
            {
                if (AddLocked(l.Name, b))
                {
                    added++;
                    changed = true;
                }
            }

            return changed;
        });
        return added;
    }

    /// <summary>
    /// Merges imported lists: a list with an existing name is merged into it, and a bookmark with the same name and a
    /// frequency within 1 Hz of an existing one is dropped.
    /// Returns how many bookmarks were added.
    /// </summary>
    public int MergeImported(IEnumerable<BookmarkList> imported)
    {
        ArgumentNullException.ThrowIfNull(imported);
        BookmarkList[] snapshot = imported.ToArray();
        int added = 0;
        Mutate(() =>
        {
            added = 0; // a change replayed after a failed load counts again from zero
            bool changed = false;
            foreach (BookmarkList il in snapshot)
            {
                if (il is null)
                {
                    continue;
                }

                string name = ListName(il.Name);
                if (lists.Find(x => SameName(x.Name, name)) is null && lists.Count < MaxLists)
                {
                    lists.Add(new MutableList(name, il.Shown) { Color = ColorValid(il.Color) ? il.Color : null });
                    changed = true;
                }

                foreach (Bookmark b in il.Bookmarks ?? [])
                {
                    if (b is not null && AddLocked(name, b))
                    {
                        added++;
                        changed = true;
                    }
                }
            }

            return changed;
        });
        return added;
    }

    /// <summary>Waits for queued writes, then writes any change that is not yet on disk. Call on shutdown.</summary>
    public void Flush()
    {
        bool idle = true;
        try
        {
            idle = writeChain.Wait(TimeSpan.FromSeconds(10));
        }
        catch (Exception e) when (e is AggregateException or ObjectDisposedException)
        {
            // Earlier failures were already reported by the write itself.
        }

        string? json;
        bool refused = false;
        lock (gate)
        {
            if (!dirty)
            {
                return;
            }

            json = PrepareWriteLocked(out refused);
            if (json is not null && !idle)
            {
                // An earlier write is still running: queue behind it so it cannot land after this one.
                EnqueueLocked(json);
                return;
            }
        }

        if (refused || json is null)
        {
            ReportFailed();
            return;
        }

        if (Write(json))
        {
            Interlocked.Exchange(ref failing, 0);
        }
        else
        {
            lock (gate)
            {
                dirty = true;
            }

            ReportFailed();
        }
    }

    private static string ListName(string? name)
    {
        string n = Clip(Clean(name ?? "").Trim(), MaxNameLength);
        return n.Length == 0 ? DefaultList : n;
    }

    /// <summary>A list name an operation can name explicitly (an empty one would silently mean "General").</summary>
    private static bool NameUsable(string? name) => !string.IsNullOrWhiteSpace(name);

    private static bool ColorValid(string? color) =>
        color is null || (color.Length == 7 && color[0] == '#' && !color.AsSpan(1).ContainsAnyExcept(HexDigits));

    private static BookmarkList Snapshot(MutableList l) => new(l.Name, l.Shown, l.Items.ToArray(), l.Color);

    private static Bookmark CleanBookmark(Bookmark b, string list)
    {
        string? notes = b.Notes is null ? null : Clip(Clean(b.Notes).Trim(), MaxNotesLength);
        return new(Clip(Clean(b.Name ?? ""), MaxNameLength), b.FrequencyHz, b.BandwidthHz is { } bw && Valid(bw) ? bw : null,
            string.IsNullOrWhiteSpace(b.Mode) ? null : Clip(Clean(b.Mode), MaxNameLength), list,
            string.IsNullOrEmpty(notes) ? null : notes);
    }

    /// <summary>Replaces unpaired surrogates (which cannot be written as UTF-8) with U+FFFD.</summary>
    private static string Clean(string s)
    {
        StringBuilder? sb = null;
        for (int i = 0; i < s.Length; i++)
        {
            char c = s[i];
            bool bad = char.IsHighSurrogate(c) ? !(i + 1 < s.Length && char.IsLowSurrogate(s[i + 1])) : char.IsLowSurrogate(c) && !(i > 0 && char.IsHighSurrogate(s[i - 1]));
            if (bad && sb is null)
            {
                sb = new StringBuilder(s, 0, i, s.Length);
            }

            if (sb is not null)
            {
                sb.Append(bad ? '�' : c);
            }
        }

        return sb?.ToString() ?? s;
    }

    private static string Clip(string s, int max)
    {
        if (s.Length <= max)
        {
            return s;
        }

        return char.IsHighSurrogate(s[max - 1]) ? s[..(max - 1)] : s[..max];
    }

    private static bool SameName(string a, string b) => string.Equals(a, b, StringComparison.OrdinalIgnoreCase);

    private static bool Same(Bookmark a, Bookmark b) =>
        SameName(a.Name, b.Name) && Math.Abs(a.FrequencyHz - b.FrequencyHz) <= 1;

    private static bool Valid(double v) => double.IsFinite(v) && v > 0;

    /// <summary>
    /// Applies <paramref name="op"/> under the lock, then saves and raises <see cref="Changed"/> when it changed something.
    /// Returns whether it changed something.
    /// </summary>
    private bool Mutate(Func<bool> op)
    {
        bool changed;
        string? json = null;
        bool refused = false;
        lock (gate)
        {
            changed = op();
            if (changed)
            {
                if (loadFailed)
                {
                    if (pending.Count >= MaxPending)
                    {
                        pending.RemoveAt(0); // keep the newest changes
                    }

                    pending.Add(op);
                }

                dirty = true;
                json = PrepareWriteLocked(out refused);
                if (json is not null)
                {
                    EnqueueLocked(json);
                }
            }
        }

        if (refused || (changed && json is null))
        {
            ReportFailed();
        }

        if (changed)
        {
            RaiseChanged();
        }

        return changed;
    }

    /// <summary>
    /// Serialises the current lists for a write (after retrying a failed load). Null when nothing may be written:
    /// <paramref name="refused"/> is true when the file still cannot be read.
    /// </summary>
    private string? PrepareWriteLocked(out bool refused)
    {
        refused = false;
        if (loadFailed && !RecoverLocked())
        {
            refused = true;
            return null;
        }

        string? json = SerializeLocked();
        if (json is not null)
        {
            dirty = false;
        }

        return json;
    }

    private void EnqueueLocked(string json) =>
        writeChain = writeChain.ContinueWith(
            _ =>
            {
                if (Write(json))
                {
                    Interlocked.Exchange(ref failing, 0);
                    return;
                }

                lock (gate)
                {
                    dirty = true;
                }

                ReportFailed();
            },
            CancellationToken.None,
            TaskContinuationOptions.None,
            TaskScheduler.Default);

    private void ReportFailed()
    {
        if (Interlocked.Exchange(ref failing, 1) == 0)
        {
            try
            {
                SaveFailed?.Invoke("ZeeSDR could not save your bookmarks. It will try again after your next change.");
            }
            catch (Exception e)
            {
                log($"SaveFailed handler threw: {e.Message}");
            }
        }
    }

    private void RaiseChanged()
    {
        Delegate[] handlers = Changed?.GetInvocationList() ?? [];
        foreach (Delegate h in handlers)
        {
            try
            {
                ((Action)h)();
            }
            catch (Exception e)
            {
                log($"A bookmarks Changed handler threw: {e.Message}");
            }
        }
    }

    /// <summary>Retries a failed load, then re-applies the changes made since. False when the file is still unreadable.</summary>
    private bool RecoverLocked()
    {
        if (!ReloadLocked())
        {
            return false;
        }

        foreach (Func<bool> op in pending)
        {
            try
            {
                op();
            }
            catch (Exception e)
            {
                log($"A pending bookmark change failed to apply: {e.Message}");
            }
        }

        pending.Clear();
        loadFailed = false;
        return true;
    }

    private MutableList? FindLocked(string? name)
    {
        string n = ListName(name);
        return lists.Find(x => SameName(x.Name, n));
    }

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

        Bookmark clean = CleanBookmark(b, l.Name);
        if (l.Items.HasDuplicate(clean, null))
        {
            return false;
        }

        l.Items.Add(clean);
        return true;
    }

    /// <summary>
    /// Replaces the lists with the file's contents. False means the file could not be read (or set aside): leave it alone.
    /// A damaged file is renamed aside and the lists are empty.
    /// </summary>
    private bool ReloadLocked()
    {
        MutableList[] saved = lists.ToArray();
        if (ReloadCore())
        {
            return true;
        }

        lists.Clear(); // a failed reload leaves the lists as they were
        lists.AddRange(saved);
        return false;
    }

    private bool ReloadCore()
    {
        string? text;
        try
        {
            text = AtomicFile.ReadAllTextBounded(paths.BookmarksJson);
        }
        catch (InvalidDataException e)
        {
            return Corrupt(e);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            log($"bookmarks.json could not be read ({e.Message}); the file is left alone.");
            lists.Clear();
            return false;
        }

        lists.Clear();
        if (text is null)
        {
            return true;
        }

        try
        {
            if (ParseInto(text))
            {
                Volatile.Write(ref backupPending, 1);
            }

            return true;
        }
        catch (Exception e)
        {
            return Corrupt(e);
        }
    }

    private bool Corrupt(Exception e)
    {
        log($"bookmarks.json is damaged ({e.Message}); starting with no bookmarks.");
        lists.Clear();
        return CorruptFile.MoveAside(paths.BookmarksJson, time, log) is not null;
    }

    /// <summary>Parses the file into <see cref="lists"/>. True when some entries were unusable (a backup copy is kept before the first save).</summary>
    private bool ParseInto(string text)
    {
        using JsonDocument doc = JsonDocument.Parse(text, new JsonDocumentOptions { MaxDepth = SchemaParser.MaxDepth });
        if (doc.RootElement.ValueKind != JsonValueKind.Object)
        {
            throw new JsonException("The top level is not an object.");
        }

        if (!doc.RootElement.TryGetProperty("lists", out JsonElement arr) || arr.ValueKind != JsonValueKind.Array)
        {
            // A file with content but no usable "lists" (a newer layout, a hand edit) is lossy, not empty: the first save
            // replaces it, so a backup copy is kept first.
            return doc.RootElement.EnumerateObject().Any();
        }

        // A newer layout may carry fields this version drops on save: keep a copy first.
        // A version this build can't read as a number ("3.0", a string) is treated as newer too.
        bool newer = doc.RootElement.TryGetProperty("version", out JsonElement ver)
            && (ver.ValueKind != JsonValueKind.Number || !ver.TryGetInt32(out int v) || v > FileVersion);
        int skipped = 0;
        foreach (JsonElement le in arr.EnumerateArray())
        {
            if (le.ValueKind != JsonValueKind.Object || lists.Count >= MaxLists)
            {
                skipped++;
                continue;
            }

            try
            {
                string name = ListName(le.TryGetProperty("name", out JsonElement n) && n.ValueKind == JsonValueKind.String ? n.GetString() : null);
                bool shown = !(le.TryGetProperty("shown", out JsonElement s) && s.ValueKind == JsonValueKind.False);
                string? color = le.TryGetProperty("color", out JsonElement c) && c.ValueKind == JsonValueKind.String && ColorValid(c.GetString()) ? c.GetString() : null;
                MutableList l = lists.Find(x => SameName(x.Name, name)) ?? new MutableList(name, shown) { Color = color };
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
            catch (Exception e) when (e is InvalidOperationException or ArgumentException or FormatException)
            {
                skipped++;
            }
        }

        if (skipped > 0)
        {
            log($"bookmarks.json: skipped {skipped} unusable entries.");
        }

        return skipped > 0 || newer;
    }

    private static bool TryReadBookmark(JsonElement e, string list, [NotNullWhen(true)] out Bookmark? b)
    {
        b = null;
        try
        {
            if (e.ValueKind != JsonValueKind.Object
                || !e.TryGetProperty("name", out JsonElement n) || n.ValueKind != JsonValueKind.String
                || !e.TryGetProperty("frequency", out JsonElement f) || f.ValueKind != JsonValueKind.Number
                || !f.TryGetDouble(out double freq) || !Valid(freq))
            {
                return false;
            }

            double? bw = e.TryGetProperty("bandwidth", out JsonElement w) && w.ValueKind == JsonValueKind.Number && w.TryGetDouble(out double bwv) && Valid(bwv) ? bwv : null;
            string? mode = e.TryGetProperty("mode", out JsonElement m) && m.ValueKind == JsonValueKind.String ? m.GetString() : null;
            string? notes = e.TryGetProperty("notes", out JsonElement t) && t.ValueKind == JsonValueKind.String ? t.GetString() : null;
            b = new Bookmark(n.GetString() ?? "", freq, bw, mode, list, notes);
            return true;
        }
        catch (Exception ex) when (ex is InvalidOperationException or ArgumentException or FormatException)
        {
            return false; // for example a name with an unpaired surrogate escape
        }
    }

    /// <summary>Serialises the lists. Called with the lock held. Null (and logged) on failure.</summary>
    private string? SerializeLocked()
    {
        try
        {
            var buf = new ArrayBufferWriter<byte>();
            using (var w = new Utf8JsonWriter(buf, new JsonWriterOptions { Indented = true }))
            {
                w.WriteStartObject();
                w.WriteNumber("version", FileVersion);
                w.WriteStartArray("lists");
                foreach (MutableList l in lists)
                {
                    w.WriteStartObject();
                    w.WriteString("name", l.Name);
                    w.WriteBoolean("shown", l.Shown);
                    if (l.Color is { } color)
                    {
                        w.WriteString("color", color);
                    }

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

                        if (b.Notes is { } notes)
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
        catch (Exception e)
        {
            log($"bookmarks.json could not be serialised: {e.Message}");
            return null;
        }
    }

    /// <summary>Writes the file (keeping one backup copy first when the load dropped entries). Never throws; false on failure.</summary>
    private bool Write(string json)
    {
        try
        {
            if (Volatile.Read(ref backupPending) == 1 && File.Exists(paths.BookmarksJson))
            {
                if (CorruptFile.CopyAside(paths.BookmarksJson, time, log) is null)
                {
                    return false;
                }

                Volatile.Write(ref backupPending, 0);
            }

            AtomicFile.WriteAllText(paths.BookmarksJson, json);
            return true;
        }
        catch (Exception e)
        {
            log($"bookmarks.json could not be saved: {e.Message}");
            return false;
        }
    }

    private sealed class MutableList(string name, bool shown)
    {
        public string Name { get; set; } = name;

        public bool Shown { get; set; } = shown;

        public string? Color { get; set; }

        public BookmarkItems Items { get; } = new();
    }

    /// <summary>
    /// A list's bookmarks in order, with an index by whole Hz, so the duplicate check (same name, within 1 Hz) looks at
    /// three buckets instead of the whole list (adding n bookmarks was O(n²); review minor 3).
    /// </summary>
    private sealed class BookmarkItems : IEnumerable<Bookmark>
    {
        private readonly List<Bookmark> items = [];
        private readonly Dictionary<long, List<Bookmark>> buckets = [];

        public int Count => items.Count;

        public Bookmark this[int index]
        {
            get => items[index];
            set
            {
                Unindex(items[index]);
                items[index] = value;
                Index(value);
            }
        }

        public void Add(Bookmark b)
        {
            items.Add(b);
            Index(b);
        }

        public void RemoveAt(int index)
        {
            Unindex(items[index]);
            items.RemoveAt(index);
        }

        public void Clear()
        {
            items.Clear();
            buckets.Clear();
        }

        public int FindIndex(Predicate<Bookmark> match) => items.FindIndex(match);

        /// <summary>Whether another bookmark than <paramref name="except"/> (by reference) has b's name and is within 1 Hz.</summary>
        public bool HasDuplicate(Bookmark b, Bookmark? except)
        {
            long key = Key(b.FrequencyHz);
            for (long k = key - 1; k <= key + 1; k++)
            {
                if (buckets.TryGetValue(k, out List<Bookmark>? bucket) && bucket.Any(x => !ReferenceEquals(x, except) && Same(x, b)))
                {
                    return true;
                }
            }

            return false;
        }

        public IEnumerator<Bookmark> GetEnumerator() => items.GetEnumerator();

        System.Collections.IEnumerator System.Collections.IEnumerable.GetEnumerator() => GetEnumerator();

        private static long Key(double hz) => (long)Math.Floor(hz);

        private void Index(Bookmark b)
        {
            long k = Key(b.FrequencyHz);
            if (!buckets.TryGetValue(k, out List<Bookmark>? bucket))
            {
                buckets[k] = bucket = [];
            }

            bucket.Add(b);
        }

        private void Unindex(Bookmark b)
        {
            long k = Key(b.FrequencyHz);
            if (buckets.TryGetValue(k, out List<Bookmark>? bucket))
            {
                int i = bucket.FindIndex(x => ReferenceEquals(x, b));
                if (i >= 0)
                {
                    bucket.RemoveAt(i);
                }

                if (bucket.Count == 0)
                {
                    buckets.Remove(k);
                }
            }
        }
    }
}
