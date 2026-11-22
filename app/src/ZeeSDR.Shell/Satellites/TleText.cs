// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text;

namespace ZeeSDR.Shell.Satellites;

/// <summary>One satellite's orbit record (a TLE: a short text description of an orbit), already checked.</summary>
public sealed record TleRecord(string Name, string Line1, string Line2, int Norad, DateTime EpochUtc);

/// <summary>
/// Reads and writes TLE text. The text is untrusted (a download or a file): its size, line count, line length, character set,
/// checksums and numeric ranges are checked, and a bad record is dropped and counted, never thrown.
/// </summary>
public static class TleText
{
    /// <summary>The most characters read (the engine's own limit is the same).</summary>
    public const int MaxChars = 256 * 1024;

    /// <summary>The most lines looked at.</summary>
    public const int MaxLines = 6000;

    /// <summary>An orbit epoch further ahead than this is not believable (a bad clock or bad data).</summary>
    public const double MaxFutureDays = 2;

    private const int LineLength = 69;
    private const int MaxName = 24;

    /// <summary>
    /// Parses TLE text (a name line, then lines 1 and 2; <c>#</c> lines are comments). <paramref name="rejected"/> counts the bad records.
    /// With <paramref name="now"/> set, a record whose epoch is more than <see cref="MaxFutureDays"/> days ahead of it is rejected too.
    /// </summary>
    public static List<TleRecord> Parse(string? text, out int rejected, DateTimeOffset? now = null)
    {
        rejected = 0;
        var result = new List<TleRecord>();
        if (string.IsNullOrEmpty(text))
        {
            return result;
        }

        if (text.Length > MaxChars)
        {
            rejected = 1;
            return result;
        }

        string[] lines = text.Split('\n');
        string? name = null;
        for (int i = 0; i < lines.Length && i < MaxLines; i++)
        {
            string line = lines[i].TrimEnd('\r');
            if (line.Length == 0 || line[0] == '#')
            {
                continue;
            }

            if (line.StartsWith("1 ", StringComparison.Ordinal))
            {
                string l1 = line;
                string l2 = i + 1 < lines.Length ? lines[i + 1].TrimEnd('\r') : "";
                i++;
                TleRecord? rec = Make(name, l1, l2, now);
                if (rec is null)
                {
                    rejected++;
                }
                else
                {
                    result.Add(rec);
                }

                name = null;
            }
            else
            {
                if (name is not null)
                {
                    rejected++; // a name line with no record after it
                }

                name = line;
            }
        }

        return result;
    }

    /// <summary>Writes records as three-line TLEs, after a <c># snapshot yyyy-MM-dd source celestrak.org</c> line.</summary>
    public static string Format(IEnumerable<TleRecord> records, DateTime snapshotDateUtc)
    {
        var sb = new StringBuilder();
        sb.Append("# snapshot ").Append(snapshotDateUtc.ToString("yyyy-MM-dd", CultureInfo.InvariantCulture)).Append(" source celestrak.org\n");
        foreach (TleRecord r in records)
        {
            sb.Append(r.Name).Append('\n').Append(r.Line1).Append('\n').Append(r.Line2).Append('\n');
        }

        return sb.ToString();
    }

    /// <summary>The records as text without the header (what the engine's <c>load</c> takes).</summary>
    public static string Body(IEnumerable<TleRecord> records)
    {
        var sb = new StringBuilder();
        foreach (TleRecord r in records)
        {
            sb.Append(r.Name).Append('\n').Append(r.Line1).Append('\n').Append(r.Line2).Append('\n');
        }

        return sb.ToString();
    }

    /// <summary>The date in a <c># snapshot yyyy-MM-dd</c> comment line, or null.</summary>
    public static DateTime? SnapshotDate(string? text)
    {
        if (string.IsNullOrEmpty(text))
        {
            return null;
        }

        int end = text.IndexOf('\n', StringComparison.Ordinal);
        string first = (end < 0 ? text : text[..end]).TrimEnd('\r');
        const string Prefix = "# snapshot ";
        if (!first.StartsWith(Prefix, StringComparison.Ordinal) || first.Length < Prefix.Length + 10)
        {
            return null;
        }

        return DateTime.TryParseExact(first.AsSpan(Prefix.Length, 10), "yyyy-MM-dd", CultureInfo.InvariantCulture, DateTimeStyles.AssumeUniversal | DateTimeStyles.AdjustToUniversal,
            out DateTime d) ? d : null;
    }

    private static TleRecord? Make(string? name, string l1, string l2, DateTimeOffset? now)
    {
        if (!Valid(l1, '1') || !Valid(l2, '2'))
        {
            return null;
        }

        string cat1 = l1.Substring(2, 5);
        if (cat1 != l2.Substring(2, 5) || !int.TryParse(cat1, NumberStyles.None, CultureInfo.InvariantCulture, out int norad) || norad <= 0)
        {
            return null;
        }

        if (!double.TryParse(l1.AsSpan(20, 12), NumberStyles.AllowDecimalPoint, CultureInfo.InvariantCulture, out double day)
            || !int.TryParse(l1.AsSpan(18, 2), NumberStyles.None, CultureInfo.InvariantCulture, out int yy) || day < 1 || day >= 367)
        {
            return null;
        }

        // Line 2 numbers must be numbers in sane ranges: inclination, node, eccentricity digits, perigee, anomaly, mean motion.
        if (!Num(l2, 8, 16, 0, 180) || !Num(l2, 17, 25, 0, 360) || !Num(l2, 34, 42, 0, 360) || !Num(l2, 43, 51, 0, 360) || !Num(l2, 52, 63, 0.0001, 20)
            || !l2.AsSpan(26, 7).ToString().All(char.IsAsciiDigit))
        {
            return null;
        }

        string clean = (name ?? "").Trim();
        if (clean.Length > MaxName || clean.Any(c => c < ' ' || c > '~'))
        {
            return null;
        }

        if (clean.Length == 0)
        {
            clean = "SAT " + norad.ToString(CultureInfo.InvariantCulture);
        }

        int year = yy < 57 ? 2000 + yy : 1900 + yy;
        DateTime epoch = new DateTime(year, 1, 1, 0, 0, 0, DateTimeKind.Utc).AddDays(day - 1);
        if (now is { } clock && (epoch - clock.UtcDateTime).TotalDays > MaxFutureDays)
        {
            return null;
        }

        return new TleRecord(clean, l1, l2, norad, epoch);
    }

    private static bool Num(string line, int from, int to, double min, double max) =>
        double.TryParse(line.AsSpan(from, to - from), NumberStyles.AllowLeadingWhite | NumberStyles.AllowDecimalPoint, CultureInfo.InvariantCulture, out double v)
        && v >= min && v <= max;

    private static bool Valid(string line, char number)
    {
        if (line.Length != LineLength || line[0] != number || line[1] != ' ')
        {
            return false;
        }

        int sum = 0;
        for (int i = 0; i < LineLength; i++)
        {
            char c = line[i];
            bool ok = char.IsAsciiLetterOrDigit(c) || c is ' ' or '.' or '+' or '-';
            if (!ok)
            {
                return false;
            }

            if (i < LineLength - 1)
            {
                if (char.IsAsciiDigit(c))
                {
                    sum += c - '0';
                }
                else if (c == '-')
                {
                    sum++;
                }
            }
        }

        return char.IsAsciiDigit(line[LineLength - 1]) && sum % 10 == line[LineLength - 1] - '0';
    }
}
