// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text;
using System.Text.Json;
using ZeeSDR.Shell.Engine;

namespace ZeeSDR.Shell.Satellites;

/// <summary>One pass of a satellite over the observer, as the <c>Satellite Predictor</c> module reports it (all times UTC).</summary>
public sealed record SatellitePass(int Norad, DateTime AosUtc, DateTime LosUtc, DateTime TcaUtc, double MaxElevation, double AosAzimuth, double LosAzimuth,
    double TcaAzimuth, int DurationSeconds, bool InProgress, bool Daylight = false, bool Truncated = false);

/// <summary>The module's <c>passes</c> answer: the passes, whether the 200-pass cap cut the list, and the module's own plain note (old orbit data, stopped early), if any.</summary>
public sealed record PassList(IReadOnlyList<SatellitePass> Passes, bool Capped, string? Note);

/// <summary>A point of a pass track: seconds from the track's start, azimuth and elevation in degrees.</summary>
public readonly record struct TrackPoint(double OffsetSeconds, double Azimuth, double Elevation);

/// <summary>The module's <c>look</c> answer: where the satellite is, how far, and the Doppler shift to add to the downlink frequency.</summary>
public sealed record LookResult(double Azimuth, double Elevation, double RangeKm, double RangeRateKmPerS, double DopplerHz, bool Sunlit);

/// <summary>The module's <c>load</c> answer.</summary>
public sealed record LoadSummary(int Accepted, int Rejected, bool Unchanged = false);

/// <summary>
/// The <c>Satellite Predictor</c> engine module as the shell uses it (the method contract of the Phase 4c plan). The real
/// implementation calls the engine; tests use a fake. Errors are an <see cref="EngineResult"/> with a plain sentence.
/// </summary>
public interface ISatellitePredictor
{
    /// <summary>
    /// Checks that the engine has the module. It does not switch anything on: the module answers <c>zse_call</c> while disabled
    /// (it has no thread, VFO or block). Not-found means the engine has no such module.
    /// </summary>
    Task<EngineResult> EnsureReadyAsync();

    Task<EngineResult<LoadSummary>> LoadAsync(string tleText);

    Task<EngineResult> SetObserverAsync(ObserverLocation location);

    Task<EngineResult<PassList>> PassesAsync(IReadOnlyList<int> ids, DateTime fromUtc, int hours, int minElevation);

    Task<EngineResult<IReadOnlyList<TrackPoint>>> TrackAsync(int id, DateTime fromUtc, DateTime toUtc, int stepSeconds);

    Task<EngineResult<LookResult>> LookAsync(int id, DateTime timeUtc, long downlinkHz);
}

/// <summary>The real <see cref="ISatellitePredictor"/>: <c>zse_call</c> on the <c>Satellite Predictor</c> owner. Never logs a location or TLE text.</summary>
public sealed class EngineSatellitePredictor : ISatellitePredictor
{
    public const string Owner = "Satellite Predictor";
    private const string Module = "satellite_predictor";

    private readonly IEngineClient engine;

    public EngineSatellitePredictor(IEngineClient engine) => this.engine = engine ?? throw new ArgumentNullException(nameof(engine));

    /// <summary>The engine's strict time form, <c>YYYY-MM-DDTHH:MM:SSZ</c>.</summary>
    public static string Iso(DateTime utc) => utc.ToUniversalTime().ToString("yyyy-MM-dd'T'HH:mm:ss'Z'", CultureInfo.InvariantCulture);

    public static bool TryParseIso(string? s, out DateTime utc) =>
        DateTime.TryParseExact(s, "yyyy-MM-dd'T'HH:mm:ss'Z'", CultureInfo.InvariantCulture, DateTimeStyles.AssumeUniversal | DateTimeStyles.AdjustToUniversal, out utc);

    public async Task<EngineResult> EnsureReadyAsync()
    {
        EngineResult<IReadOnlyList<ModuleInstanceInfo>> list = await engine.ListInstancesAsync().ConfigureAwait(false);
        if (!list.Ok)
        {
            return new EngineResult(list.Status, list.Message);
        }

        ModuleInstanceInfo? inst = list.Value?.FirstOrDefault(i => i.Module == Module || i.Instance == Owner);
        if (inst is null)
        {
            return new EngineResult(EngineStatus.NotFound, "no satellite predictor in this engine");
        }

        return EngineResult.Success;
    }

    public async Task<EngineResult<LoadSummary>> LoadAsync(string tleText)
    {
        ArgumentNullException.ThrowIfNull(tleText);
        string p = Build(w =>
        {
            w.WriteString("text", tleText);
            w.WriteNumber("maxSats", 64);
        });
        EngineResult<string> r = await engine.CallAsync(Owner, "load", p).ConfigureAwait(false);
        return Parse(r, root => new LoadSummary(Int(root, "accepted"), Int(root, "rejected"), Flag(root, "unchanged")));
    }

    public async Task<EngineResult> SetObserverAsync(ObserverLocation location)
    {
        string p = Build(w =>
        {
            w.WriteNumber("lat", location.Lat);
            w.WriteNumber("lon", location.Lon);
            w.WriteNumber("altM", 0);
        });
        EngineResult<string> r = await engine.CallAsync(Owner, "setObserver", p).ConfigureAwait(false);
        return new EngineResult(r.Status, r.Message);
    }

