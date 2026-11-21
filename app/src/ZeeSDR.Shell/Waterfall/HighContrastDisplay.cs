// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;

namespace ZeeSDR.Shell.Waterfall;

/// <summary>
/// The system's high-contrast colours as <c>#RRGGBB</c> text (Windows <c>COLOR_WINDOW</c>, <c>COLOR_WINDOWTEXT</c>,
/// <c>COLOR_HIGHLIGHT</c>, <c>COLOR_HOTLIGHT</c>).
/// </summary>
public sealed record HcColors(string Window, string WindowText, string Highlight, string HotTrack)
{
    /// <summary>Black on white-ish stand-in for the first high-contrast theme, for the <c>--high-contrast-test</c> switch.</summary>
    public static HcColors TestBlack { get; } = new("#000000", "#FFFFFF", "#1AEBFF", "#FFFF00");

    /// <summary>A signal chip: Highlight while heard, HotTrack while not.</summary>
    public string ChipColor(bool active) => active ? Highlight : HotTrack;

    /// <summary>A bookmark chip: the text colour, so a bookmark never looks like a found signal.</summary>
    public string BookmarkChipColor => WindowText;
}

/// <summary>
/// The Windows high-contrast mapping onto the renderer's existing display settings (5a P3; the renderer is not
/// changed, so VFO accents and text colours stay its own until 5b): the theme follows the background's luminance, the
/// palette is Grayscale, and the effects that blur contrast are off.
/// </summary>
public static class HighContrastDisplay
{
    private const uint FeatGlow = 0x001, FeatFill = 0x002, FeatPersistence = 0x008, FeatBloom = 0x010, FeatVignette = 0x040;

    /// <summary>The settings the renderer gets in high contrast; <paramref name="user"/> is not changed.</summary>
    public static DisplaySettings Apply(DisplaySettings user, HcColors c, int grayscalePaletteIndex)
    {
        ArgumentNullException.ThrowIfNull(user);
        ArgumentNullException.ThrowIfNull(c);
        return user with
        {
            Theme = Luminance(c.Window) >= 0.5 ? 1 : 0,
            Palette = Math.Max(0, grayscalePaletteIndex),
            Features = user.Features & ~(FeatGlow | FeatBloom | FeatVignette | FeatFill | FeatPersistence),
        };
    }

    /// <summary>The relative luminance (0..1) of a <c>#RRGGBB</c> colour; 0 (black) for anything unreadable.</summary>
    public static double Luminance(string hex)
    {
        if (hex is { Length: 7 } && hex[0] == '#'
            && int.TryParse(hex.AsSpan(1), NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out int v))
        {
            double r = (v >> 16 & 0xFF) / 255.0, g = (v >> 8 & 0xFF) / 255.0, b = (v & 0xFF) / 255.0;
            return (0.2126 * r) + (0.7152 * g) + (0.0722 * b);
        }

        return 0;
    }
}
