// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text;
using System.Text.Json;
using ZeeSDR.Shell.Storage;

namespace ZeeSDR.Shell.Bookmarks;

/// <summary>The bookmark list file formats ZeeSDR reads and writes.</summary>
public enum BookmarkFileFormat
{
    /// <summary>ZeeSDR's own list format, <c>zeesdr-bookmarks/1</c>.</summary>
    ZeeSdr,

    /// <summary>SDR++'s <c>frequency_manager_config.json</c>.</summary>
    SdrppFrequencyManager,

    /// <summary>A CSV file with a header row.</summary>
    Csv,
}

/// <summary>What an import read: the lists, plain warnings, and how many entries were skipped as unusable.</summary>
public sealed record BookmarkImport(IReadOnlyList<BookmarkList> Lists, IReadOnlyList<string> Warnings, int Skipped);

/// <summary>A bookmark file that can't be read at all. The message is one plain sentence for the user.</summary>
public sealed class BookmarkFileException(string message) : Exception(message);

/// <summary>
/// Reads and writes bookmark list files. Files are untrusted: at most <see cref="MaxFileBytes"/>, JSON depth 32,
/// finite frequencies in (0, 1 THz], at most 256 lists and 16 384 bookmarks, names cleaned by <see cref="NameSanitizer"/>.
/// A bad entry is skipped and counted; a bad file is refused with a <see cref="BookmarkFileException"/>.
/// </summary>
public static class BookmarkFiles
{
    public const long MaxFileBytes = 4L << 20;

    /// <summary>The most lists one import keeps (the store's cap).</summary>
    public const int MaxLists = 256;

    /// <summary>The most bookmarks one import keeps (the store's cap).</summary>
    public const int MaxBookmarks = 16384;

    internal const int MaxDepth = 32;

    internal static readonly JsonDocumentOptions JsonOptions = new() { MaxDepth = MaxDepth };

    private const string Unknown =
        "This file isn't a bookmark list ZeeSDR knows. It reads ZeeSDR lists, SDR++ frequency manager files and CSV files.";

    /// <summary>The format of a file from its name and contents, or null when it is none ZeeSDR reads.</summary>
    public static BookmarkFileFormat? Detect(string fileName, ReadOnlySpan<byte> head)
    {
        string ext = Path.GetExtension(fileName ?? "");
        if (ext.Equals(".csv", StringComparison.OrdinalIgnoreCase))
        {
            return BookmarkFileFormat.Csv;
        }

        if (!ext.Equals(".json", StringComparison.OrdinalIgnoreCase))
        {
            return null;
        }

        try
        {
            var reader = new Utf8JsonReader(head, new JsonReaderOptions { MaxDepth = MaxDepth });
            using JsonDocument doc = JsonDocument.ParseValue(ref reader);
            JsonElement root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object)
            {
                return null;
            }

            if (root.TryGetProperty("schema", out JsonElement s) && s.ValueKind == JsonValueKind.String && s.GetString() == ZeeSdrListFormat.Schema)
            {
                return BookmarkFileFormat.ZeeSdr;
            }

            if (root.TryGetProperty("lists", out JsonElement l) && l.ValueKind == JsonValueKind.Object)
            {
                return BookmarkFileFormat.SdrppFrequencyManager;
            }
        }
        catch (Exception e) when (e is JsonException or InvalidOperationException or ArgumentException)
        {
            return null;
        }

