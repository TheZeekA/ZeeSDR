// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Satellites;

/// <summary>A point in the plot: x to the right, y downwards, both from the plot's centre (the zenith), in the plot's own units.</summary>
public readonly record struct PlotPoint(double X, double Y);

/// <summary>One line of the minute-by-minute table: seconds from the start of the pass, azimuth and elevation in degrees.</summary>
public readonly record struct SkyRow(double OffsetSeconds, double Azimuth, double Elevation);

/// <summary>
/// The pure geometry behind the sky view (Phase 4c Task 8): azimuth and elevation to plot points (zenith in the centre, the horizon
/// on the rim, north up, east to the right like a map), compass words, and the minute table. No UI types, so it is tested directly.
/// </summary>
public sealed class SkyTrackModel
{
    /// <summary>The rings drawn inside the horizon, as elevations in degrees.</summary>
    public static IReadOnlyList<int> RingElevations { get; } = [30, 60];

    /// <summary>The 8 compass points in order from north, as the help-pack key suffixes.</summary>
    public static IReadOnlyList<string> CompassKeys { get; } = ["n", "ne", "e", "se", "s", "sw", "w", "nw"];

    public SkyTrackModel(IReadOnlyList<TrackPoint> points)
    {
        ArgumentNullException.ThrowIfNull(points);
        Points = points.Where(p => double.IsFinite(p.OffsetSeconds) && double.IsFinite(p.Azimuth) && double.IsFinite(p.Elevation))
            .OrderBy(p => p.OffsetSeconds).ToList();
    }

    /// <summary>The valid track points in time order.</summary>
    public IReadOnlyList<TrackPoint> Points { get; }

    public bool HasTrack => Points.Count >= 2;

    public double DurationSeconds => Points.Count == 0 ? 0 : Points[^1].OffsetSeconds - Points[0].OffsetSeconds;

    /// <summary>The highest point of the track.</summary>
    public TrackPoint? Peak => Points.Count == 0 ? null : Points.MaxBy(p => p.Elevation);

    /// <summary>A direction and height as a point of a plot of <paramref name="radius"/>: elevation 90 is the centre, 0 is the rim, azimuth 0 (north) is up.</summary>
    public static PlotPoint ToPlot(double azimuthDegrees, double elevationDegrees, double radius)
    {
        double el = Math.Clamp(double.IsFinite(elevationDegrees) ? elevationDegrees : 0, 0, 90);
        double r = (90 - el) / 90 * radius;
        double az = NormalizeAzimuth(azimuthDegrees) * Math.PI / 180;
        return new PlotPoint(r * Math.Sin(az), -r * Math.Cos(az));
    }

    /// <summary>The azimuth (0 to 360) and elevation (0 to 90) of a plot point; the inverse of <see cref="ToPlot"/> (the azimuth of the centre is 0).</summary>
    public static (double Azimuth, double Elevation) FromPlot(PlotPoint p, double radius)
    {
        double r = Math.Sqrt((p.X * p.X) + (p.Y * p.Y));
        double elevation = 90 - Math.Min(r / radius, 1) * 90;
        double azimuth = r < 1e-9 ? 0 : NormalizeAzimuth(Math.Atan2(p.X, -p.Y) * 180 / Math.PI);
        return (azimuth, elevation);
    }

    /// <summary>The azimuth in [0, 360).</summary>
    public static double NormalizeAzimuth(double degrees)
    {
        if (!double.IsFinite(degrees))
        {
            return 0;
        }

        double a = degrees % 360;
        return a < 0 ? a + 360 : a;
    }

    /// <summary>The compass point of an azimuth: <c>n</c>, <c>ne</c>, ... <c>nw</c>. Each covers 45 degrees centred on its direction; a boundary belongs to the point clockwise of it.</summary>
    public static string CompassKey(double azimuthDegrees)
    {
        int i = (int)Math.Floor((NormalizeAzimuth(azimuthDegrees) + 22.5) / 45) % 8;
        return CompassKeys[i];
    }

    /// <summary>The track as plot points of a plot of <paramref name="radius"/>.</summary>
    public IReadOnlyList<PlotPoint> PlotPoints(double radius) => Points.Select(p => ToPlot(p.Azimuth, p.Elevation, radius)).ToList();

    /// <summary>
    /// The position <paramref name="offsetSeconds"/> from the track's own start, interpolated between neighbours (the azimuth the short way
    /// round). Clamped to the track's ends; null when there is no track.
    /// </summary>
    public (double Azimuth, double Elevation)? At(double offsetSeconds)
    {
        if (Points.Count == 0)
        {
            return null;
        }

        double t0 = Points[0].OffsetSeconds;
        double t = Math.Clamp(offsetSeconds + t0, t0, Points[^1].OffsetSeconds);
        for (int i = 1; i < Points.Count; i++)
        {
            if (t <= Points[i].OffsetSeconds)
            {
                TrackPoint a = Points[i - 1];
                TrackPoint b = Points[i];
                double span = b.OffsetSeconds - a.OffsetSeconds;
                double f = span <= 0 ? 0 : (t - a.OffsetSeconds) / span;
                double da = ((b.Azimuth - a.Azimuth + 540) % 360) - 180; // the short way round
                return (NormalizeAzimuth(a.Azimuth + (da * f)), a.Elevation + ((b.Elevation - a.Elevation) * f));
            }
        }

        TrackPoint last = Points[^1];
        return (NormalizeAzimuth(last.Azimuth), last.Elevation);
    }

    /// <summary>One row at the start, then one every minute, then one at the end.</summary>
    public IReadOnlyList<SkyRow> MinuteRows()
    {
        var rows = new List<SkyRow>();
        if (Points.Count == 0)
        {
            return rows;
        }

        double duration = DurationSeconds;
        for (double t = 0; t < duration; t += 60)
        {
            AddRow(rows, t);
        }

        AddRow(rows, duration);
        return rows;
    }

    private void AddRow(List<SkyRow> rows, double t)
    {
        if (At(t) is { } p)
        {
            rows.Add(new SkyRow(t, p.Azimuth, p.Elevation));
        }
    }
}
