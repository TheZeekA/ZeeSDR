// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Engine;

namespace ZeeSDR.Shell.Waterfall;

/// <summary>The spectrum and waterfall display, as the view-models see it. Called on the UI thread.</summary>
public interface IWaterfall
{
    /// <summary>The built-in palettes followed by the imported ones, in index order.</summary>
    IReadOnlyList<string> PaletteNames { get; }

    /// <summary>Validates the settings through the renderer; on refusal it logs and keeps the previous settings.</summary>
    void ApplyDisplay(DisplaySettings s);

    /// <summary>The bookmark chips drawn on the spectrum (at most 4096; the first is placed first).</summary>
    void SetBookmarks(IReadOnlyList<WaterfallBookmark> shown);

    /// <summary>The SDR++ band-plan JSON drawn in the band strip; null clears it.</summary>
    void SetBandPlan(string? bandPlanJson);

    /// <summary>Imports a palette (JSON). Returns its new index, or -1 (logged) on refusal.</summary>
    int ImportPalette(string json);

    /// <summary>Writes the current frame as a PNG. Runs off the UI thread.</summary>
    Task<EngineResult> SnapshotAsync(string pngPath);

    /// <summary>Zooms out to the full band.</summary>
    void ResetView();
}
