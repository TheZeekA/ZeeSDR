// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Text;

/// <summary>A long path shortened for a box too narrow for it: the middle is replaced by "…".</summary>
public static class PathText
{
    private const string Ellipsis = "…";

    /// <summary>
    /// <paramref name="path"/> at most <paramref name="length"/> characters long: its start, "…", and its end (about two
    /// thirds of what is kept, so the file name stays readable). A path that fits is returned as it is.
    /// </summary>
    public static string TrimMiddle(string? path, int length)
    {
        path ??= "";
        if (path.Length <= length)
        {
            return path;
        }

        if (length <= 1)
        {
            return Ellipsis;
        }

        int tail = Math.Max(1, (length * 2) / 3);
        int head = Math.Max(0, length - tail - 1);
        return path[..head] + Ellipsis + path[^tail..];
    }

    /// <summary>
    /// The longest middle-trimmed form of <paramref name="path"/> (<see cref="TrimMiddle"/>) whose width, as
    /// <paramref name="measure"/> gives it, is at most <paramref name="available"/>: the whole path when it fits, so the
    /// box never also clips it.
    /// </summary>
    public static string Fit(string? path, double available, Func<string, double> measure)
    {
        ArgumentNullException.ThrowIfNull(measure);
        path ??= "";
        if (path.Length == 0 || measure(path) <= available)
        {
            return path;
        }

        // The width grows with the length kept, so the longest that fits is found by bisection.
        int lo = 1, hi = path.Length - 1;
        string best = TrimMiddle(path, 1);
        while (lo <= hi)
        {
            int mid = lo + ((hi - lo) / 2);
            string candidate = TrimMiddle(path, mid);
            if (measure(candidate) <= available)
            {
                best = candidate;
                lo = mid + 1;
            }
            else
            {
                hi = mid - 1;
            }
        }

        return best;
    }
}
