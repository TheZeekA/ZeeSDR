// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Storage;

namespace ZeeSDR.Shell.Satellites;

/// <summary>The bundled towns and cities (<c>cities.json</c>, New Zealand first). Untrusted file: bounded, strict, bad rows dropped.</summary>
public sealed class CityCatalog
{
    public const int MaxFileBytes = 128 * 1024;
    private const int MaxCities = 256;

    private static readonly HashSet<string> NzRegions = new(StringComparer.Ordinal) { "North Island", "South Island", "Stewart Island", "Chatham Islands" };

    private CityCatalog(IReadOnlyList<City> all) => All = all;

    public static CityCatalog Empty { get; } = new([]);

    /// <summary>In file order: New Zealand from Cape Reinga to Bluff, the islands, then the rest.</summary>
    public IReadOnlyList<City> All { get; }

    /// <summary>True for the New Zealand cities (which come first).</summary>
    public static bool IsNewZealand(City c) => NzRegions.Contains(c.Region);

    public static CityCatalog LoadFile(string path, Action<string> log)
    {
        ArgumentNullException.ThrowIfNull(log);
        try
        {
            string? text = AtomicFile.ReadAllTextBounded(path, MaxFileBytes);
            if (text is null)
            {
                log("The city list is missing.");
                return Empty;
            }

            return Parse(text, log);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException)
        {
            log("The city list could not be read: " + e.Message);
            return Empty;
        }
    }

    public static CityCatalog Parse(string json, Action<string> log)
    {
        ArgumentNullException.ThrowIfNull(json);
        ArgumentNullException.ThrowIfNull(log);
        var list = new List<City>();
        try
        {
            using JsonDocument doc = JsonDocument.Parse(json, new JsonDocumentOptions { MaxDepth = 8 });
            if (doc.RootElement.ValueKind != JsonValueKind.Array)
            {
                log("The city list is not a list.");
                return Empty;
            }

            foreach (JsonElement e in doc.RootElement.EnumerateArray())
            {
                if (list.Count >= MaxCities)
                {
                    break;
                }

                if (e.ValueKind == JsonValueKind.Object
                    && e.TryGetProperty("name", out JsonElement n) && n.ValueKind == JsonValueKind.String
                    && e.TryGetProperty("region", out JsonElement r) && r.ValueKind == JsonValueKind.String
                    && e.TryGetProperty("lat", out JsonElement la) && la.ValueKind == JsonValueKind.Number && la.TryGetDouble(out double lat)
                    && e.TryGetProperty("lon", out JsonElement lo) && lo.ValueKind == JsonValueKind.Number && lo.TryGetDouble(out double lon)
                    && double.IsFinite(lat) && double.IsFinite(lon) && lat is >= -90 and <= 90 && lon is >= -180 and <= 180
                    && n.GetString() is { Length: > 0 and <= 64 } name && !name.Any(char.IsControl)
                    && r.GetString() is { Length: <= 64 } region && !region.Any(char.IsControl))
                {
                    list.Add(new City(name, region, Math.Round(lat, 2, MidpointRounding.AwayFromZero), Math.Round(lon, 2, MidpointRounding.AwayFromZero)));
                }
                else
                {
                    log("A city entry was skipped.");
                }
            }
        }
        catch (JsonException)
        {
            log("The city list is not valid JSON.");
            return Empty;
        }

        return new CityCatalog(list);
    }

    /// <summary>The <paramref name="count"/> cities closest to a point, nearest first (great-circle distance).</summary>
    public IReadOnlyList<City> Nearest(double lat, double lon, int count) =>
        All.OrderBy(c => DistanceKm(lat, lon, c.Lat, c.Lon)).Take(Math.Max(0, count)).ToList();

    /// <summary>Great-circle distance in kilometres.</summary>
    public static double DistanceKm(double lat1, double lon1, double lat2, double lon2)
    {
        const double R = 6371.0;
        double p1 = lat1 * Math.PI / 180, p2 = lat2 * Math.PI / 180;
        double dp = p2 - p1, dl = (lon2 - lon1) * Math.PI / 180;
        double a = Math.Sin(dp / 2) * Math.Sin(dp / 2) + Math.Cos(p1) * Math.Cos(p2) * Math.Sin(dl / 2) * Math.Sin(dl / 2);
        return 2 * R * Math.Asin(Math.Min(1, Math.Sqrt(a)));
    }
}
