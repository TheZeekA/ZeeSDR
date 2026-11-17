// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Native.Interop;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Native.Render;

/// <summary>Converts between the shell's <see cref="DisplaySettings"/> and <c>zsr_display_settings</c>.</summary>
public static unsafe class DisplayMapping
{
    /// <summary>The native struct for <paramref name="s"/>, with StructSize set. Validation is the renderer's.</summary>
    public static ZsrDisplaySettings ToNative(DisplaySettings s)
    {
        ArgumentNullException.ThrowIfNull(s);
        return new ZsrDisplaySettings
        {
            StructSize = (uint)sizeof(ZsrDisplaySettings),
            Palette = s.Palette,
            AutoLevels = s.AutoLevels ? 1 : 0,
            MinDb = s.MinDb,
            MaxDb = s.MaxDb,
            Contrast = s.Contrast,
            Reduction = s.Reduction,
            Split = s.Split,
            Features = s.Features,
            SpectrumAveraging = s.SpectrumAveraging,
            PeakHoldDecayDbS = s.PeakHoldDecayDbS,
            MaxFps = s.MaxFps,
            Theme = s.Theme,
        };
    }

    /// <summary>The shell record for a native struct.</summary>
    public static DisplaySettings FromNative(in ZsrDisplaySettings n) =>
        new(n.Palette, n.AutoLevels != 0, n.MinDb, n.MaxDb, n.Contrast, n.Reduction, n.Split, n.Features,
            n.SpectrumAveraging, n.PeakHoldDecayDbS, n.MaxFps, n.Theme);

    /// <summary>The renderer's defaults (<c>zsr_display_defaults</c>).</summary>
    public static DisplaySettings Defaults()
    {
        var n = new ZsrDisplaySettings { StructSize = (uint)sizeof(ZsrDisplaySettings) };
        ZsrStatus st = ZsrApi.zsr_display_defaults(ref n);
        if (st != ZsrStatus.Ok)
        {
            throw new RendererException(st, "zsr_display_defaults: " + NativeJson.LastZsrError());
        }

        return FromNative(n);
    }
}
