// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Satellites;

/// <summary>The honest answer to "can ZeeSDR decode this?" (plan D5): exactly one of four.</summary>
public enum DecodeKind
{
    /// <summary>Weather pictures (Meteor LRPT).</summary>
    Pictures,

    /// <summary>A decoder turns the signal into pictures or messages (SSTV, APRS).</summary>
    Decoder,

    /// <summary>Voice or linear: you can hear it, no decoder is needed.</summary>
    Listen,

    /// <summary>No decoder exists for this signal.</summary>
    None,
}

/// <summary>Whether the VFO should follow the satellite's Doppler shift for a downlink (plan D4).</summary>
public enum DopplerDefault
{
    /// <summary>On by default.</summary>
    Default,

    /// <summary>Off, and not offered as the default.</summary>
    Off,

    /// <summary>Off by default, an advanced option.</summary>
    Optional,
}

/// <summary>One downlink of a satellite. Decode, Decoder and Preset are the satellite's own unless this downlink differs.</summary>
public sealed record SatelliteDownlink(string Label, long Hz, string Mode, DopplerDefault Doppler, string Note, DecodeKind Decode, string? Decoder, string? Preset);

/// <summary>A satellite ZeeSDR knows (a row of <c>satellites.json</c>).</summary>
public sealed record SatelliteInfo(int Norad, string Name, string Aka, IReadOnlyList<SatelliteDownlink> Downlinks, DecodeKind Decode, string? Decoder,
    string? Preset, string Why, string VerifiedOn, bool Retired);

/// <summary>A town or city for the location picker. Coordinates are rounded to 2 decimals.</summary>
public sealed record City(string Name, string Region, double Lat, double Lon);
