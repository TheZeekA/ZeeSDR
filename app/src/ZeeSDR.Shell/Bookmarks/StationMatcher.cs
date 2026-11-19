// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.Bookmarks;

/// <summary>Where the station label beside the frequency comes from.</summary>
public enum StationSource
{
    None,
    Rds,
    Bookmark,
}

/// <summary>The bookmark that names the tuned frequency, and how far it is from it.</summary>
public sealed record StationMatch(Bookmark Bookmark, double DistanceHz);

/// <summary>
/// Names the tuned frequency from the user's lists (P3): the nearest bookmark within its tolerance wins; ties go to
/// shown lists before hidden ones, then list order, then bookmark order. A snapshot: rebuild it when the store changes.
/// </summary>
public sealed class StationMatcher
{
    /// <summary>The widest tolerance any bookmark can have (Hz).</summary>
    public const double MaxToleranceHz = 100_000;

    private readonly Entry[] entries;

    public StationMatcher(IReadOnlyList<BookmarkList> lists)
    {
        ArgumentNullException.ThrowIfNull(lists);
        var all = new List<Entry>();
        for (int li = 0; li < lists.Count; li++)
        {
            BookmarkList l = lists[li];
            for (int bi = 0; bi < l.Bookmarks.Count; bi++)
            {
                Bookmark b = l.Bookmarks[bi];
                if (b is not null && double.IsFinite(b.FrequencyHz))
                {
                    all.Add(new Entry(b, l.Shown, li, bi));
                }
            }
        }

        entries = [.. all.OrderBy(e => e.Bookmark.FrequencyHz)];
    }

    /// <summary>The bookmark that names <paramref name="tunedHz"/> in <paramref name="radioMode"/>, or null.</summary>
    public StationMatch? Match(double tunedHz, string? radioMode)
    {
        if (entries.Length == 0 || !double.IsFinite(tunedHz))
        {
            return null;
        }

        int i = LowerBound(tunedHz - MaxToleranceHz);
        Entry? best = null;
        double bestDistance = double.MaxValue;
        for (; i < entries.Length && entries[i].Bookmark.FrequencyHz <= tunedHz + MaxToleranceHz; i++)
        {
            Entry e = entries[i];
            double d = Math.Abs(e.Bookmark.FrequencyHz - tunedHz);
            if (d > Math.Max(ToleranceHz(e.Bookmark, radioMode), 1) || (best is not null && Compare(d, e, bestDistance, best) >= 0))
            {
                continue;
            }

            best = e;
            bestDistance = d;
        }

        return best is null ? null : new StationMatch(best.Bookmark, bestDistance);
    }

    /// <summary>
    /// How far from a bookmark still names it (P3): half its bandwidth when set, capped at 100 kHz; else by its mode, or
    /// the radio's when it has none: WFM 50 kHz, NFM 6.25 kHz, AM 5 kHz, DSB 2.5 kHz, USB/LSB 1.5 kHz, CW 500 Hz, RAW and
    /// unknown 0 (matched within 1 Hz).
    /// </summary>
    public static double ToleranceHz(Bookmark b, string? radioMode)
    {
        ArgumentNullException.ThrowIfNull(b);
        if (b.BandwidthHz is double bw && double.IsFinite(bw) && bw > 0)
        {
            return Math.Min(bw / 2, MaxToleranceHz);
        }

        return (RadioModes.Normalize(b.Mode) ?? RadioModes.Normalize(radioMode)) switch
        {
            "WFM" => 50_000,
            "NFM" => 6_250,
            "AM" => 5_000,
            "DSB" => 2_500,
            "USB" or "LSB" => 1_500,
            "CW" => 500,
            _ => 0,
        };
    }

    /// <summary>Negative when (d, e) beats (bestD, best).</summary>
    private static int Compare(double d, Entry e, double bestD, Entry best)
    {
        int c = d.CompareTo(bestD);
        if (c != 0)
        {
            return c;
        }

        c = best.Shown.CompareTo(e.Shown); // shown (true) first
        if (c != 0)
        {
            return c;
        }

        c = e.List.CompareTo(best.List);
        return c != 0 ? c : e.Index.CompareTo(best.Index);
    }

    private int LowerBound(double hz)
    {
        int lo = 0, hi = entries.Length;
        while (lo < hi)
        {
            int mid = (lo + hi) >>> 1;
            if (entries[mid].Bookmark.FrequencyHz < hz)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }

        return lo;
    }

    private sealed record Entry(Bookmark Bookmark, bool Shown, int List, int Index);
}