        return null;
    }

    /// <summary>
    /// Reads a list file. <paramref name="fallbackListName"/> names the list for entries the file doesn't put in one.
    /// Throws only <see cref="BookmarkFileException"/>.
    /// </summary>
    public static BookmarkImport Read(string path, string fallbackListName)
    {
        byte[] bytes;
        try
        {
            var info = new FileInfo(path);
            if (!info.Exists)
            {
                throw new BookmarkFileException("ZeeSDR couldn't find that file.");
            }

            if (info.Length > MaxFileBytes)
            {
                throw new BookmarkFileException(TooLarge);
            }

            using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            using var ms = new MemoryStream();
            byte[] buf = new byte[81920];
            int n;
            while ((n = fs.Read(buf, 0, buf.Length)) > 0)
            {
                ms.Write(buf, 0, n);
                if (ms.Length > MaxFileBytes)
                {
                    throw new BookmarkFileException(TooLarge);
                }
            }

            bytes = ms.ToArray();
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException
                                      or System.Security.SecurityException)
        {
            throw new BookmarkFileException("ZeeSDR couldn't read that file. Is it open in another program?");
        }

        bool csv = Path.GetExtension(path).Equals(".csv", StringComparison.OrdinalIgnoreCase);
        if (IsWideText(bytes))
        {
            throw new BookmarkFileException(csv ? "Save the file as UTF-8 CSV and try again." : "Save the file as UTF-8 and try again.");
        }

        int skip = bytes.Length >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF ? 3 : 0;
        BookmarkFileFormat format = Detect(Path.GetFileName(path), bytes.AsSpan(skip)) ?? throw new BookmarkFileException(Unknown);
        string text;
        try
        {
            text = new UTF8Encoding(false, true).GetString(bytes, skip, bytes.Length - skip);
        }
        catch (DecoderFallbackException)
        {
            throw new BookmarkFileException(csv ? "Save the file as UTF-8 CSV and try again." : "Save the file as UTF-8 and try again.");
        }

        return Parse(text, format, fallbackListName);
    }

    /// <summary>Parses list file text in a known format. Throws only <see cref="BookmarkFileException"/>.</summary>
    public static BookmarkImport Parse(string text, BookmarkFileFormat format, string fallbackListName)
    {
        ArgumentNullException.ThrowIfNull(text);
        if (text.Length > MaxFileBytes)
        {
            throw new BookmarkFileException(TooLarge);
        }

        try
        {
            return format switch
            {
                BookmarkFileFormat.Csv => CsvCodec.Parse(text, fallbackListName),
                BookmarkFileFormat.ZeeSdr => ZeeSdrListFormat.Parse(text, fallbackListName).Import,
                BookmarkFileFormat.SdrppFrequencyManager => SdrppFrequencyManagerFormat.Parse(text, fallbackListName),
                _ => throw new BookmarkFileException(Unknown),
            };
        }
        catch (BookmarkFileException)
        {
            throw;
        }
        catch (JsonException)
        {
            throw new BookmarkFileException("This file is damaged or isn't valid JSON, so nothing was imported.");
        }
#pragma warning disable CA1031 // An untrusted file: whatever is wrong with it, the user gets one plain sentence.
        catch (Exception)
#pragma warning restore CA1031
        {
            throw new BookmarkFileException("ZeeSDR couldn't read the bookmarks in this file.");
        }
    }

    /// <summary>Writes lists as file text in <paramref name="format"/> (CSV starts with a BOM character).</summary>
    public static string Write(IReadOnlyList<BookmarkList> lists, BookmarkFileFormat format)
    {
        ArgumentNullException.ThrowIfNull(lists);
        return format switch
        {
            BookmarkFileFormat.Csv => CsvCodec.Write(lists),
            BookmarkFileFormat.ZeeSdr => ZeeSdrListFormat.Write(lists),
            BookmarkFileFormat.SdrppFrequencyManager => SdrppFrequencyManagerFormat.Write(lists),
            _ => throw new ArgumentOutOfRangeException(nameof(format)),
        };
    }

    private static string TooLarge =>
        string.Create(CultureInfo.InvariantCulture, $"This file is too large to be a bookmark list (more than {MaxFileBytes >> 20} MB).");

    /// <summary>UTF-16 or UTF-32 text: a BOM, or NUL bytes in the first kilobyte.</summary>
    private static bool IsWideText(byte[] b)
    {
        if (b.Length >= 2 && ((b[0] == 0xFF && b[1] == 0xFE) || (b[0] == 0xFE && b[1] == 0xFF)))
        {
            return true;
        }

        if (b.Length >= 4 && b[0] == 0 && b[1] == 0 && b[2] == 0xFE && b[3] == 0xFF)
        {
            return true;
        }

        return b.AsSpan(0, Math.Min(b.Length, 1024)).Contains((byte)0);
    }
}

/// <summary>
/// Collects parsed entries under the import limits: merges lists with the same name (case-insensitive), cleans names,
/// normalises modes, counts skipped entries and the reasons for warnings.
/// </summary>
internal sealed class ListBuilder(string fallbackListName, int maxBookmarks = BookmarkFiles.MaxBookmarks)
{
    private readonly List<Entry> lists = [];
    private int total;

