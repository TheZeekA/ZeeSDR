// SPDX-License-Identifier: GPL-3.0-or-later
using System.Buffers;
using System.Globalization;
using System.Text.Json;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.Settings;

/// <summary>The shell-owned <c>app.display</c> settings: descriptors, current values and the mapping to the renderer.</summary>
public static class AppDisplaySchema
{
    public const string Owner = "app.display";

    /// <summary>The range of <c>minDb</c> (the waterfall's lowest level), dB.</summary>
    public const double MinDbLowest = -160, MinDbHighest = 0;

    /// <summary>The range of <c>maxDb</c> (the waterfall's highest level), dB.</summary>
    public const double MaxDbLowest = -160, MaxDbHighest = 20;

    private const uint FeatGlow = 0x001, FeatFill = 0x002, FeatPeakHold = 0x004, FeatPersistence = 0x008, FeatBloom = 0x010,
        FeatTimeTicks = 0x020, FeatVignette = 0x040, FeatBandStrip = 0x080, FeatBookmarks = 0x100, FeatCrosshair = 0x200;

    private static readonly IReadOnlyList<string> None = [];

    public static (IReadOnlyList<SettingDescriptor> Settings, IReadOnlyDictionary<string, JsonElement> Values) Build(
        IReadOnlyList<string> paletteNames, IReadOnlyList<string> bandPlanNames, DisplayPrefs current)
    {
        ArgumentNullException.ThrowIfNull(paletteNames);
        ArgumentNullException.ThrowIfNull(bandPlanNames);
        ArgumentNullException.ThrowIfNull(current);
        DisplayPrefs c = current.Clamped();
        DisplayPrefs d = DisplayPrefs.Default;
        var s = new List<SettingDescriptor>();
        var v = new Dictionary<string, JsonElement>(StringComparer.Ordinal);

        List<SettingOption> palettes = paletteNames.Select(n => new SettingOption(n, n, "")).ToList();
        List<SettingOption> plans = [new("None", "None", "No band plan overlay"), .. bandPlanNames.Select(n => new SettingOption(n, n, ""))];

        Add(s, v, "palette", "Waterfall", "Colour scheme", SettingType.Enum, Tier.Simple, Json(c.Palette), Json(d.Palette),
            new SettingHelp(
                "The colours used to draw the waterfall and spectrum.",
                "Each scheme maps weak signals to one end of a colour range and strong signals to the other.",
                "Changes how the waterfall looks. It does not change what you hear.",
                "Pick the one you find easiest to read. Aurora is a good start."),
            options: palettes);
        Add(s, v, "autoLevels", "Waterfall", "Automatic brightness", SettingType.Bool, Tier.Simple, Json(c.AutoLevels), Json(d.AutoLevels),
            new SettingHelp(
                "Keep the waterfall's brightness right automatically.",
                "ZeeSDR follows the noise floor and the strongest signals and sets the colour range for you.",
                "On: the background stays dark and signals stand out without adjusting anything. Off: you set the dB range yourself.",
                "Leave it on. Turn it off only to compare signal levels over time with a fixed scale."));
        Add(s, v, "bandPlan", "Band plan", "Band plan", SettingType.Enum, Tier.Advanced, Json(c.BandPlan), Json(d.BandPlan),
            Short("Shows which services use which frequencies, as a strip along the spectrum."), options: plans);
        Add(s, v, "minDb", "Waterfall", "Lowest level", SettingType.Float, Tier.Advanced, Json(c.MinDb), Json(d.MinDb),
            Short("The weakest signal level the waterfall shows, as the darkest colour."), unit: "dB", min: MinDbLowest, max: MinDbHighest, step: 1,
            visibleWhen: "autoLevels==false", visible: !c.AutoLevels);
        Add(s, v, "maxDb", "Waterfall", "Highest level", SettingType.Float, Tier.Advanced, Json(c.MaxDb), Json(d.MaxDb),
            Short("The strongest signal level the waterfall shows, as the brightest colour."), unit: "dB", min: MaxDbLowest, max: MaxDbHighest, step: 1,
            visibleWhen: "autoLevels==false", visible: !c.AutoLevels);
        Add(s, v, "contrast", "Waterfall", "Contrast", SettingType.Float, Tier.Advanced, Json(c.Contrast), Json(d.Contrast),
            Short("Makes weak signals stand out more (above 1) or less (below 1)."), min: 0.25, max: 4, step: 0.05);
        Add(s, v, "reduction", "Waterfall", "Waterfall detail", SettingType.Enum, Tier.Advanced, Json(c.Reduction), Json(d.Reduction),
            Short("How several spectrum values are combined into one waterfall pixel."),
            options: [new("peak", "Peak", "Keep the strongest value, so short signals stay visible"), new("average", "Average", "Use the mean, which looks smoother")]);
        Add(s, v, "spectrumHeight", "Spectrum", "Spectrum height", SettingType.Float, Tier.Advanced, Json(c.SpectrumHeight), Json(d.SpectrumHeight),
            Short("How much of the height the spectrum graph takes. 0 hides it and shows only the waterfall."), min: 0, max: 0.8, step: 0.05);

        (string Key, string Label, string Help, bool Value, bool Def)[] effects =
        [
            ("glow", "Glow", "Soft glow under the spectrum line.", c.Glow, d.Glow),
            ("fill", "Fill", "Fill the area under the spectrum line.", c.Fill, d.Fill),
            ("peakHold", "Peak hold", "Show a line that remembers the strongest recent level.", c.PeakHold, d.PeakHold),
            ("persistence", "Persistence", "Let the spectrum fade out gradually instead of changing at once.", c.Persistence, d.Persistence),
            ("bloom", "Bloom", "Add a soft light around bright signals. Uses more power, so it is switched off on battery.", c.Bloom, d.Bloom),
            ("timeTicks", "Time marks", "Show time marks along the waterfall.", c.TimeTicks, d.TimeTicks),
            ("vignette", "Vignette", "Darken the corners slightly.", c.Vignette, d.Vignette),
            ("bandStrip", "Band strip", "Show the band plan strip along the spectrum.", c.BandStrip, d.BandStrip),
            ("bookmarkChips", "Bookmark labels", "Show your bookmarks as labels on the spectrum.", c.BookmarkChips, d.BookmarkChips),
            ("crosshair", "Crosshair", "Show a crosshair that follows the mouse with its frequency.", c.Crosshair, d.Crosshair),
        ];
        foreach ((string key, string label, string help, bool value, bool def) in effects)
        {
            Add(s, v, key, "Effects", label, SettingType.Bool, Tier.Advanced, Json(value), Json(def), Short(help));
        }

        Add(s, v, "spectrumAveraging", "Spectrum", "Spectrum smoothing", SettingType.Float, Tier.Advanced, Json(c.SpectrumAveraging), Json(d.SpectrumAveraging),
            Short("Smooths the spectrum line over time. Higher is calmer but slower to react."), min: 0, max: 0.95, step: 0.05);
        Add(s, v, "peakHoldDecay", "Spectrum", "Peak hold fall rate", SettingType.Float, Tier.Advanced, Json(c.PeakHoldDecay), Json(d.PeakHoldDecay),
            Short("How quickly the peak hold line falls back down."), unit: "dB/s", min: 0, max: 200, step: 1);
        Add(s, v, "maxFps", "Performance", "Frame rate limit", SettingType.Enum, Tier.Advanced, Json(c.MaxFps), Json(d.MaxFps),
            Short("Limits how often the display redraws. A lower rate saves power."),
            options: [new("0", "Match the display", ""), new("30", "30 fps", ""), new("60", "60 fps", ""), new("90", "90 fps", ""),
                new("120", "120 fps", ""), new("144", "144 fps", "")]);
        Add(s, v, "theme", "Appearance", "Theme", SettingType.Enum, Tier.Advanced, Json(c.Theme), Json(d.Theme),
            Short("Light or dark appearance. System follows Windows."),
            options: [new("system", "Same as Windows", ""), new("dark", "Dark", ""), new("light", "Light", "")]);
        return (s, v);
    }

