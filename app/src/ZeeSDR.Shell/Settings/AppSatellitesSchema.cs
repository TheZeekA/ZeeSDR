// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text.Json;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Satellites;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Settings;

/// <summary>
/// The shell-owned <c>app.satellites</c> settings (Phase 4c): the location (latitude, longitude, clear), the lowest pass worth
/// listing, how far ahead to look and UTC times. All advanced; the Satellites section (not a setting row) holds the rest.
/// </summary>
public static class AppSatellitesSchema
{
    public const string Owner = "app.satellites";
    public const string LatitudeKey = "locationLatitude";
    public const string LongitudeKey = "locationLongitude";
    public const string ClearKey = "locationClear";
    public const string MinElevationKey = "minElevation";
    public const string PassHoursKey = "passHours";
    public const string ShowUtcKey = "showUtc";
    private const string Group = "Satellites";

    private static readonly IReadOnlyList<string> None = [];

    public static (IReadOnlyList<SettingDescriptor> Settings, IReadOnlyDictionary<string, JsonElement> Values) Build(AppSettings current)
    {
        ArgumentNullException.ThrowIfNull(current);
        SettingDescriptor[] settings =
        [
            new(new SettingId(Owner, LatitudeKey), Group, "Your latitude", "degrees", SettingType.String, "string", 0, 0, 0, [],
                Str(""), Tier.Advanced, "",
                new SettingHelp(
                    "How far north or south you are, in degrees. South of the equator is negative.",
                    "Latitude is your distance north or south of the equator, written as a decimal number, for example -41.29 for Wellington. ZeeSDR needs it with your longitude to work out when satellites pass over you. It is rounded to about 1 km, kept only in ZeeSDR's own settings file on this computer, and never sent anywhere. ZeeSDR does not use Windows location services.",
                    "With a latitude and longitude set, the Satellites section lists the next passes over you. Leave it empty and the section asks you to set a location first.",
                    "Set it once, or pick your nearest city in the Satellites section instead. Find your coordinates in any map program; a nearby town is accurate enough."),
                None, true, false, None),
            new(new SettingId(Owner, LongitudeKey), Group, "Your longitude", "degrees", SettingType.String, "string", 0, 0, 0, [],
                Str(""), Tier.Advanced, "",
                new SettingHelp(
                    "How far east or west you are, in degrees. West of Greenwich is negative.",
                    "Longitude is your distance east or west of the Greenwich line, written as a decimal number, for example 174.78 for Wellington. It is rounded to about 1 km, kept only in ZeeSDR's own settings file on this computer, and never sent anywhere. You can type a point or a comma as the decimal mark.",
                    "With a latitude and longitude set, the Satellites section lists the next passes over you.",
                    "Set it once, or pick your nearest city in the Satellites section instead."),
                None, true, false, None),
            new(new SettingId(Owner, ClearKey), Group, "Clear location", "", SettingType.Action, "action", 0, 0, 0, [],
                Null(), Tier.Advanced, "",
                new SettingHelp(
                    "Forgets the location you set.",
                    "Removes your latitude and longitude from ZeeSDR's settings file.",
                    "The Satellites section stops listing passes until you set a location again.",
                    "Use it if you share this computer, or after you move."),
                None, true, false, None),
            new(new SettingId(Owner, MinElevationKey), Group, "Lowest pass to list", "degrees", SettingType.Int, "int", 0, 60, 1, [],
                Num(AppSettings.DefaultSatelliteMinElevation), Tier.Advanced, "",
                new SettingHelp(
                    "Passes that stay lower than this above the horizon are left out of the list.",
                    "Elevation is how high a satellite gets above the horizon: 0 is on the horizon and 90 is straight overhead. A low pass is weaker because the signal travels through more air and is often blocked by buildings and hills.",
                    "A higher number gives a shorter list of better passes. A lower number lists more passes, including weak ones.",
                    "Leave it at 10. Raise it to 20 or 30 if you only want passes good enough for weather pictures; lower it if no passes are listed."),
                None, true, false, None),
            new(new SettingId(Owner, PassHoursKey), Group, "How far ahead to look", "hours", SettingType.Enum, "enum", 0, 0, 0,
                [new("12", "12 hours", ""), new("24", "24 hours", ""), new("48", "48 hours", "")],
                Str("24"), Tier.Advanced, "",
                new SettingHelp(
                    "How many hours ahead the Satellites section lists passes.",
                    "ZeeSDR works out the passes from now until this many hours ahead. Orbit data gets less exact the further ahead it is used, but a day or two is fine.",
                    "A longer window lists more passes and takes a little longer to work out.",
                    "Leave it at 24 hours. Choose 48 to plan ahead."),
                None, true, false, None),
            new(new SettingId(Owner, ShowUtcKey), Group, "Show pass times in UTC", "", SettingType.Bool, "bool", 0, 0, 0, [],
                Bool(false), Tier.Advanced, "",
                new SettingHelp(
                    "Shows pass times in UTC (world time) instead of your computer's local time.",
                    "UTC is the time used worldwide by satellite trackers and radio amateurs. It does not change with daylight saving.",
                    "On: pass times show as UTC. Off: they show in your local time, like the clock on your computer.",
                    "Leave it off unless you compare times with a website or a logbook that uses UTC."),
                None, true, false, None),
        ];
        var values = new Dictionary<string, JsonElement>(StringComparer.Ordinal)
        {
            [LatitudeKey] = Str(current.SatelliteLatitude is { } la ? ObserverLocation.Text(la) : ""),
            [LongitudeKey] = Str(current.SatelliteLongitude is { } lo ? ObserverLocation.Text(lo) : ""),
            [MinElevationKey] = Num(current.SatelliteMinElevation),
            [PassHoursKey] = Str(current.SatellitePassHours.ToString(CultureInfo.InvariantCulture)),
            [ShowUtcKey] = Bool(current.SatelliteShowUtc),
        };
        return (settings, values);
    }

