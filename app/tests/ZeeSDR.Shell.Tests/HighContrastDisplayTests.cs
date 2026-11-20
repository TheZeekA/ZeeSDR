// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class HighContrastDisplayTests
{
    private const uint Glow = 0x001, Fill = 0x002, Persistence = 0x008, Bloom = 0x010, Vignette = 0x040,
        BandStrip = 0x080, Bookmarks = 0x100, Crosshair = 0x200;

    private static readonly DisplaySettings User = new(Palette: 3, AutoLevels: false, MinDb: -95f, MaxDb: -20f, Contrast: 1.4f,
        Reduction: 1, Split: 0.4f, Features: 0x3FF, SpectrumAveraging: 0.5f, PeakHoldDecayDbS: 6f, MaxFps: 30, Theme: 1);

    [TestMethod]
    public void MapsToReadableDisplay()
    {
        DisplaySettings dark = HighContrastDisplay.Apply(User, HcColors.TestBlack, 5);
        Assert.AreEqual(0, dark.Theme, "a black Window is DARK");
        Assert.AreEqual(5, dark.Palette, "Grayscale");
        Assert.AreEqual(0u, dark.Features & (Glow | Bloom | Vignette | Fill | Persistence));
        Assert.AreEqual(BandStrip | Bookmarks | Crosshair, dark.Features & (BandStrip | Bookmarks | Crosshair), "the user's labels stay");
        Assert.IsFalse(dark.AutoLevels);
        Assert.AreEqual(-95f, dark.MinDb);
        Assert.AreEqual(-20f, dark.MaxDb);
        Assert.AreEqual(1.4f, dark.Contrast);

        DisplaySettings light = HighContrastDisplay.Apply(User with { Theme = 0 }, new HcColors("#FFFFFF", "#000000", "#37006E", "#600000"), 5);
        Assert.AreEqual(1, light.Theme, "a white Window is LIGHT");
    }

    [TestMethod]
    public void KeepsTheUsersOffFeaturesOff()
    {
        DisplaySettings s = HighContrastDisplay.Apply(User with { Features = BandStrip }, HcColors.TestBlack, 5);
        Assert.AreEqual(BandStrip, s.Features, "it only removes");
    }

    [TestMethod]
    public void DoesNotChangeTheUserSettings()
    {
        DisplaySettings before = User with { };
        DisplaySettings mapped = HighContrastDisplay.Apply(User, HcColors.TestBlack, 5);
        Assert.AreNotSame(User, mapped);
        Assert.AreEqual(before, User);
        Assert.AreEqual(3, User.Palette);
    }

    [TestMethod]
    public void UnknownGrayscaleFallsBackToTheFirstPalette()
    {
        Assert.AreEqual(0, HighContrastDisplay.Apply(User, HcColors.TestBlack, -1).Palette);
    }

    [TestMethod]
    public void ChipColorsFromSystem()
    {
        var c = new HcColors("#000000", "#FFFFFF", "#1AEBFF", "#FFFF00");
        Assert.AreEqual("#1AEBFF", c.ChipColor(true));
        Assert.AreEqual("#FFFF00", c.ChipColor(false));
        Assert.AreEqual("#FFFFFF", c.BookmarkChipColor);
    }

    [TestMethod]
    public void LuminanceOfBadTextIsDark()
    {
        Assert.AreEqual(0, HighContrastDisplay.Luminance("nonsense"));
        Assert.AreEqual(1, HighContrastDisplay.Luminance("#FFFFFF"), 1e-9);
    }
}
