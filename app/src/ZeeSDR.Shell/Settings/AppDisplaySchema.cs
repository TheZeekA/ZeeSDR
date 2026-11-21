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
            new SettingHelp(
                "Shows which services use which frequencies, as a strip along the spectrum.",
                "A band plan names the parts of the radio spectrum: FM broadcast, aircraft, ham radio and so on. Each country has its own.",
                "The strip along the spectrum shows the names for the frequencies you are looking at. It doesn't change what you hear.",
                "Pick your country's plan to see what you are looking at. Choose None to hide the strip."),
            options: plans);
        Add(s, v, "minDb", "Waterfall", "Lowest level", SettingType.Float, Tier.Advanced, Json(c.MinDb), Json(d.MinDb),
            new SettingHelp(
                "The weakest signal level the waterfall shows, as the darkest colour.",
                "Everything at or below this level is drawn in the darkest colour. It is only used while Automatic brightness is off.",
                "Raising it makes the background noise darker; lowering it shows fainter signals but brings up the noise too.",
                "Raise it until the background noise is just dark."),
            unit: "dB", min: MinDbLowest, max: MinDbHighest, step: 1,
            visibleWhen: "autoLevels==false", visible: !c.AutoLevels);
        Add(s, v, "maxDb", "Waterfall", "Highest level", SettingType.Float, Tier.Advanced, Json(c.MaxDb), Json(d.MaxDb),
            new SettingHelp(
                "The strongest signal level the waterfall shows, as the brightest colour.",
                "Everything at or above this level is drawn in the brightest colour. It is only used while Automatic brightness is off.",
                "Lowering it makes signals look brighter; raising it keeps strong signals from all looking the same.",
                "Lower it until the signals you care about are bright, but strong ones still show detail."),
            unit: "dB", min: MaxDbLowest, max: MaxDbHighest, step: 1,
            visibleWhen: "autoLevels==false", visible: !c.AutoLevels);
        Add(s, v, "contrast", "Waterfall", "Contrast", SettingType.Float, Tier.Advanced, Json(c.Contrast), Json(d.Contrast),
            new SettingHelp(
                "Makes weak signals stand out more (above 1) or less (below 1).",
                "Contrast bends the colour scale: above 1 spreads out the weak end, below 1 spreads out the strong end.",
                "Higher values make faint signals easier to spot; lower values show more detail in strong signals.",
                "Raise it when you hunt for weak signals; leave it at 1 otherwise."),
            min: 0.25, max: 4, step: 0.05);
        Add(s, v, "reduction", "Waterfall", "Waterfall detail", SettingType.Enum, Tier.Advanced, Json(c.Reduction), Json(d.Reduction),
            new SettingHelp(
                "How several spectrum values are combined into one waterfall pixel.",
                "When you zoom out, many spectrum values fall on one pixel. Peak keeps the strongest; Average uses the mean.",
                "Peak keeps short or narrow signals visible; Average looks smoother and calmer.",
                "Use Peak to spot brief signals; use Average for a cleaner picture."),
            options: [new("peak", "Peak", "Keep the strongest value, so short signals stay visible"), new("average", "Average", "Use the mean, which looks smoother")]);
        Add(s, v, "spectrumHeight", "Spectrum", "Spectrum height", SettingType.Float, Tier.Advanced, Json(c.SpectrumHeight), Json(d.SpectrumHeight),
            new SettingHelp(
                "How much of the height the spectrum graph takes. 0 hides it and shows only the waterfall.",
                "The display is split between the spectrum graph on top and the waterfall below.",
                "A taller spectrum shows signal levels more clearly; a shorter one leaves more room for the waterfall's history.",
                "Make it taller to compare signal strengths; make it smaller (or 0) to see more history."),
            min: 0, max: 0.8, step: 0.05);

        (string Key, string Label, SettingHelp Help, bool Value, bool Def)[] effects =
        [
            ("glow", "Glow", new SettingHelp("Soft glow under the spectrum line.",
                "Draws a soft halo under the spectrum line.",
                "Makes the line easier to follow. It doesn't change what you hear.",
                "Turn it off if you prefer a plain line."), c.Glow, d.Glow),
            ("fill", "Fill", new SettingHelp("Fill the area under the spectrum line.",
                "Shades the area between the spectrum line and the bottom of the graph.",
                "Makes the shape of signals easier to see at a glance.",
                "Turn it off for a cleaner, line-only graph."), c.Fill, d.Fill),
            ("peakHold", "Peak hold", new SettingHelp("Show a line that remembers the strongest recent level.",
                "A second line stays at the highest level each frequency reached, then slowly falls back.",
                "Short bursts leave a mark you can still see after they end.",
                "Turn it on to catch signals that come and go quickly."), c.PeakHold, d.PeakHold),
            ("persistence", "Persistence", new SettingHelp("Let the spectrum fade out gradually instead of changing at once.",
                "Earlier spectrum lines stay visible for a moment and fade out.",
                "The graph looks calmer and shows where signals were a moment ago.",
                "Turn it off if you want the graph to show only the present moment."), c.Persistence, d.Persistence),
            ("bloom", "Bloom", new SettingHelp("Add a soft light around bright signals. Uses more power, so it is switched off on battery.",
                "Bright signals get a soft glow around them on the waterfall.",
                "Strong signals stand out more, at the cost of extra graphics work.",
                "Turn it on for looks when the computer is plugged in."), c.Bloom, d.Bloom),
            ("timeTicks", "Time marks", new SettingHelp("Show time marks along the waterfall.",
                "Small marks along the side of the waterfall show how long ago each line was drawn.",
                "You can tell when a signal appeared.",
                "Turn it off if you don't need timing and want a cleaner picture."), c.TimeTicks, d.TimeTicks),
            ("vignette", "Vignette", new SettingHelp("Darken the corners slightly.",
                "Shades the edges of the display a little.",
                "Draws the eye to the middle. It is purely cosmetic.",
                "Turn it off if you prefer even brightness."), c.Vignette, d.Vignette),
            ("bandStrip", "Band strip", new SettingHelp("Show the band plan strip along the spectrum.",
                "A strip with the names of the bands from the chosen band plan.",
                "You can see which service uses the frequencies on screen.",
                "Turn it off to save space; pick the plan itself under Band plan."), c.BandStrip, d.BandStrip),
            ("bookmarkChips", "Bookmark labels", new SettingHelp("Show your bookmarks as labels on the spectrum.",
                "Each saved bookmark shows its name above its frequency.",
                "You can see and click your favourite stations right on the spectrum.",
                "Turn it off when many bookmarks crowd the display."), c.BookmarkChips, d.BookmarkChips),
            ("crosshair", "Crosshair", new SettingHelp("Show a crosshair that follows the mouse with its frequency.",
                "Lines follow the mouse pointer over the display, with the frequency under it.",
                "You can read exact frequencies before you click to tune.",
                "Turn it off if the lines distract you."), c.Crosshair, d.Crosshair),
        ];
        foreach ((string key, string label, SettingHelp help, bool value, bool def) in effects)
        {
            Add(s, v, key, "Effects", label, SettingType.Bool, Tier.Advanced, Json(value), Json(def), help);
        }

        Add(s, v, "stationNames", "Labels", "Name stations from your lists", SettingType.Bool, Tier.Advanced, Json(c.StationNames), Json(d.StationNames),
            new SettingHelp(
                "Shows a bookmark's name beside the frequency when the station sends no name of its own.",
                "Many stations, and every walkie-talkie or ship channel, send no name. When you are tuned to a frequency in one of your bookmark lists, ZeeSDR shows that bookmark's name instead. A name the station sends by RDS always wins.",
                "On: a bookmark you are tuned to names the station beside the frequency. Off: only names sent by the station show.",
                "Leave it on. Turn it off if your lists have names you don't want to see there."));

        Add(s, v, "spectrumAveraging", "Spectrum", "Spectrum smoothing", SettingType.Float, Tier.Advanced, Json(c.SpectrumAveraging), Json(d.SpectrumAveraging),
            new SettingHelp(
                "Smooths the spectrum line over time. Higher is calmer but slower to react.",
                "Each new spectrum line is blended with the previous ones.",
                "Higher values hide flicker and make weak steady signals easier to see, but changes show up later.",
                "Raise it if the line jumps around too much; lower it to see quick changes."),
            min: 0, max: 0.95, step: 0.05);
        Add(s, v, "peakHoldDecay", "Spectrum", "Peak hold fall rate", SettingType.Float, Tier.Advanced, Json(c.PeakHoldDecay), Json(d.PeakHoldDecay),
            new SettingHelp(
                "How quickly the peak hold line falls back down.",
                "The peak hold line drops by this many dB every second after a signal ends.",
                "Lower values keep the marks of past signals longer; higher values clear them sooner.",
                "Lower it to catch rare bursts; raise it if old peaks clutter the graph."),
            unit: "dB/s", min: 0, max: 200, step: 1);
        Add(s, v, "maxFps", "Performance", "Frame rate limit", SettingType.Enum, Tier.Advanced, Json(c.MaxFps), Json(d.MaxFps),
            new SettingHelp(
                "Limits how often the display redraws. A lower rate saves power.",
                "The waterfall and spectrum redraw up to this many times per second. Match the display uses your screen's rate.",
                "A lower rate uses less power and graphics work; motion looks a little less smooth.",
                "Pick 30 or 60 on a laptop on battery or a slow computer."),
            options: [new("0", "Match the display", ""), new("30", "30 fps", ""), new("60", "60 fps", ""), new("90", "90 fps", ""),
                new("120", "120 fps", ""), new("144", "144 fps", "")]);
        Add(s, v, "theme", "Appearance", "Theme", SettingType.Enum, Tier.Advanced, Json(c.Theme), Json(d.Theme),
            new SettingHelp(
                "Light or dark appearance. Light is the default; Same as Windows follows your Windows setting.",
                "Changes the colours of the window, toolbar and panels, and the frame around the waterfall.",
                "Only the look changes.",
                "Pick the one that is easiest on your eyes."),
            options: [new("system", "Same as Windows", ""), new("dark", "Dark", ""), new("light", "Light", "")]);
        Add(s, v, "wheelMode", "Mouse", "Mouse wheel on the waterfall", SettingType.Enum, Tier.Advanced, Json(c.WheelMode), Json(d.WheelMode),
            new SettingHelp(
                "What the mouse wheel does over the waterfall and spectrum: tune the radio or zoom in and out.",
                "Tune: each notch of the wheel moves the selected receiver by one tuning step (up tunes higher); hold Ctrl to zoom. Zoom: the wheel zooms around the pointer; hold Ctrl to tune.",
                "Only the mouse wheel changes; dragging, clicking and the keyboard work as before.",
                "Keep Tune to step through channels with the wheel. Pick Zoom if you are used to other SDR programs that zoom with the wheel."),
            options: [new("tune", "Tune", ""), new("zoom", "Zoom", "")]);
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
