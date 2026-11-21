// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;

namespace ZeeSDR.Shell.Signals;

/// <summary>
/// The Signal Finder's JSON, read defensively (Phase 5a, Shared contracts). The reply is untrusted: it is at most
/// <see cref="MaxBytes"/> long and 8 levels deep, and every field of every signal is checked. A bad signal is dropped
/// and counted, never fatal; at most <see cref="MaxSignals"/> are kept (the rest are dropped), sorted by frequency.
/// </summary>
public static class SignalProtocol
{
    /// <summary>The owner (module instance) name.</summary>
    public const string Owner = "Signal Finder";

    public const int MaxSignals = 64;
    public const int MaxBytes = 256 * 1024;
    public const double MaxHz = 1e12;
    public const double MaxBandwidthHz = 1e10;
    public const double MaxDb = 1000;

    /// <summary>Weak below this SNR (dB), medium from it.</summary>
    public const float MediumSnrDb = 12;

    /// <summary>Medium below this SNR (dB), strong from it.</summary>
    public const float StrongSnrDb = 25;

    /// <summary>The strength word of an SNR.</summary>
    public static SignalStrength StrengthOf(float snrDb) => snrDb >= StrongSnrDb ? SignalStrength.Strong : snrDb >= MediumSnrDb ? SignalStrength.Medium : SignalStrength.Weak;

    /// <summary>Reads a <c>signals</c> reply. False (nothing usable) when it is not an object with a numeric <c>seq</c> and a <c>signals</c> array.</summary>
    public static bool TryParse(string json, out SignalSnapshot snapshot, out int dropped)
    {
        snapshot = new SignalSnapshot(0, 0, 0, null, []);
        dropped = 0;
        if (string.IsNullOrEmpty(json) || json.Length > MaxBytes)
        {
            return false;
        }

        try
        {
            using JsonDocument doc = JsonDocument.Parse(json, new JsonDocumentOptions { MaxDepth = 8 });
            JsonElement root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object
                || !root.TryGetProperty("seq", out JsonElement seqE) || seqE.ValueKind != JsonValueKind.Number || !seqE.TryGetInt64(out long seq)
                || !root.TryGetProperty("signals", out JsonElement arr) || arr.ValueKind != JsonValueKind.Array)
            {
                return false;
            }

            double center = Finite(root, "centerHz", 0, MaxHz) ?? 0;
            double rate = Finite(root, "sampleRate", 0, MaxHz) ?? 0;
            float? floor = Finite(root, "noiseFloorDb", -MaxDb, MaxDb) is double f ? (float)f : null;

            var list = new List<DetectedSignal>();
            var ids = new HashSet<uint>();
            foreach (JsonElement e in arr.EnumerateArray())
            {
                if (list.Count >= MaxSignals || Read(e) is not { } s || !ids.Add(s.Id))
                {
                    dropped++;
                    continue;
                }

                list.Add(s);
            }

            list.Sort((a, b) => a.Hz.CompareTo(b.Hz));
            snapshot = new SignalSnapshot(seq, center, rate, floor, list);
            return true;
        }
        catch (JsonException)
        {
            return false;
        }
    }

    private static DetectedSignal? Read(JsonElement e)
    {
        if (e.ValueKind != JsonValueKind.Object
            || !e.TryGetProperty("id", out JsonElement idE) || idE.ValueKind != JsonValueKind.Number || !idE.TryGetUInt32(out uint id)
            || Finite(e, "hz", 0, MaxHz) is not double hz || hz <= 0
            || Finite(e, "bandwidthHz", 0, MaxBandwidthHz) is not double bw
            || Finite(e, "peakDb", -MaxDb, MaxDb) is not double peak
            || Finite(e, "snrDb", -MaxDb, MaxDb) is not double snr
            || !e.TryGetProperty("active", out JsonElement act) || act.ValueKind is not (JsonValueKind.True or JsonValueKind.False)
            || !e.TryGetProperty("ageMs", out JsonElement ageE) || ageE.ValueKind != JsonValueKind.Number || !ageE.TryGetInt64(out long age) || age < 0)
        {
            return null;
        }

        return new DetectedSignal(id, hz, bw, (float)peak, (float)snr, act.GetBoolean(), age);
    }

    /// <summary>A finite number property within [<paramref name="min"/>, <paramref name="max"/>], or null.</summary>
    private static double? Finite(JsonElement o, string name, double min, double max) =>
        o.TryGetProperty(name, out JsonElement v) && v.ValueKind == JsonValueKind.Number && v.TryGetDouble(out double d)
            && double.IsFinite(d) && d >= min && d <= max ? d : null;
}
