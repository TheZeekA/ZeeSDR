// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Storage;

namespace ZeeSDR.Shell.Satellites;

/// <summary>
/// The orbit data in use: the bundled snapshot, with the user's cache file taking over for each satellite whose cached record is
/// newer (by orbit epoch, never by file time). A corrupt, oversize or missing cache changes nothing. Pure file reads; no network.
/// </summary>
public sealed record TleData(IReadOnlyList<TleRecord> Records, DateTime? SnapshotDateUtc, DateTime? NewestEpochUtc, bool CacheUsed)
{
    public static TleData Empty { get; } = new([], null, null, false);

    /// <summary>The records as the engine's <c>load</c> takes them.</summary>
    public string Text => TleText.Body(Records);
}

/// <summary>Loads <see cref="TleData"/>.</summary>
public static class TleSnapshot
{
    /// <summary>The cache file's name inside <c>%APPDATA%\ZeeSDR\satellites</c>.</summary>
    public const string CacheFileName = "tle-cache.txt";

    /// <summary>Reads the bundled file, then the cache, and keeps the newest record of each satellite. Never throws.</summary>
    public static TleData Load(string bundledPath, string cachePath, Action<string> log, TimeProvider? time = null)
    {
        ArgumentNullException.ThrowIfNull(log);
        (List<TleRecord> bundled, DateTime? bundledDate) = Read(bundledPath, log, "bundled", null); // the shipped file is trusted: a wrong PC clock must not hide it
        (List<TleRecord> cached, DateTime? cacheDate) = Read(cachePath, log, "cached", time);
        var best = new Dictionary<int, (TleRecord Rec, bool FromCache)>();
        foreach (TleRecord r in bundled)
        {
            if (!best.TryGetValue(r.Norad, out var cur) || r.EpochUtc > cur.Rec.EpochUtc)
            {
                best[r.Norad] = (r, false);
            }
        }

        foreach (TleRecord r in cached)
        {
            if (!best.TryGetValue(r.Norad, out var cur) || r.EpochUtc > cur.Rec.EpochUtc)
            {
                best[r.Norad] = (r, true);
            }
        }

        List<TleRecord> records = best.Values.Select(v => v.Rec).OrderBy(r => r.Norad).ToList();
        bool cacheUsed = best.Values.Any(v => v.FromCache);
        DateTime? date = cacheUsed ? (cacheDate ?? bundledDate) : bundledDate;
        if (cacheUsed && bundledDate is { } b && cacheDate is { } c)
        {
            date = c > b ? c : b;
        }

        DateTime? newest = records.Count == 0 ? null : records.Max(r => r.EpochUtc);
        return new TleData(records, date, newest, cacheUsed);
    }

    private static (List<TleRecord> Records, DateTime? Date) Read(string path, Action<string> log, string what, TimeProvider? time)
    {
        try
        {
            string? text = AtomicFile.ReadAllTextBounded(path, TleText.MaxChars);
            if (text is null)
            {
                return ([], null);
            }

            List<TleRecord> recs = TleText.Parse(text, out int rejected, time?.GetUtcNow());
            if (recs.Count == 0)
            {
                log($"The {what} satellite data has no usable records.");
                return ([], null);
            }

            if (rejected > 0)
            {
                log($"The {what} satellite data had {rejected} unusable records.");
            }

            return (recs, TleText.SnapshotDate(text));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException)
        {
            log($"The {what} satellite data could not be read: {e.Message}");
            return ([], null);
        }
    }
}
