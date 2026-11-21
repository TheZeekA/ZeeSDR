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

    /// <summary>
    /// A fixed chip label for a VFO (Phase 4a I2: a decoder's "Pager"), kept and applied whenever that VFO appears, until
    /// it is set to null. It wins over the label the VFO's mode would give.
    /// </summary>
    void SetVfoLabel(string vfo, string? label);

    /// <summary>
    /// What the plain mouse wheel does over the waterfall (renderer ABI 3): false tunes the selected receiver by its step
    /// (Ctrl+wheel zooms), true zooms (Ctrl+wheel tunes). Kept and applied again when the renderer is replaced.
    /// </summary>
    void SetWheelZoom(bool zoom);

    /// <summary>
    /// The selected receiver's wheel step in Hz (0 = none; renderer ABI 3, beta.6): the renderer shows the VFO at once on
    /// the same grid the shell tunes to, before the engine answers. Kept and applied again on a new renderer.
    /// </summary>
    void SetWheelStep(double stepHz);

    /// <summary>
    /// Whether view changes the shell asks for (zoom to the whole band, the engine's view changes) glide (true, the default)
    /// or jump (false, when Windows animations are off). Kept and applied again on a new renderer; drag inertia is the renderer's own.
    /// </summary>
    void SetAnimateViews(bool animate);
}
