// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using System.Globalization;
using System.Text;
using System.Text.RegularExpressions;

namespace ZeeSDR.Shell.Storage;

/// <summary>
/// A thread-safe, crash-safe log (5a P13): a day's lines go to parts of at most <see cref="MaxBytesPerPart"/>
/// (<c>zeesdr-YYYYMMDD.log</c>, <c>-2</c>, <c>-3</c>, <c>-4</c>, up to <see cref="MaxPartsPerDay"/>). Once the last part
/// is full only WARN and ERROR lines are written, into <see cref="ReserveBytes"/>, then one closing line, so a module that
/// logs in a loop can't fill the disk. The newest 7 days are kept and at most <see cref="MaxTotalBytes"/>, the oldest
/// parts deleted first, never the file in use; only part files are ever deleted (ruling I7). Every line is written and
/// the file closed at once; the unhandled-exception line is also flushed to disk (<c>flushToDisk</c>). It never throws.
/// </summary>
public sealed partial class FileLog
{
    /// <summary>The default part size (8 MiB).</summary>
    public const long DefaultMaxBytesPerPart = 8L << 20;

    /// <summary>The line written once when the day's last part and its reserve are full.</summary>
    public const string LimitReached = "The log reached its size limit for today; later lines are not written.";

    private const int KeepDays = 7;

    private static readonly UTF8Encoding Utf8 = new(false);

    private readonly object gate = new();
    private readonly string dir;
    private readonly TimeProvider time;
    private string? day;     // the day the state below is for
    private int part;        // its current part, 1-based
    private bool closed;     // the closing line was written: nothing more today
    private bool pruned;     // pruned since the day or part last changed

    public FileLog(string dir, TimeProvider time)
    {
        this.dir = dir ?? throw new ArgumentNullException(nameof(dir));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
    }

    /// <summary>The most a part grows to before the next one starts.</summary>
    public long MaxBytesPerPart { get; init; } = DefaultMaxBytesPerPart;

    /// <summary>The most parts a day.</summary>
    public int MaxPartsPerDay { get; init; } = 4;

    /// <summary>The room for WARN and ERROR lines after the day's last part is full (1 MiB).</summary>
    public long ReserveBytes { get; init; } = 1L << 20;

    /// <summary>The most all part files may take together (64 MiB).</summary>
    public long MaxTotalBytes { get; init; } = 64L << 20;

    public void Info(string text) => Write("INFO", text, false);

    public void Warn(string text) => Write("WARN", text, false);

    /// <summary>An ERROR line; <paramref name="flushToDisk"/> (the unhandled-exception line only, ruling I7) waits until it is on disk.</summary>
    public void Error(string text, bool flushToDisk = false) => Write("ERROR", text, flushToDisk);

    [GeneratedRegex(@"^zeesdr-(\d{8})(?:-(\d))?\.log$", RegexOptions.CultureInvariant)]
    private static partial Regex PartName();

    private string PartPath(string d, int p) =>
        Path.Combine(dir, p == 1 ? $"zeesdr-{d}.log" : $"zeesdr-{d}-{p.ToString(CultureInfo.InvariantCulture)}.log");

    private void Write(string level, string? text, bool flush)
    {
        try
        {
            DateTimeOffset now = time.GetLocalNow();
            string oneLine = (text ?? "").ReplaceLineEndings(" | ");
            string today = now.ToString("yyyyMMdd", CultureInfo.InvariantCulture);
            bool important = level != "INFO";
            lock (gate)
            {
                if (day != today)
                {
                    day = today;
                    part = 1;
                    closed = false;
                    pruned = false;
                }

                if (closed)
                {
                    return; // no file I/O at all once today is full
                }

                Directory.CreateDirectory(dir);
                byte[] bytes = Utf8.GetBytes(Line(now, level, oneLine));
                string path = PartPath(today, part);
                long length = File.Exists(path) ? new FileInfo(path).Length : 0;
                while (length + bytes.Length > MaxBytesPerPart && part < MaxPartsPerDay)
                {
                    part++;
                    pruned = false;
                    path = PartPath(today, part);
                    length = File.Exists(path) ? new FileInfo(path).Length : 0;
                }

                if (length + bytes.Length > MaxBytesPerPart)
                {
                    // The last part is full: only WARN and ERROR, into the reserve, then the closing line.
                    if (!important)
                    {
                        return;
                    }

                    if (length + bytes.Length > MaxBytesPerPart + ReserveBytes)
                    {
                        closed = true;
                        bytes = Utf8.GetBytes(Line(now, "WARN", LimitReached));
                    }
                }

                using (var fs = new FileStream(path, FileMode.Append, FileAccess.Write, FileShare.ReadWrite | FileShare.Delete))
                {
                    fs.Write(bytes, 0, bytes.Length);
                    if (flush)
                    {
                        fs.Flush(true);
                    }
                }

                if (!pruned)
                {
                    pruned = true;
                    Prune(path);
                }
            }
        }
        catch (Exception e)
        {
            Debug.WriteLine($"FileLog: {e.Message}");
        }
    }

    private static string Line(DateTimeOffset now, string level, string text) =>
        string.Create(CultureInfo.InvariantCulture, $"{now:yyyy-MM-dd HH:mm:ss.fff} [{level}] {text}{Environment.NewLine}");

    /// <summary>The newest <see cref="KeepDays"/> days and at most <see cref="MaxTotalBytes"/>: the oldest parts go first, never <paramref name="inUse"/>.</summary>
    private void Prune(string inUse)
    {
        var parts = new List<(string Path, string Day, int Part, long Length)>();
        foreach (string f in Directory.GetFiles(dir, "zeesdr-*.log"))
        {
            Match m = PartName().Match(Path.GetFileName(f));
            if (m.Success)
            {
                int p = m.Groups[2].Success ? int.Parse(m.Groups[2].Value, CultureInfo.InvariantCulture) : 1;
                parts.Add((f, m.Groups[1].Value, p, new FileInfo(f).Length));
            }
        }

        // Newest first: by day, then part.
        parts.Sort((a, b) => a.Day != b.Day ? string.CompareOrdinal(b.Day, a.Day) : b.Part.CompareTo(a.Part));
        var days = new HashSet<string>(StringComparer.Ordinal);
        long total = 0;
        foreach ((string path, string d, int _, long length) in parts)
        {
            bool current = string.Equals(path, inUse, StringComparison.OrdinalIgnoreCase);
            days.Add(d);
            total += length;
            if (current || (days.Count <= KeepDays && total <= MaxTotalBytes))
            {
                continue;
            }

            try
            {
                File.Delete(path);
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException)
            {
                Debug.WriteLine($"FileLog: could not delete {path}: {e.Message}");
            }
        }
    }
}
