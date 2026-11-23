// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Frozen;

namespace ZeeSDR.Shell.Settings;

/// <summary>The ids of the settings panel's sections.</summary>
public static class SectionIds
{
    public const string Radio = "radio";
    public const string Source = "source";
    public const string Audio = "audio";
    public const string Display = "display";
    public const string Bookmarks = "bookmarks";
    public const string Recorder = "recorder";
    public const string Connections = "connections";
    public const string Decoders = "decoders";
    public const string Signals = "signals";
    public const string Satellites = "satellites";
    public const string General = "general";
    public const string OwnerPrefix = "owner:";

    /// <summary>The default section order.</summary>
    public static IReadOnlyList<string> DefaultOrder { get; } = [Radio, Source, Audio, Display, Bookmarks, Signals, Recorder, Decoders, Satellites, Connections, General];

    /// <summary>Sections that hold more than settings (a list), so they show in Simple mode too.</summary>
    public static bool AlwaysShown(string id) => id is Bookmarks or Signals or Recorder or Decoders or Satellites;
}

/// <summary>What the mapper needs to know about the running session.</summary>
/// <remarks>
/// <paramref name="SelectedRadio"/> (3c receivers): only that radio's settings go to the Radio section; the other radios'
/// map to no section. Null (one receiver, or not known yet) puts every radio in the Radio section, as before.
/// </remarks>
public sealed record SectionContext(string? SelectedSource, IReadOnlySet<string> RadioInstances, string? SelectedRadio = null);

/// <summary>Maps a descriptor to the section it appears in (or none). The first matching rule wins.</summary>
public static class SectionMapper
{
    private static readonly FrozenSet<string> RadioHidden = new[] { "mode", "signalDbfs", "snrDb" }.ToFrozenSet(StringComparer.Ordinal);

    /// <summary>The section id of <paramref name="d"/>, or null when it is not in the panel.</summary>
    public static string? Map(SettingDescriptor d, SectionContext ctx)
    {
        ArgumentNullException.ThrowIfNull(d);
        ArgumentNullException.ThrowIfNull(ctx);
        string owner = d.Id.Owner;
        string key = d.Id.Key;

        if (owner == "core")
        {
            if (key == "ui.tier")
            {
                return null;
            }

            if (key.StartsWith("stream.", StringComparison.Ordinal) && key.EndsWith(".volume", StringComparison.Ordinal)
                && key.Length > "stream..volume".Length)
            {
                string inst = key["stream.".Length..^".volume".Length];
                if (ctx.RadioInstances.Contains(inst))
                {
                    return null;
                }
            }

            return d.Group switch
            {
                "Spectrum" => SectionIds.Display,
                "Audio" => SectionIds.Audio,
                "Source" => SectionIds.Source, // core iq.* (DC block, invert IQ, decimation), whatever the source
                _ => SectionIds.General,
            };
        }

        if (owner.StartsWith("source.", StringComparison.Ordinal))
        {
            string name = owner["source.".Length..];
            return name != ctx.SelectedSource || key == "overloadFraction" ? null : SectionIds.Source;
        }

        if (owner.StartsWith("sink.", StringComparison.Ordinal))
        {
            return SectionIds.Audio;
        }

        if (owner == AppDisplaySchema.Owner)
        {
            return SectionIds.Display;
        }

        if (owner == AppDecodersSchema.Owner || ZeeSDR.Shell.Decoders.DecoderCatalog.IsDecoderInstance(owner))
        {
            return SectionIds.Decoders; // a decoder's rows sit inside its card (Phase 4a P8)
        }

        if (owner == AppSatellitesSchema.Owner)
        {
            return SectionIds.Satellites; // Phase 4c
        }

        if (owner == AppSignalsSchema.Owner)
        {
            return SectionIds.Signals; // Phase 5a P16
        }

        // The Signal Finder's own (advanced) settings sit in the Signals section; its doorbell is not a setting to show.
        if (owner == ZeeSDR.Shell.Signals.SignalProtocol.Owner)
        {
            return key == "seq" ? null : SectionIds.Signals;
        }

        if (owner == AppHelpSchema.Owner)
        {
            return SectionIds.General;
        }

        if (ctx.RadioInstances.Contains(owner))
        {
            if (ctx.SelectedRadio is { } selected && ctx.RadioInstances.Contains(selected) && owner != selected)
            {
                return null; // another receiver: its settings show when it is selected
            }

            return RadioHidden.Contains(key) ? null : SectionIds.Radio;
        }

        // The network tools sit in Connections under their status cards (P13); a network sink stays in Audio (above).
        if (ZeeSDR.Shell.Connections.NetworkOwners.Connections.Contains(owner))
        {
            return SectionIds.Connections;
        }

        // Owner bug (0.2.0-beta.4): "Now checking" (the tuned frequency alone) made a working scan look stuck. The scanner's
        // own sentence ("Doing", its activity readout) says what it is doing; the toolbar already shows the frequency.
        if (owner == "Scanner" && key == "currentHz")
        {
            return null;
        }

        // The Satellite Predictor is a calculation engine for the Satellites section, not something to set: no card of its own.
        if (owner == "Satellite Predictor")
        {
            return null;
        }

        // The recorder's settings sit under its Recordings list (P8).
        return owner == "Recorder" ? SectionIds.Recorder : SectionIds.OwnerPrefix + owner;
    }

    /// <summary>The section's heading.</summary>
    public static string TitleOf(string sectionId)
    {
        ArgumentNullException.ThrowIfNull(sectionId);
        return sectionId switch
        {
            SectionIds.Radio => "Radio",
            SectionIds.Source => "Source",
            SectionIds.Audio => "Audio",
            SectionIds.Display => "Display",
            SectionIds.Bookmarks => "Bookmarks",
            SectionIds.Recorder => "Recorder",
            SectionIds.Connections => "Connections",
            SectionIds.Decoders => "Decoders",
            SectionIds.Satellites => "Satellites",
            SectionIds.Signals => "Signals",
            SectionIds.General => "General",
            _ when sectionId.StartsWith(SectionIds.OwnerPrefix, StringComparison.Ordinal) => sectionId[SectionIds.OwnerPrefix.Length..],
            _ => sectionId,
        };
    }
}
