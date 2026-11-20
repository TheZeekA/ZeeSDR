// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text.RegularExpressions;

namespace ZeeSDR.Shell.Recording;

/// <summary>What a recording is: the sound you heard, the raw radio signal (IQ), or a file ZeeSDR can't tell.</summary>
public enum RecordingKind
{
    Audio,
    Baseband,
    Unknown,
}

/// <summary>
/// A recording in the recordings folder: its path and name, kind and frequency (from the name: <c>audio_</c> or
/// <c>baseband_</c>, <c>…_100300000Hz…</c>), when it was last written, its size, how long it plays and its header
/// (null and <see cref="Readable"/> false when the header can't be read).
/// </summary>
public sealed record RecordingFile(string Path, string Name, RecordingKind Kind, double? FrequencyHz, DateTimeOffset When,
    long Bytes, TimeSpan? Length, bool Readable)
{
    public WavInfo? Header { get; init; }
}

/// <summary>
/// The newest recordings of a folder (P8): its top-level <c>*.wav</c> files, newest first by last-write time. The folder
/// is untrusted: links (reparse points) are skipped; one enumeration reads each entry's name, time, size and attributes
/// together (no second stat); the newest <c>max</c> are kept in a bounded heap, so the newest are found whatever the
/// folder's size or name order; the scan stops after <see cref="MaxScanned"/> entries or <see cref="ScanBudget"/>.
/// Each kept header is read through <see cref="WavHeader"/> (64 KiB at most). Never throws; problems are logged.
/// Thread pool, never the UI thread.
/// </summary>
public static partial class RecordingsCatalog
{
    /// <summary>The most directory entries looked at in one listing.</summary>
    public const int MaxScanned = 50_000;

    /// <summary>The longest one listing scans the folder (a slow network or USB drive).</summary>
    public static readonly TimeSpan ScanBudget = TimeSpan.FromSeconds(2);

    public static IReadOnlyList<RecordingFile> List(string folder, int max, Action<string> log) => List(folder, max, log, null);

    /// <summary>As <see cref="List(string, int, Action{string})"/>, with the attribute reader replaceable (tests stand in a link).</summary>
    internal static IReadOnlyList<RecordingFile> List(string folder, int max, Action<string> log, Func<string, FileAttributes>? attributes)
    {
        ArgumentNullException.ThrowIfNull(log);
        max = Math.Max(0, max);
        var newest = new PriorityQueue<(string Path, DateTime When, long Bytes), DateTime>(); // the oldest kept is on top
        try
        {
            if (max == 0 || string.IsNullOrEmpty(folder) || !Directory.Exists(folder))
            {
                return [];
            }

            var options = new EnumerationOptions { RecurseSubdirectories = false, IgnoreInaccessible = true, AttributesToSkip = 0, ReturnSpecialDirectories = false };
            var entries = new System.IO.Enumeration.FileSystemEnumerable<(string Path, DateTime When, long Bytes, FileAttributes Attributes)>(
                folder,
                (ref System.IO.Enumeration.FileSystemEntry e) => (e.ToFullPath(), e.LastWriteTimeUtc.UtcDateTime, e.Length, e.Attributes),
                options)
            {
                ShouldIncludePredicate = (ref System.IO.Enumeration.FileSystemEntry e) =>
                    !e.IsDirectory && e.FileName.EndsWith(".wav", StringComparison.OrdinalIgnoreCase),
            };

            var clock = System.Diagnostics.Stopwatch.StartNew();
            int scanned = 0;
            foreach ((string path, DateTime when, long bytes, FileAttributes attrs) in entries)
            {
                if (++scanned > MaxScanned || clock.Elapsed > ScanBudget)
                {
                    log($"recordings: stopped after {scanned - 1} files ({clock.ElapsedMilliseconds} ms); the list may miss some");
                    break;
                }

                FileAttributes a;
                try
                {
                    a = attributes?.Invoke(path) ?? attrs;
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException)
                {
                    log($"recordings: skipped {System.IO.Path.GetFileName(path)} ({e.GetType().Name})");
                    continue;
                }

                if ((a & FileAttributes.ReparsePoint) != 0)
                {
                    continue;
                }

                if (newest.Count < max)
                {
                    newest.Enqueue((path, when, bytes), when);
                }
                else if (newest.TryPeek(out _, out DateTime oldest) && when > oldest)
                {
                    newest.EnqueueDequeue((path, when, bytes), when);
                }
            }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or System.Security.SecurityException)
        {
            log($"recordings: the folder couldn't be read ({e.GetType().Name})");
            return [];
        }

        var stats = new List<(string Path, DateTime When, long Bytes)>(newest.Count);
        while (newest.TryDequeue(out var s, out _))
        {
            stats.Add(s);
        }

        stats.Reverse(); // newest first
        var list = new List<RecordingFile>();
        foreach ((string path, DateTime when, long bytes) in stats)
        {
            string name = System.IO.Path.GetFileName(path);
            WavInfo? header = ReadHeader(path, log);
            RecordingKind kind = name.StartsWith("audio_", StringComparison.OrdinalIgnoreCase) ? RecordingKind.Audio
                : name.StartsWith("baseband_", StringComparison.OrdinalIgnoreCase) ? RecordingKind.Baseband
                : RecordingKind.Unknown;
            Match m = HzToken().Match(name);
            double? hz = m.Success && double.TryParse(m.Groups[1].Value, NumberStyles.None, CultureInfo.InvariantCulture, out double f) && f > 0 && f <= 1e12
                ? f : null;
            list.Add(new RecordingFile(path, name, kind, hz, new DateTimeOffset(when, TimeSpan.Zero), bytes, header?.Length, header is not null) { Header = header });
        }

        return list;
    }
    private static WavInfo? ReadHeader(string path, Action<string> log)
    {
        try
        {
            using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            return WavHeader.Read(fs);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            log($"recordings: {System.IO.Path.GetFileName(path)} couldn't be read ({e.GetType().Name})");
            return null;
        }
    }

    [GeneratedRegex(@"(?<![0-9])([0-9]{1,13})Hz", RegexOptions.CultureInvariant)]
    private static partial Regex HzToken();
}
