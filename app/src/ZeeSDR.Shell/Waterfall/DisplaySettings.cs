// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Waterfall;

/// <summary>
/// The renderer's display settings (mirrors <c>zsr_display_settings</c>). <see cref="Features"/> uses the
/// <c>ZSR_FEAT_*</c> bit values (GLOW 0x001 … CROSSHAIR 0x200). The defaults equal <c>zsr_display_defaults</c>:
/// palette 0, auto-levels on, −110/−30 dB, contrast 1, PEAK (0), split 0.3, features 0x3E7, averaging 0.3,
/// decay 10 dB/s, max_fps 0, theme DARK (0).
/// </summary>
public sealed record DisplaySettings(int Palette, bool AutoLevels, float MinDb, float MaxDb, float Contrast,
    int Reduction, float Split, uint Features, float SpectrumAveraging, float PeakHoldDecayDbS, int MaxFps, int Theme);