    public async Task<EngineResult<PassList>> PassesAsync(IReadOnlyList<int> ids, DateTime fromUtc, int hours, int minElevation)
    {
        ArgumentNullException.ThrowIfNull(ids);
        string p = Build(w =>
        {
            w.WriteStartArray("ids");
            foreach (int id in ids.Take(32))
            {
                w.WriteNumberValue(id);
            }

            w.WriteEndArray();
            w.WriteString("from", Iso(fromUtc));
            w.WriteNumber("hours", Math.Clamp(hours, 1, 72));
            w.WriteNumber("minElevation", Math.Clamp(minElevation, 0, 60));
        });
        EngineResult<string> r = await engine.CallAsync(Owner, "passes", p).ConfigureAwait(false);
        return Parse(r, root =>
        {
            var list = new List<SatellitePass>();
            if (root.TryGetProperty("passes", out JsonElement arr) && arr.ValueKind == JsonValueKind.Array)
            {
                foreach (JsonElement e in arr.EnumerateArray().Take(200))
                {
                    if (e.ValueKind == JsonValueKind.Object && TryParseIso(Str(e, "aos"), out DateTime aos) && TryParseIso(Str(e, "los"), out DateTime los)
                        && TryParseIso(Str(e, "tca"), out DateTime tca) && los > aos)
                    {
                        list.Add(new SatellitePass(Int(e, "id"), aos, los, tca, Num(e, "maxEl"), Num(e, "aosAz"), Num(e, "losAz"), Num(e, "tcaAz"),
                            Int(e, "durationS"), Flag(e, "inProgress"), Flag(e, "daylight"), Flag(e, "truncated")));
                    }
                }
            }

            list.Sort((a, b) => a.AosUtc.CompareTo(b.AosUtc));
            string? note = Str(root, "note");
            return new PassList(list, Flag(root, "capped"), string.IsNullOrWhiteSpace(note) ? null : note.Length > 300 ? note[..300] : note);
        });
    }

    public async Task<EngineResult<IReadOnlyList<TrackPoint>>> TrackAsync(int id, DateTime fromUtc, DateTime toUtc, int stepSeconds)
    {
        string p = Build(w =>
        {
            w.WriteNumber("id", id);
            w.WriteString("from", Iso(fromUtc));
            w.WriteString("to", Iso(toUtc));
            w.WriteNumber("stepS", Math.Clamp(stepSeconds, 5, 60));
        });
        EngineResult<string> r = await engine.CallAsync(Owner, "track", p).ConfigureAwait(false);
        return Parse<IReadOnlyList<TrackPoint>>(r, root =>
        {
            var list = new List<TrackPoint>();
            if (root.TryGetProperty("points", out JsonElement arr) && arr.ValueKind == JsonValueKind.Array)
            {
                foreach (JsonElement pt in arr.EnumerateArray().Take(720))
                {
                    if (pt.ValueKind == JsonValueKind.Array && pt.GetArrayLength() >= 3 && pt[0].TryGetDouble(out double t) && pt[1].TryGetDouble(out double az)
                        && pt[2].TryGetDouble(out double el) && double.IsFinite(t) && double.IsFinite(az) && double.IsFinite(el))
                    {
                        list.Add(new TrackPoint(t, az, el));
                    }
                }
            }

            return list;
        });
    }

    public async Task<EngineResult<LookResult>> LookAsync(int id, DateTime timeUtc, long downlinkHz)
    {
        string p = Build(w =>
        {
            w.WriteNumber("id", id);
            w.WriteString("time", Iso(timeUtc));
            w.WriteNumber("downlinkHz", downlinkHz);
        });
        EngineResult<string> r = await engine.CallAsync(Owner, "look", p).ConfigureAwait(false);
        return Parse(r, root => new LookResult(Num(root, "az"), Num(root, "el"), Num(root, "rangeKm"), Num(root, "rangeRateKmS"), Num(root, "dopplerHz"),
            Flag(root, "sunlit")));
    }

    private static string Build(Action<Utf8JsonWriter> body)
    {
        using var ms = new MemoryStream();
        using (var w = new Utf8JsonWriter(ms))
        {
            w.WriteStartObject();
            body(w);
            w.WriteEndObject();
        }

        return Encoding.UTF8.GetString(ms.ToArray());
    }

    private static EngineResult<T> Parse<T>(EngineResult<string> r, Func<JsonElement, T> read)
    {
        if (!r.Ok || r.Value is null)
        {
            return new EngineResult<T>(r.Ok ? EngineStatus.Internal : r.Status, r.Message, default);
        }

        try
        {
            using JsonDocument doc = JsonDocument.Parse(r.Value, new JsonDocumentOptions { MaxDepth = 8 });
            if (doc.RootElement.ValueKind != JsonValueKind.Object)
            {
                return new EngineResult<T>(EngineStatus.Internal, "unexpected reply", default);
            }

            if (doc.RootElement.TryGetProperty("error", out JsonElement err) && err.ValueKind == JsonValueKind.String)
            {
                return new EngineResult<T>(EngineStatus.Rejected, err.GetString() ?? "", default);
            }

            return new EngineResult<T>(EngineStatus.Ok, "", read(doc.RootElement));
        }
        catch (JsonException)
        {
            return new EngineResult<T>(EngineStatus.Internal, "unexpected reply", default);
        }
    }

    private static bool Flag(JsonElement e, string name) => e.TryGetProperty(name, out JsonElement v) && v.ValueKind == JsonValueKind.True;

    private static string? Str(JsonElement e, string name) => e.TryGetProperty(name, out JsonElement v) && v.ValueKind == JsonValueKind.String ? v.GetString() : null;

    private static double Num(JsonElement e, string name) =>
        e.TryGetProperty(name, out JsonElement v) && v.ValueKind == JsonValueKind.Number && v.TryGetDouble(out double d) && double.IsFinite(d) ? d : 0;

    private static int Int(JsonElement e, string name) => (int)Math.Clamp(Num(e, name), int.MinValue, int.MaxValue);
}