    internal static JsonElement Str(string s)
    {
        using JsonDocument doc = JsonDocument.Parse(JsonSerializer.Serialize(s));
        return doc.RootElement.Clone();
    }

    internal static JsonElement Bool(bool b)
    {
        using JsonDocument doc = JsonDocument.Parse(b ? "true" : "false");
        return doc.RootElement.Clone();
    }

    internal static JsonElement Num(int n)
    {
        using JsonDocument doc = JsonDocument.Parse(n.ToString(CultureInfo.InvariantCulture));
        return doc.RootElement.Clone();
    }

    internal static JsonElement Null()
    {
        using JsonDocument doc = JsonDocument.Parse("null");
        return doc.RootElement.Clone();
    }
}

/// <summary>
/// The <c>app.satellites</c> settings: writes <see cref="AppSettings"/> and the catalog's value, then raises <see cref="Changed"/>.
/// The location is never passed to <c>log</c>; only "set" or "cleared" is. UI thread only.
/// </summary>
public sealed class AppSatellitesBackend : ISettingBackend
{
    private static readonly SettingId LatId = new(AppSatellitesSchema.Owner, AppSatellitesSchema.LatitudeKey);
    private static readonly SettingId LonId = new(AppSatellitesSchema.Owner, AppSatellitesSchema.LongitudeKey);
    private static readonly SettingId ClearId = new(AppSatellitesSchema.Owner, AppSatellitesSchema.ClearKey);
    private static readonly SettingId ElevationId = new(AppSatellitesSchema.Owner, AppSatellitesSchema.MinElevationKey);
    private static readonly SettingId HoursId = new(AppSatellitesSchema.Owner, AppSatellitesSchema.PassHoursKey);
    private static readonly SettingId UtcId = new(AppSatellitesSchema.Owner, AppSatellitesSchema.ShowUtcKey);

    private readonly AppSettingsStore store;
    private readonly SettingsCatalog catalog;

    public AppSatellitesBackend(AppSettingsStore store, SettingsCatalog catalog)
    {
        this.store = store ?? throw new ArgumentNullException(nameof(store));
        this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
    }

    /// <summary>Raised after any satellites setting changed (UI thread).</summary>
    public event Action? Changed;

    /// <summary>Diagnostics; never receives a coordinate.</summary>
    public Action<string>? Log { get; set; }

    /// <summary>The location, or null unless both numbers are set.</summary>
    public ObserverLocation? Location =>
        store.Current is { SatelliteLatitude: { } la, SatelliteLongitude: { } lo } ? new ObserverLocation(la, lo) : null;

