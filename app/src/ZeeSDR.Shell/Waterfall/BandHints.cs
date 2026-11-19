// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;

namespace ZeeSDR.Shell.Waterfall;

/// <summary>
/// Plain-language hints for band-plan bands that carry none (P4): an exact band-name override first, else by the band's
/// type, normalised by <see cref="NormalizeType"/>. From the embedded <c>band-hints.en-US.json</c>.
/// </summary>
public static class BandHints
{
    private const string ResourceName = "ZeeSDR.Waterfall.band-hints.en-US.json";

    private static readonly Lazy<(Dictionary<string, string> Types, Dictionary<string, string> Names)> Data = new(Load);

    /// <summary>Every normalised type that has a hint.</summary>
    public static IReadOnlyCollection<string> Types => Data.Value.Types.Keys;

    /// <summary>The hint for a band, or null.</summary>
    public static string? For(string? type, string name)
    {
        if (!string.IsNullOrEmpty(name) && Data.Value.Names.TryGetValue(name.Trim(), out string? byName))
        {
            return byName;
        }

        return NormalizeType(type) is { Length: > 0 } t && Data.Value.Types.TryGetValue(t, out string? byType) ? byType : null;
    }

    /// <summary>
    /// A band type as the hints know it: lower-cased, anything from the first <c>.</c> dropped, trailing digits dropped
    /// (<c>amateur1</c> → <c>amateur</c>, <c>mobile.mno.vodafone</c> → <c>mobile</c>, <c>LTE.FDD.uplink</c> → <c>lte</c>).
    /// </summary>
    public static string NormalizeType(string? type)
    {
        string t = (type ?? "").Trim().ToLowerInvariant();
        int dot = t.IndexOf('.', StringComparison.Ordinal);
        if (dot >= 0)
        {
            t = t[..dot];
        }

        return t.TrimEnd('0', '1', '2', '3', '4', '5', '6', '7', '8', '9');
    }

    private static (Dictionary<string, string>, Dictionary<string, string>) Load()
    {
        using Stream stream = typeof(BandHints).Assembly.GetManifestResourceStream(ResourceName)
            ?? throw new InvalidOperationException($"The embedded band hints '{ResourceName}' are missing.");
        using JsonDocument doc = JsonDocument.Parse(stream);
        return (Read(doc.RootElement, "types", StringComparer.Ordinal), Read(doc.RootElement, "names", StringComparer.OrdinalIgnoreCase));
    }

    private static Dictionary<string, string> Read(JsonElement root, string key, StringComparer cmp)
    {
        var d = new Dictionary<string, string>(cmp);
        if (root.TryGetProperty(key, out JsonElement o) && o.ValueKind == JsonValueKind.Object)
        {
            foreach (JsonProperty p in o.EnumerateObject())
            {
                if (p.Value.ValueKind == JsonValueKind.String && p.Value.GetString() is { Length: > 0 } s)
                {
                    d[p.Name] = s;
                }
            }
        }

        return d;
    }
}
