// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Bookmarks;

/// <summary>The radio's demodulator modes, as bookmark files name them.</summary>
public static class RadioModes
{
    private static readonly Dictionary<string, double> Bandwidths = new(StringComparer.OrdinalIgnoreCase)
    {
        ["WFM"] = 150_000,
        ["NFM"] = 12_500,
        ["AM"] = 10_000,
        ["DSB"] = 4_600,
        ["USB"] = 2_800,
        ["LSB"] = 2_800,
        ["CW"] = 200,
        ["RAW"] = 0,
    };

    /// <summary>WFM NFM AM DSB USB LSB CW RAW (case-insensitive lookups).</summary>
    public static IReadOnlySet<string> All { get; } = new HashSet<string>(Bandwidths.Keys, StringComparer.OrdinalIgnoreCase);

    /// <summary>The mode's canonical upper-case name, or null when it is empty or not a mode.</summary>
    public static string? Normalize(string? mode)
    {
        if (string.IsNullOrWhiteSpace(mode))
        {
            return null;
        }

        string m = mode.Trim();
        return All.Contains(m) ? m.ToUpperInvariant() : null;
    }

    /// <summary>The mode's default bandwidth in Hz (SDR++'s defaults), or null for an unknown mode.</summary>
    public static double? DefaultBandwidthHz(string? mode) =>
        mode is not null && Bandwidths.TryGetValue(mode, out double bw) ? bw : null;
}
