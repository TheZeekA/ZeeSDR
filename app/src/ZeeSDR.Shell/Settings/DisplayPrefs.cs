// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Settings;

/// <summary>
/// The user's display preferences (one property per <c>app.display</c> key). The defaults equal the renderer's
/// (<c>zsr_display_defaults</c>). Values read from disk are untrusted: call <see cref="Clamped"/>.
/// </summary>
/// <remarks>
/// Treat an instance as immutable and change it with <c>with</c>. The properties have setters only for the JSON reader:
/// the source generator sets every <c>init</c> property in its object initialiser, so a key missing from an older
/// <c>shell.json</c> loaded as zero or false instead of its default (P15). Never set a property of <see cref="Default"/>.
/// </remarks>
public sealed record DisplayPrefs
{
    /// <summary>The values <see cref="MaxFps"/> accepts.</summary>
    public static IReadOnlyList<string> MaxFpsChoices { get; } = ["0", "30", "60", "90", "120", "144"];

    public static IReadOnlyList<string> ReductionChoices { get; } = ["peak", "average"];

    public static IReadOnlyList<string> ThemeChoices { get; } = ["system", "dark", "light"];

    /// <summary>The values <see cref="WheelMode"/> accepts: the plain mouse wheel over the waterfall tunes (Ctrl+wheel zooms), or zooms.</summary>
    public static IReadOnlyList<string> WheelModeChoices { get; } = ["tune", "zoom"];

    public static DisplayPrefs Default { get; } = new();

    public string Palette { get; set; } = "Aurora";

    public bool AutoLevels { get; set; } = true;

    public string BandPlan { get; set; } = "General";

    public double MinDb { get; set; } = -110;

    public double MaxDb { get; set; } = -30;

    public double Contrast { get; set; } = 1;

    public string Reduction { get; set; } = "peak";

    public double SpectrumHeight { get; set; } = 0.3;

    public bool Glow { get; set; } = true;

    public bool Fill { get; set; } = true;

    public bool PeakHold { get; set; } = true;

    public bool Persistence { get; set; }

    public bool Bloom { get; set; }

    public bool TimeTicks { get; set; } = true;

    public bool Vignette { get; set; } = true;

    public bool BandStrip { get; set; } = true;

    public bool BookmarkChips { get; set; } = true;

    public bool Crosshair { get; set; } = true;

    /// <summary>Name the tuned station from your bookmark lists when it sends no RDS name (Phase 3a P3).</summary>
    public bool StationNames { get; set; } = true;

    public double SpectrumAveraging { get; set; } = 0.3;

    public double PeakHoldDecay { get; set; } = 10;

    public string MaxFps { get; set; } = "0";

    /// <summary>"light" for a new profile (owner decision); "system" and "dark" stay choices. A saved value is never changed.</summary>
    public string Theme { get; set; } = "light";

    /// <summary>What the plain mouse wheel does over the waterfall: "tune" (Ctrl+wheel zooms) or "zoom" (Ctrl+wheel tunes).</summary>
    public string WheelMode { get; set; } = "tune";

    /// <summary>A copy with every number inside its range (non-finite becomes the default) and every unknown choice reset.</summary>
    public DisplayPrefs Clamped()
    {
        double min = Num(MinDb, AppDisplaySchema.MinDbLowest, AppDisplaySchema.MinDbHighest, Default.MinDb);
        double max = Num(MaxDb, AppDisplaySchema.MaxDbLowest, AppDisplaySchema.MaxDbHighest, Default.MaxDb);
        if (min >= max)
        {
            min = Default.MinDb;
            max = Default.MaxDb;
        }

        return this with
        {
            Palette = string.IsNullOrWhiteSpace(Palette) ? Default.Palette : Palette,
            BandPlan = string.IsNullOrWhiteSpace(BandPlan) ? Default.BandPlan : BandPlan,
            MinDb = min,
            MaxDb = max,
            Contrast = Num(Contrast, 0.25, 4, Default.Contrast),
            Reduction = Pick(Reduction, ReductionChoices, Default.Reduction),
            SpectrumHeight = Num(SpectrumHeight, 0, 0.8, Default.SpectrumHeight),
            SpectrumAveraging = Num(SpectrumAveraging, 0, 0.95, Default.SpectrumAveraging),
            PeakHoldDecay = Num(PeakHoldDecay, 0, 200, Default.PeakHoldDecay),
            MaxFps = Pick(MaxFps, MaxFpsChoices, Default.MaxFps),
            Theme = Pick(Theme, ThemeChoices, Default.Theme),
            WheelMode = Pick(WheelMode, WheelModeChoices, Default.WheelMode),
        };
    }

    private static double Num(double v, double lo, double hi, double fallback) =>
        double.IsFinite(v) ? Math.Clamp(v, lo, hi) : fallback;

    private static string Pick(string? v, IReadOnlyList<string> allowed, string fallback) =>
        v is not null && allowed.Contains(v) ? v : fallback;
}
