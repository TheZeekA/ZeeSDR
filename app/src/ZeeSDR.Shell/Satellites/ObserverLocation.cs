// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using ZeeSDR.Shell.Help;

namespace ZeeSDR.Shell.Satellites;

/// <summary>Why a typed latitude or longitude was refused.</summary>
public enum LocationProblem
{
    None,
    NotANumber,
    LatitudeRange,
    LongitudeRange,
}

/// <summary>
/// Where the user is, for pass prediction (plan D8): decimal degrees rounded to 2 decimals (about 1 km). It is stored only in
/// <c>shell.json</c>, never logged, never sent anywhere and never put in a notification. There is no Windows location service.
/// </summary>
public readonly record struct ObserverLocation(double Lat, double Lon)
{
    /// <summary>Always hides the numbers, so a log line or a notification that formats this value cannot leak them.</summary>
    public override string ToString() => "(location hidden)";

    /// <summary>Rounds to 2 decimals, away from zero, and never returns negative zero.</summary>
    public static double Round(double degrees)
    {
        double r = Math.Round(degrees, 2, MidpointRounding.AwayFromZero);
        return r == 0 ? 0 : r;
    }

    public static bool TryParseLatitude(string? text, out double degrees, out LocationProblem problem) => TryParse(text, 90, LocationProblem.LatitudeRange, out degrees, out problem);

    public static bool TryParseLongitude(string? text, out double degrees, out LocationProblem problem) => TryParse(text, 180, LocationProblem.LongitudeRange, out degrees, out problem);

    /// <summary>Parses both values; both separators ('.' and ',') are accepted. The result is rounded.</summary>
    public static bool TryParse(string? lat, string? lon, out ObserverLocation location, out LocationProblem problem)
    {
        location = default;
        if (!TryParseLatitude(lat, out double la, out problem) || !TryParseLongitude(lon, out double lo, out problem))
        {
            return false;
        }

        location = new ObserverLocation(la, lo);
        return true;
    }

    /// <summary>The plain sentence for a problem (from the help pack).</summary>
    public static string Sentence(LocationProblem problem, HelpPack help)
    {
        ArgumentNullException.ThrowIfNull(help);
        return help.Text(problem switch
        {
            LocationProblem.LatitudeRange => HelpKeys.SatellitesLocationLatRange,
            LocationProblem.LongitudeRange => HelpKeys.SatellitesLocationLonRange,
            _ => HelpKeys.SatellitesLocationNotNumber,
        });
    }

    /// <summary>A coordinate as text for a setting row: invariant, 2 decimals, so it round-trips under every culture.</summary>
    public static string Text(double degrees) => Round(degrees).ToString("0.##", CultureInfo.InvariantCulture);

    private static bool TryParse(string? text, double limit, LocationProblem rangeProblem, out double degrees, out LocationProblem problem)
    {
        degrees = 0;
        problem = LocationProblem.NotANumber;
        if (string.IsNullOrWhiteSpace(text) || text.Length > 32)
        {
            return false;
        }

        string t = text.Trim().Replace('−', '-');
        int separators = 0;
        foreach (char c in t)
        {
            if (c is ',' or '.')
            {
                separators++;
            }
            else if (!(char.IsAsciiDigit(c) || c is '-' or '+'))
            {
                return false;
            }
        }

        if (separators > 1)
        {
            return false; // "1,234.5" and "1.2.3" are not coordinates
        }

        t = t.Replace(',', '.');
        if (!double.TryParse(t, NumberStyles.AllowLeadingSign | NumberStyles.AllowDecimalPoint, CultureInfo.InvariantCulture, out double v) || !double.IsFinite(v))
        {
            return false;
        }

        if (Math.Abs(v) > limit)
        {
            problem = rangeProblem;
            return false;
        }

        degrees = Round(v);
        problem = LocationProblem.None;
        return true;
    }
}
