// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text.Json;
using ZeeSDR.Shell.Storage;

namespace ZeeSDR.Shell.Satellites;

/// <summary>
/// The satellites ZeeSDR lists, read from <c>&lt;exe&gt;\satellites\satellites.json</c>. The file is untrusted input: it is size
/// bounded, strict, and a bad entry is dropped and logged, never thrown. Retired satellites are kept apart and never listed.
/// </summary>
public sealed class SatelliteCatalog
{
    /// <summary>The largest catalog file read.</summary>
    public const int MaxFileBytes = 256 * 1024;

    private const int MaxEntries = 64;
    private const int MaxDownlinks = 8;
    private const int MaxText = 600;

    private readonly Dictionary<int, SatelliteInfo> byNorad;

    private SatelliteCatalog(IReadOnlyList<SatelliteInfo> all)
    {
        All = all;
        Active = all.Where(s => !s.Retired).ToList();
        Retired = all.Where(s => s.Retired).ToList();
        byNorad = Active.ToDictionary(s => s.Norad);
    }

    public static SatelliteCatalog Empty { get; } = new([]);

    /// <summary>Every entry, listed or retired.</summary>
    public IReadOnlyList<SatelliteInfo> All { get; }

    /// <summary>The satellites the section lists (never a retired one).</summary>
    public IReadOnlyList<SatelliteInfo> Active { get; }

    /// <summary>Satellites that have stopped; only used to say why they are missing.</summary>
    public IReadOnlyList<SatelliteInfo> Retired { get; }

    public SatelliteInfo? Get(int norad) => byNorad.TryGetValue(norad, out SatelliteInfo? s) ? s : null;

    /// <summary>The NORAD numbers of the listed satellites (the only records ever kept from a download).</summary>
    public IReadOnlySet<int> ActiveNorads => byNorad.Keys.ToHashSet();

    /// <summary>Reads <paramref name="path"/>; a missing, oversize or damaged file gives an empty catalog (logged).</summary>
    public static SatelliteCatalog LoadFile(string path, Action<string> log)
    {
        ArgumentNullException.ThrowIfNull(log);
        try
        {
            string? text = AtomicFile.ReadAllTextBounded(path, MaxFileBytes);
            if (text is null)
            {
                log("The satellite list is missing.");
                return Empty;
            }

            return Parse(text, log);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException)
        {
            log("The satellite list could not be read: " + e.Message);
            return Empty;
        }
    }

    /// <summary>Parses <c>satellites.json</c>. Never throws for content; bad entries are skipped and logged.</summary>
    public static SatelliteCatalog Parse(string json, Action<string> log)
    {
        ArgumentNullException.ThrowIfNull(json);
        ArgumentNullException.ThrowIfNull(log);
        var list = new List<SatelliteInfo>();
        try
        {
            using JsonDocument doc = JsonDocument.Parse(json, new JsonDocumentOptions { MaxDepth = 16 });
            if (doc.RootElement.ValueKind != JsonValueKind.Array)
            {
                log("The satellite list is not a list.");
                return Empty;
            }

            var seen = new HashSet<int>();
            foreach (JsonElement e in doc.RootElement.EnumerateArray())
            {
                if (list.Count >= MaxEntries)
                {
                    break;
                }

                SatelliteInfo? s = ParseEntry(e, out string? problem);
                if (s is null || !seen.Add(s.Norad))
                {
                    log("A satellite entry was skipped: " + (problem ?? "duplicate number"));
                    continue;
                }

                list.Add(s);
            }
        }
        catch (JsonException)
        {
            log("The satellite list is not valid JSON.");
            return Empty;
        }

        return new SatelliteCatalog(list);
    }

    private static SatelliteInfo? ParseEntry(JsonElement e, out string? problem)
    {
        problem = null;
        if (e.ValueKind != JsonValueKind.Object)
        {
            problem = "not an object";
            return null;
        }

        if (!e.TryGetProperty("norad", out JsonElement n) || n.ValueKind != JsonValueKind.Number || !n.TryGetInt32(out int norad) || norad is < 1 or > 999_999)
        {
            problem = "bad number";
            return null;
        }

        string? name = Str(e, "name", 64);
        string why = Str(e, "why", MaxText) ?? "";
        string verified = Str(e, "verifiedOn", 10) ?? "";
        if (name is null || why.Length == 0 || !DateTime.TryParseExact(verified, "yyyy-MM-dd", CultureInfo.InvariantCulture, DateTimeStyles.None, out _))
        {
            problem = $"{norad}: missing name, why or verifiedOn";
            return null;
        }

        if (!TryKind(Str(e, "decode", 16), out DecodeKind decode))
        {
            problem = $"{norad}: bad decode flag";
            return null;
        }

        string? decoder = Str(e, "decoder", 40);
        string? preset = Str(e, "preset", 64);
        bool retired = e.TryGetProperty("retired", out JsonElement r) && r.ValueKind == JsonValueKind.True;
        var downlinks = new List<SatelliteDownlink>();
        if (e.TryGetProperty("downlinks", out JsonElement dl) && dl.ValueKind == JsonValueKind.Array)
        {
            foreach (JsonElement d in dl.EnumerateArray().Take(MaxDownlinks))
            {
                if (d.ValueKind != JsonValueKind.Object || !d.TryGetProperty("hz", out JsonElement hz) || hz.ValueKind != JsonValueKind.Number
                    || !hz.TryGetInt64(out long hzValue) || hzValue is < 1_000_000 or > 3_000_000_000L)
                {
                    problem = $"{norad}: bad downlink";
                    return null;
                }

                string label = Str(d, "label", 80) ?? "";
                string mode = Str(d, "mode", 8) ?? "";
                DopplerDefault? doppler = Str(d, "doppler", 8) switch
                {
                    "default" => DopplerDefault.Default,
                    "off" => DopplerDefault.Off,
                    "optional" => DopplerDefault.Optional,
                    _ => null,
                };
                if (label.Length == 0 || mode.Length == 0 || doppler is null)
                {
                    problem = $"{norad}: bad downlink";
                    return null;
                }

                DecodeKind dDecode = decode;
                string? dDecoder = decoder;
                string? dPreset = preset;
                if (Str(d, "decode", 16) is { } own)
                {
                    if (!TryKind(own, out dDecode))
                    {
                        problem = $"{norad}: bad downlink decode flag";
                        return null;
                    }

                    dDecoder = Str(d, "decoder", 40);
                    dPreset = Str(d, "preset", 64);
                }

                downlinks.Add(new SatelliteDownlink(label, hzValue, mode, doppler.Value, Str(d, "note", MaxText) ?? "", dDecode, dDecoder, dPreset));
            }
        }

        return new SatelliteInfo(norad, name, Str(e, "aka", 64) ?? "", downlinks, decode, decoder, preset, why, verified, retired);
    }

    private static bool TryKind(string? s, out DecodeKind kind)
    {
        switch (s)
        {
            case "pictures": kind = DecodeKind.Pictures; return true;
            case "decoder": kind = DecodeKind.Decoder; return true;
            case "listen": kind = DecodeKind.Listen; return true;
            case "none": kind = DecodeKind.None; return true;
            default: kind = DecodeKind.None; return false;
        }
    }

    private static string? Str(JsonElement e, string name, int max)
    {
        if (!e.TryGetProperty(name, out JsonElement v) || v.ValueKind != JsonValueKind.String)
        {
            return null;
        }

        string s = v.GetString() ?? "";
        return s.Length > max || s.Any(char.IsControl) ? null : s;
    }
}
