// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Presets;

/// <summary>
/// The band plan for a region (P6 step 6). The names are the real <c>name</c> fields of the shipped
/// <c>engine/sdrpp/root/res/bandplans/*.json</c> files (R8). Brazil is not mapped: its plan covers ham bands only.
/// </summary>
public static class RegionBandPlan
{
    /// <summary>Region code (<c>RegionInfo.TwoLetterISORegionName</c>) → band plan name.</summary>
    public static IReadOnlyDictionary<string, string> Map { get; } = new Dictionary<string, string>(StringComparer.Ordinal)
    {
        ["US"] = "USA",
        ["CA"] = "Canada",
        ["GB"] = "UK",
        ["DE"] = "Germany",
        ["FR"] = "France",
        ["IT"] = "Italy",
        ["NL"] = "Netherlands",
        ["BE"] = "Belgium",
        ["AT"] = "Austria",
        ["AU"] = "Australia",
        ["CN"] = "China (Mainland)",
        ["ID"] = "Indonesia",
        ["IE"] = "Ireland",
        ["KR"] = "Republic of Korea",
        ["RU"] = "Russia",
        ["SK"] = "Slovakia",
        ["TR"] = "Turkey",
        ["NZ"] = "New Zealand", // ZeeSDR's own plan, bandplans/new-zealand.json (Phase 3a P4)
    };

    /// <summary>The region's plan when it is one of <paramref name="names"/>, else null.</summary>
    public static string? Pick(string region, IReadOnlyList<string> names)
    {
        ArgumentNullException.ThrowIfNull(names);
        if (string.IsNullOrEmpty(region) || !Map.TryGetValue(region.ToUpperInvariant(), out string? plan))
        {
            return null;
        }

        return names.Contains(plan, StringComparer.Ordinal) ? plan : null;
    }
}