    /// <summary>The renderer settings for <paramref name="p"/> (clamped first). BLOOM is cleared on battery; a missing palette maps to 0.</summary>
    public static DisplaySettings ToDisplaySettings(DisplayPrefs p, IReadOnlyList<string> paletteNames, bool onBattery, bool lightTheme)
    {
        ArgumentNullException.ThrowIfNull(p);
        ArgumentNullException.ThrowIfNull(paletteNames);
        DisplayPrefs c = p.Clamped();
        uint f = 0;
        f |= c.Glow ? FeatGlow : 0;
        f |= c.Fill ? FeatFill : 0;
        f |= c.PeakHold ? FeatPeakHold : 0;
        f |= c.Persistence ? FeatPersistence : 0;
        f |= c.Bloom && !onBattery ? FeatBloom : 0;
        f |= c.TimeTicks ? FeatTimeTicks : 0;
        f |= c.Vignette ? FeatVignette : 0;
        f |= c.BandStrip ? FeatBandStrip : 0;
        f |= c.BookmarkChips ? FeatBookmarks : 0;
        f |= c.Crosshair ? FeatCrosshair : 0;
        int palette = 0;
        for (int i = 0; i < paletteNames.Count; i++)
        {
            if (string.Equals(paletteNames[i], c.Palette, StringComparison.Ordinal))
            {
                palette = i;
                break;
            }
        }

        double h = c.SpectrumHeight;
        float split = h <= 0 ? 0f : (float)Math.Clamp(Math.Max(h, 0.1), 0.1, 0.8);
        int theme = c.Theme == "light" || (c.Theme == "system" && lightTheme) ? 1 : 0;
        return new DisplaySettings(palette, c.AutoLevels, (float)c.MinDb, (float)c.MaxDb, (float)c.Contrast,
            c.Reduction == "average" ? 1 : 0, split, f, (float)c.SpectrumAveraging, (float)c.PeakHoldDecay,
            int.Parse(c.MaxFps, CultureInfo.InvariantCulture), theme);
    }

    private static SettingHelp Short(string text) => new(text, "", "", "");

    private static void Add(List<SettingDescriptor> s, Dictionary<string, JsonElement> v, string key, string group, string label,
        SettingType type, Tier tier, JsonElement value, JsonElement def, SettingHelp help,
        string unit = "", double min = 0, double max = 0, double step = 0, IReadOnlyList<SettingOption>? options = null,
        string visibleWhen = "", bool visible = true)
    {
        s.Add(new SettingDescriptor(new SettingId(Owner, key), group, label, unit, type, type.ToString().ToLowerInvariant(), min, max, step,
            options ?? [], def, tier, visibleWhen, help, None, visible, false, None));
        v[key] = value;
    }

    private static JsonElement Json(string text) => Write(w => w.WriteStringValue(text));

    private static JsonElement Json(bool value) => Write(w => w.WriteBooleanValue(value));

    private static JsonElement Json(double value) => Write(w => w.WriteNumberValue(value));

    private static JsonElement Write(Action<Utf8JsonWriter> write)
    {
        var buf = new ArrayBufferWriter<byte>();
        using (var w = new Utf8JsonWriter(buf))
        {
            write(w);
        }

        using JsonDocument doc = JsonDocument.Parse(buf.WrittenMemory);
        return doc.RootElement.Clone();
    }
}
