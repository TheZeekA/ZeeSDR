// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Presets;

/// <summary>A frequency range in Hz, both ends included.</summary>
public readonly record struct HzRange(double Low, double High)
{
    public bool Contains(double hz) => hz >= Low && hz <= High;
}

/// <summary>
/// A "What are you listening to?" preset (schema <c>zeesdr-preset/1</c>, spec §6.5). It can set only these fields: the
/// radio's mode, bandwidth, tuning step (<c>Radio/snapInterval</c>), de-emphasis and RDS decoding (<c>Radio/rds</c>), and a
/// frequency to tune to. An <see cref="InfoOnly"/> preset only shows its description.
/// </summary>
public sealed record Preset(string Id, int Order, string Label, string Description, Regional<IReadOnlyList<HzRange>> Ranges,
    Regional<double>? TuneHz, string? Mode, double? BandwidthHz, Regional<int>? StepHz, Regional<string>? Deemphasis,
    string? Note, bool InfoOnly, bool Shipped)
{
    /// <summary>Turns RDS decoding (<c>Radio/rds</c>, shown in WFM only) on or off; null leaves it alone.</summary>
    public bool? Rds { get; init; }

    /// <summary>Turns the squelch (<c>Radio/squelchEnabled</c>) on or off; null means off: a preset never inherits the last one's squelch.</summary>
    public bool? Squelch { get; init; }

    /// <summary>"Reduce hiss & static" level (<c>Radio/noiseReduction</c>: off, light, medium or strong); null means off: a preset never inherits the last one's level.</summary>
    public string? NoiseReduction { get; init; }

    /// <summary>The module of a decoder this preset offers (Phase 4a P10; one of <c>DecoderCatalog</c>), or null. Never turned on by the preset.</summary>
    public string? Decoder { get; init; }

    /// <summary>A <c>decoder</c> the file named that ZeeSDR doesn't know (ignored; the catalog logs it).</summary>
    public string? IgnoredDecoder { get; init; }

    /// <summary>
    /// False (<c>"wizard": false</c>) keeps the preset out of the first-run wizard's choices (Phase 4b: the ISS picture and
    /// APRS presets are for people who already know what they want). It stays in the picker and the palette.
    /// </summary>
    public bool InWizard { get; init; } = true;

    /// <summary>True when <paramref name="hz"/> lies inside one of the preset's ranges for <paramref name="region"/>.</summary>
    public bool Covers(double hz, string region) => Ranges.For(region).Any(r => r.Contains(hz));
}

/// <summary>An entry of the preset picker. <see cref="IsCustom"/> is the built-in "Custom" item (id <c>custom</c>).</summary>
public sealed record PresetItem(string Id, string Label, string Description, bool IsCustom)
{
    /// <summary>The id of the built-in Custom item.</summary>
    public const string CustomId = "custom";

    /// <summary>The label: what a list shows and a screen reader reads for an item without a template.</summary>
    public override string ToString() => Label;
}

/// <summary>How applying a preset went.</summary>
public enum PresetOutcome { Applied, AppliedNotTuned, InfoOnly, Failed }

/// <summary>The outcome of applying a preset and a plain-language message for it.</summary>
public sealed record PresetResult(PresetOutcome Outcome, string Message)
{
    /// <summary>The decoder module the preset offers ("Turn on the …"), or null. Applying never turns it on (P10).</summary>
    public string? OfferDecoder { get; init; }
}
