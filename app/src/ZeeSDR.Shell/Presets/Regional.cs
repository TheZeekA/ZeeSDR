// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Presets;

/// <summary>
/// A preset value that can differ by country: <see cref="Default"/>, and per two-letter upper-case region code
/// (<c>RegionInfo.TwoLetterISORegionName</c>) an override in <see cref="Regions"/>.
/// </summary>
public sealed record Regional<T>(T Default, IReadOnlyDictionary<string, T> Regions)
{
    /// <summary>A value that is the same everywhere.</summary>
    public Regional(T value)
        : this(value, new Dictionary<string, T>(StringComparer.Ordinal))
    {
    }

    /// <summary>The value for <paramref name="region"/> (case-insensitive), else <see cref="Default"/>.</summary>
    public T For(string region)
    {
        if (!string.IsNullOrEmpty(region) && Regions.TryGetValue(region.ToUpperInvariant(), out T? v))
        {
            return v;
        }

        return Default;
    }
}
