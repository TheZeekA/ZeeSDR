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
/// is untrusted: links (reparse points) are skipped, at most 500 files are looked at, each header is read through
/// <see cref="WavHeader"/> (64 KiB at most). Never throws; problems are logged. Thread pool, never the UI thread.
/// </summary>
public static partial class RecordingsCatalog
{
    private const int MaxStats = 500;

    public static IReadOnlyList<RecordingFile> List(string folder, int max, Action<string> log) =>
        List(folder, max, log, File.GetAttributes);

    /// <summary>As <see cref="List(string, int, Action{string})"/>, with the attribute reader replaceable (tests stand in a link).</summary>
    internal static IReadOnlyList<RecordingFile> List(string folder, int max, Action<string> log, Func<string, FileAttributes> attributes)
    {
        ArgumentNullException.ThrowIfNull(log);
        var stats = new List<(string Path, DateTime When, long Bytes)>();
        try
        {
            if (string.IsNullOrEmpty(folder) || !Directory.Exists(folder))
            {
                return [];
            }

            foreach (string path in Directory.EnumerateFiles(folder, "*.wav", SearchOption.TopDirectoryOnly).Take(MaxStats))
            {
                try
                {
                    if ((attributes(path) & FileAttributes.ReparsePoint) != 0)
                    {
                        continue;
                    }

                    var info = new FileInfo(path);
                    stats.Add((path, info.LastWriteTimeUtc, info.Length));
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException)
                {
                    log($"recordings: skipped {System.IO.Path.GetFileName(path)} ({e.GetType().Name})");
                }
            }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or System.Security.SecurityException)
        {
            log($"recordings: the folder couldn't be read ({e.GetType().Name})");
            return [];
        }

        var list = new List<RecordingFile>();
        foreach ((string path, DateTime when, long bytes) in stats.OrderByDescending(s => s.When).Take(Math.Max(0, max)))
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
