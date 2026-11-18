// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;

namespace ZeeSDR.Shell.Import;

/// <summary>
/// Which part of the import an operation belongs to (the import page's check boxes). <see cref="General"/> is the tuning
/// behaviour (<c>core/tuning.mode</c>); it is applied with <see cref="Radio"/>.
/// </summary>
public enum ImportCategory { Radio, Source, Audio, Display, General }

/// <summary>
/// One setting to write: <paramref name="JsonValue"/> is JSON text (<c>"\"blackman\""</c>, <c>30</c>, <c>true</c>), already checked
/// against the setting's descriptor. <paramref name="From"/> names the SDR++ file and key it came from. A radio setting
/// belongs to one demodulator (<paramref name="Demod"/>, for example <c>NFM</c>): the radio's mode is switched to it first.
/// </summary>
public sealed record ImportOp(SettingId Target, string JsonValue, string From, ImportCategory Category, string? Demod = null);

/// <summary>The display preferences an import changes. A null field is left as it is.</summary>
public sealed record DisplayPrefsPatch(string? PaletteName = null, double? MinDb = null, double? MaxDb = null, string? BandPlan = null, bool? BandStrip = null)
{
    /// <summary>How many fields are set.</summary>
    public int Count => (PaletteName is null ? 0 : 1) + (MinDb is null ? 0 : 1) + (MaxDb is null ? 0 : 1) + (BandPlan is null ? 0 : 1) + (BandStrip is null ? 0 : 1);
}

/// <summary>
/// What the import may write to, so it can check every value before it is offered: the sources (bare names), the settings
/// schema, the shipped band plans and the palette names the display has now.
/// </summary>
public sealed record ImportTargets(
    IReadOnlyList<string> Sources,
    IReadOnlyDictionary<SettingId, SettingDescriptor> Schema,
    IReadOnlyList<string> ShippedBandPlans,
    IReadOnlyList<string> PaletteNames)
{
    /// <summary>The targets from the settings the shell has loaded (every engine owner; the shell's own <c>app.*</c> owners are left out).</summary>
    public static ImportTargets FromCatalog(SettingsCatalog catalog, IReadOnlyList<string> sources, IReadOnlyList<string> shippedBandPlans,
        IReadOnlyList<string> paletteNames)
    {
        ArgumentNullException.ThrowIfNull(catalog);
        var schema = new Dictionary<SettingId, SettingDescriptor>();
        foreach (string owner in catalog.Owners)
        {
            if (owner.StartsWith("app.", StringComparison.Ordinal))
            {
                continue;
            }

            foreach (SettingDescriptor d in catalog.SettingsOf(owner))
            {
                schema[d.Id] = d;
            }
        }

        return new ImportTargets([.. sources], schema, [.. shippedBandPlans], [.. paletteNames]);
    }
}

/// <summary>What an SDR++ folder holds that ZeeSDR can use (made by <see cref="SdrppImporter.Read"/>). Nothing is applied yet.</summary>
public sealed class ImportPlan
{
    /// <summary>The settings to write, in the order they are applied within each step.</summary>
    public IReadOnlyList<ImportOp> Ops { get; init; } = [];

    public IReadOnlyList<BookmarkList> Bookmarks { get; init; } = [];

    /// <summary>Band plans to add (renderer-valid JSON, as <c>BandPlanCatalog</c> normalises it).</summary>
    public IReadOnlyList<(string Name, string Json)> BandPlans { get; init; } = [];

    /// <summary>Palettes to add (the SDR++ colormap JSON as it is; the renderer checks it when it is imported).</summary>
    public IReadOnlyList<(string Name, string Json)> Palettes { get; init; } = [];

    public DisplayPrefsPatch? Display { get; init; }

    /// <summary>Plain-language notes about what was skipped and why.</summary>
    public IReadOnlyList<string> Warnings { get; init; } = [];

    /// <summary>The demodulator SDR++ had selected (<c>NFM</c>, <c>WFM</c>, …), applied last; empty when unknown.</summary>
    public string RadioMode { get; init; } = "";

    /// <summary>The source to select (bare name), or null.</summary>
    public string? Source { get; init; }

    /// <summary>The frequency SDR++ was tuned to (Hz), or null.</summary>
    public double? CenterHz { get; init; }

    /// <summary>False when the folder has no <c>config.json</c>: such a plan has no ops and one warning.</summary>
    public bool IsSdrppFolder { get; init; }

    /// <summary>Every file and folder the importer opened (for tests).</summary>
    public IReadOnlyList<string> ReadPaths { get; init; } = [];
}

/// <summary>The parts of a plan the user chose to apply.</summary>
public sealed record ImportSelection(bool Radio, bool Source, bool Audio, bool Display, bool Bookmarks, bool BandPlans)
{
    public static ImportSelection All { get; } = new(true, true, true, true, true, true);
}

/// <summary>The outcome of an import: how many items were applied and skipped, and one line per notable result.</summary>
public sealed record ImportReport(int Applied, int Skipped, IReadOnlyList<string> Lines)
{
    /// <summary>Of <see cref="Applied"/>: the bookmarks added.</summary>
    public int Bookmarks { get; init; }

    /// <summary>Of <see cref="Applied"/>: the colour schemes added.</summary>
    public int ColourSchemes { get; init; }

    /// <summary>Of <see cref="Applied"/>: the band plans added.</summary>
    public int BandPlans { get; init; }

    /// <summary>The rest of <see cref="Applied"/>: settings (including the source, the frequency and the waterfall settings).</summary>
    public int Settings => Math.Max(0, Applied - Bookmarks - ColourSchemes - BandPlans);
}
