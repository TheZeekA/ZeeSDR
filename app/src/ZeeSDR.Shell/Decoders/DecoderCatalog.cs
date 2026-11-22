// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Decoders;

/// <summary>
/// A decoder ZeeSDR knows (P11): its module, the bundled instance (also its settings owner and VFO name), the chip label,
/// the help-pack prefix, whether a notice comes before the first use, and the preset that offers it.
/// </summary>
public sealed record DecoderInfo(string Module, string Instance, string VfoLabel, string HelpPrefix, bool NeedsNotice, string? PresetId,
    bool Experimental = false)
{
    /// <summary>The notice that comes first is the APRS one (otherwise the pager one).</summary>
    public bool IsAprs => HelpPrefix == "aprs";
}

/// <summary>The decoders the Decoders section offers (a card each, when its module is loaded).</summary>
public static class DecoderCatalog
{
    public static IReadOnlyList<DecoderInfo> Known { get; } =
    [
        new("pager_decoder", "Pager Decoder", "Pager", "pager", NeedsNotice: true, PresetId: "pagers"),
        new("meteor_demodulator", "Meteor Decoder", "Meteor", "meteor", false, null, Experimental: true), // no preset until a real pass works (4b Q2)
        new("vor_receiver", "VOR Receiver", "VOR", "vor", false, "vor-beacons"),
        new("sstv_decoder", "SSTV Decoder", "SSTV", "sstv", false, "iss-sstv"),
        new("aprs_decoder", "APRS Decoder", "APRS", "aprs", NeedsNotice: true, PresetId: "aprs-nz"),
    ];

    /// <summary>The entry of a module, or null.</summary>
    public static DecoderInfo? ByModule(string? module) => Known.FirstOrDefault(d => string.Equals(d.Module, module, StringComparison.Ordinal));

    /// <summary>The entry whose instance is <paramref name="instance"/>, or null.</summary>
    public static DecoderInfo? ByInstance(string? instance) => Known.FirstOrDefault(d => string.Equals(d.Instance, instance, StringComparison.Ordinal));

    /// <summary>True for a decoder's settings owner / VFO name.</summary>
    public static bool IsDecoderInstance(string? name) => ByInstance(name) is not null;
}