    public void Set(SettingId id, string json, Action<EngineResult> done)
    {
        ArgumentNullException.ThrowIfNull(done);
        if (id != LatId && id != LonId && id != ElevationId && id != HoursId && id != UtcId)
        {
            done(new EngineResult(EngineStatus.NotFound, $"'{id}' not found"));
            return;
        }

        try
        {
            using JsonDocument doc = JsonDocument.Parse(json ?? "", new JsonDocumentOptions { MaxDepth = SchemaParser.MaxDepth });
            JsonElement v = doc.RootElement;
            if (id == LatId || id == LonId)
            {
                if (v.ValueKind != JsonValueKind.String)
                {
                    done(new EngineResult(EngineStatus.TypeMismatch, "expected a string"));
                    return;
                }

                SetCoordinate(id == LatId, v.GetString() ?? "", done);
                return;
            }

            if (id == UtcId)
            {
                if (v.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
                {
                    done(new EngineResult(EngineStatus.TypeMismatch, "expected a boolean"));
                    return;
                }

                bool on = v.GetBoolean();
                store.Update(a => a.SatelliteShowUtc = on);
                catalog.SetValue(UtcId, AppSatellitesSchema.Bool(on));
            }
            else if (id == ElevationId)
            {
                if (v.ValueKind != JsonValueKind.Number || !v.TryGetDouble(out double d) || !double.IsFinite(d))
                {
                    done(new EngineResult(EngineStatus.TypeMismatch, "expected a number"));
                    return;
                }

                int n = (int)Math.Clamp(Math.Round(d), 0, 60);
                store.Update(a => a.SatelliteMinElevation = n);
                catalog.SetValue(ElevationId, AppSatellitesSchema.Num(n));
            }
            else
            {
                string s = v.ValueKind == JsonValueKind.String ? v.GetString() ?? "" : "";
                if (!int.TryParse(s, NumberStyles.None, CultureInfo.InvariantCulture, out int h) || h is not (12 or 24 or 48))
                {
                    done(new EngineResult(EngineStatus.InvalidArg, "choose 12, 24 or 48 hours"));
                    return;
                }

                store.Update(a => a.SatellitePassHours = h);
                catalog.SetValue(HoursId, AppSatellitesSchema.Str(s));
            }
        }
        catch (JsonException)
        {
            done(new EngineResult(EngineStatus.TypeMismatch, "value is not valid JSON"));
            return;
        }

        Changed?.Invoke();
        done(EngineResult.Success);
    }

    public Task<EngineResult> InvokeAsync(SettingId id)
    {
        if (id != ClearId)
        {
            return Task.FromResult(new EngineResult(EngineStatus.NotFound, $"'{id}' is not an action"));
        }

        ClearLocation();
        return Task.FromResult(EngineResult.Success);
    }

    /// <summary>Sets the location from a picked city or the typed values (already checked and rounded).</summary>
    public void SetLocation(ObserverLocation location)
    {
        double la = ObserverLocation.Round(location.Lat);
        double lo = ObserverLocation.Round(location.Lon);
        store.Update(a =>
        {
            a.SatelliteLatitude = la;
            a.SatelliteLongitude = lo;
        });
        catalog.SetValue(LatId, AppSatellitesSchema.Str(ObserverLocation.Text(la)));
        catalog.SetValue(LonId, AppSatellitesSchema.Str(ObserverLocation.Text(lo)));
        Log?.Invoke("Satellite location set.");
        Changed?.Invoke();
    }

    /// <summary>Removes the location (the Clear location action).</summary>
    public void ClearLocation()
    {
        store.Update(a =>
        {
            a.SatelliteLatitude = null;
            a.SatelliteLongitude = null;
        });
        catalog.SetValue(LatId, AppSatellitesSchema.Str(""));
        catalog.SetValue(LonId, AppSatellitesSchema.Str(""));
        Log?.Invoke("Satellite location cleared.");
        Changed?.Invoke();
    }

    private void SetCoordinate(bool latitude, string text, Action<EngineResult> done)
    {
        double? value = null;
        if (!string.IsNullOrWhiteSpace(text))
        {
            bool ok = latitude
                ? ObserverLocation.TryParseLatitude(text, out double d, out LocationProblem p)
                : ObserverLocation.TryParseLongitude(text, out d, out p);
            if (!ok)
            {
                done(new EngineResult(EngineStatus.InvalidArg, ObserverLocation.Sentence(p, HelpPack.Current)));
                return;
            }

            value = d;
        }

        store.Update(a =>
        {
            if (latitude)
            {
                a.SatelliteLatitude = value;
            }
            else
            {
                a.SatelliteLongitude = value;
            }
        });
        catalog.SetValue(latitude ? LatId : LonId, AppSatellitesSchema.Str(value is { } x ? ObserverLocation.Text(x) : ""));
        Log?.Invoke(value is null ? "Satellite location cleared." : "Satellite location set.");
        Changed?.Invoke();
        done(EngineResult.Success);
    }
}
