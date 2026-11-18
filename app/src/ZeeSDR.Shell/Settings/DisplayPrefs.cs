// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Settings;

/// <summary>
/// The user's display preferences (one property per <c>app.display</c> key). The defaults equal the renderer's
/// (<c>zsr_display_defaults</c>). Values read from disk are untrusted: call <see cref="Clamped"/>.
/// </summary>
public sealed record DisplayPrefs
{
    /// <summary>The values <see cref="MaxFps"/> accepts.</summary>
    public static IReadOnlyList<string> MaxFpsChoices { get; } = ["0", "30", "60", "90", "120", "144"];

    public static IReadOnlyList<string> ReductionChoices { get; } = ["peak", "average"];

    public static IReadOnlyList<string> ThemeChoices { get; } = ["system", "dark", "light"];

    public static DisplayPrefs Default { get; } = new();

    public string Palette { get; init; } = "Aurora";

    public bool AutoLevels { get; init; } = true;

    public string BandPlan { get; init; } = "General";

    public double MinDb { get; init; } = -110;

    public double MaxDb { get; init; } = -30;

    public double Contrast { get; init; } = 1;

    public string Reduction { get; init; } = "peak";

    public double SpectrumHeight { get; init; } = 0.3;

    public bool Glow { get; init; } = true;

    public bool Fill { get; init; } = true;

    public bool PeakHold { get; init; } = true;

    public bool Persistence { get; init; }

    public bool Bloom { get; init; }

    public bool TimeTicks { get; init; } = true;

    public bool Vignette { get; init; } = true;

    public bool BandStrip { get; init; } = true;

    public bool BookmarkChips { get; init; } = true;

    public bool Crosshair { get; init; } = true;

    public double SpectrumAveraging { get; init; } = 0.3;

    public double PeakHoldDecay { get; init; } = 10;

    public string MaxFps { get; init; } = "0";

    public string Theme { get; init; } = "system";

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
        };
    }

    private static double Num(double v, double lo, double hi, double fallback) =>
        double.IsFinite(v) ? Math.Clamp(v, lo, hi) : fallback;

    private static string Pick(string? v, IReadOnlyList<string> allowed, string fallback) =>
        v is not null && allowed.Contains(v) ? v : fallback;
}