    public int Skipped { get; set; }

    public int BadModes { get; private set; }

    public int BadLists { get; set; }

    public bool Capped { get; private set; }

    public bool ListsCapped { get; private set; }

    public int MaxBookmarks => maxBookmarks;

    public bool Full => total >= maxBookmarks;

    /// <summary>Records that entries past the cap were left unread.</summary>
    public void MarkCapped() => Capped = true;

    /// <summary>Opens (or finds) a list; returns its name, or null when the list cap was reached.</summary>
    public string? OpenList(string? rawName, bool shown, string? color)
    {
        string name = NameSanitizer.Clean(rawName);
        if (name.Length == 0)
        {
            name = Fallback;
        }

        Entry? e = lists.Find(x => string.Equals(x.Name, name, StringComparison.OrdinalIgnoreCase));
        if (e is not null)
        {
            return e.Name;
        }

        if (lists.Count >= BookmarkFiles.MaxLists)
        {
            ListsCapped = true;
            return null;
        }

        lists.Add(new Entry(name, shown, ColorOk(color) ? color!.ToUpperInvariant() : null));
        return name;
    }

    /// <summary>Adds an entry; false (and counted) when it has no usable frequency, false when over the cap.</summary>
    public bool Add(string? list, string? rawName, double hz, double? bandwidth, string? rawMode, string? rawNotes, int index)
    {
        if (!double.IsFinite(hz) || hz <= 0 || hz > 1e12)
        {
            Skipped++;
            return false;
        }

        if (total >= maxBookmarks)
        {
            Capped = true;
            return false;
        }

        string? listName = list ?? OpenList(null, true, null);
        Entry? e = listName is null ? null : lists.Find(x => x.Name == listName);
        if (e is null)
        {
            return false;
        }

        string? mode = RadioModes.Normalize(rawMode);
        if (mode is null && !string.IsNullOrWhiteSpace(rawMode))
        {
            BadModes++;
        }

        string name = NameSanitizer.Clean(rawName);
        if (name.Length == 0)
        {
            name = string.Create(CultureInfo.InvariantCulture, $"Bookmark {index}");
        }

        string notes = NameSanitizer.Clean(rawNotes, NameSanitizer.MaxNotesLength);
        double? bw = bandwidth is double w && double.IsFinite(w) && w > 0 && w <= 1e12 ? w : null;
        e.Items.Add(new Waterfall.Bookmark(name, hz, bw, mode, e.Name, notes.Length == 0 ? null : notes));
        total++;
        return true;
    }

    /// <summary>The lists and the warnings: unknown modes, the bookmark and list caps.</summary>
    public BookmarkImport Build()
    {
        var warnings = new List<string>();
        if (BadModes > 0)
        {
            warnings.Add(string.Create(CultureInfo.InvariantCulture,
                $"{BadModes} bookmark(s) had a mode ZeeSDR doesn't know; they keep the radio's mode."));
        }

        if (Capped)
        {
            warnings.Add(string.Create(CultureInfo.InvariantCulture,
                $"This file has more than {maxBookmarks} bookmarks; only the first {maxBookmarks} were read."));
        }

        if (ListsCapped)
        {
            warnings.Add(string.Create(CultureInfo.InvariantCulture,
                $"This file has more than {BookmarkFiles.MaxLists} lists; the rest were skipped."));
        }

        return new BookmarkImport(lists.Select(e => new BookmarkList(e.Name, e.Shown, e.Items.ToArray(), e.Color)).ToArray(), warnings, Skipped);
    }

    internal static bool ColorOk(string? c) =>
        c is { Length: 7 } && c[0] == '#' && c.AsSpan(1).IndexOfAnyExcept(HexDigits) < 0;

    private static readonly System.Buffers.SearchValues<char> HexDigits = System.Buffers.SearchValues.Create("0123456789abcdefABCDEF");

    private string Fallback
    {
        get
        {
            string f = NameSanitizer.Clean(fallbackListName);
            return f.Length == 0 ? "Imported" : f;
        }
    }

    private sealed record Entry(string Name, bool Shown, string? Color)
    {
        public List<Waterfall.Bookmark> Items { get; } = [];
    }
}
