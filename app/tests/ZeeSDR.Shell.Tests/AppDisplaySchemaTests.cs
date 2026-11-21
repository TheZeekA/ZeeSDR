// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class AppDisplaySchemaTests
{
    private static readonly string[] Palettes = ["Aurora", "Ember", "Ocean"];
    private static readonly string[] Plans = ["General", "Amateur"];

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void LintsClean()
    {
        (IReadOnlyList<SettingDescriptor> settings, IReadOnlyDictionary<string, JsonElement> values) = AppDisplaySchema.Build(Palettes, Plans, DisplayPrefs.Default);
        Assert.IsEmpty(SchemaLint.Check(settings), string.Join("; ", SchemaLint.Check(settings)));
        Assert.HasCount(24, settings);
        SettingDescriptor names = settings.Single(s => s.Id.Key == "stationNames");
        Assert.AreEqual(Tier.Advanced, names.Tier);
        Assert.AreEqual("Labels", names.Group);
        Assert.AreEqual(SettingType.Bool, names.Type);
        Assert.IsTrue(values["stationNames"].GetBoolean(), "on by default");
        Assert.IsFalse(AppDisplaySchema.Build(Palettes, Plans, DisplayPrefs.Default with { StationNames = false }).Values["stationNames"].GetBoolean());
        Assert.IsTrue(settings.All(s => s.Id.Owner == "app.display"));
        Assert.AreEqual("Aurora", values["palette"].GetString());
        Assert.IsTrue(values["autoLevels"].GetBoolean());
        Assert.AreEqual(Tier.Advanced, settings.Single(s => s.Id.Key == "bandPlan").Tier);
        Assert.AreEqual(Tier.Advanced, settings.Single(s => s.Id.Key == "theme").Tier);
        Assert.AreEqual("None,General,Amateur", string.Join(",", settings.Single(s => s.Id.Key == "bandPlan").Options.Select(o => o.Value)));
        Assert.AreEqual("Match the display", settings.Single(s => s.Id.Key == "maxFps").Options[0].Label);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void WheelModeTuneByDefault()
    {
        // The owner: the mouse wheel over the waterfall tunes; Ctrl+wheel zooms. The setting swaps them.
        (IReadOnlyList<SettingDescriptor> settings, IReadOnlyDictionary<string, JsonElement> values) = AppDisplaySchema.Build(Palettes, Plans, DisplayPrefs.Default);
        SettingDescriptor w = settings.Single(s => s.Id.Key == "wheelMode");
        Assert.AreEqual(SettingType.Enum, w.Type);
        Assert.AreEqual(Tier.Advanced, w.Tier);
        Assert.AreEqual("Mouse wheel on the waterfall", w.Label);
        CollectionAssert.AreEqual((string[])["tune", "zoom"], w.Options.Select(o => o.Value).ToArray());
        CollectionAssert.AreEqual((string[])["Tune", "Zoom"], w.Options.Select(o => o.Label).ToArray());
        Assert.AreEqual("tune", values["wheelMode"].GetString());
        Assert.AreEqual("tune", w.Default.GetString());
        Assert.AreEqual("zoom", (DisplayPrefs.Default with { WheelMode = "zoom" }).Clamped().WheelMode);
        Assert.AreEqual("tune", (DisplayPrefs.Default with { WheelMode = "sideways" }).Clamped().WheelMode, "an unknown choice is reset");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void MinMaxHiddenWhileAutoLevels()
    {
        (IReadOnlyList<SettingDescriptor> on, _) = AppDisplaySchema.Build(Palettes, Plans, DisplayPrefs.Default);
        Assert.IsFalse(on.Single(s => s.Id.Key == "minDb").Visible);
        Assert.IsFalse(on.Single(s => s.Id.Key == "maxDb").Visible);
        (IReadOnlyList<SettingDescriptor> off, _) = AppDisplaySchema.Build(Palettes, Plans, DisplayPrefs.Default with { AutoLevels = false });
        Assert.IsTrue(off.Single(s => s.Id.Key == "minDb").Visible);
        Assert.IsTrue(off.Single(s => s.Id.Key == "maxDb").Visible);
        Assert.IsTrue(off.Single(s => s.Id.Key == "palette").Visible);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void BatteryClearsBloom()
    {
        DisplayPrefs p = DisplayPrefs.Default with { Bloom = true };
        Assert.AreNotEqual(0u, AppDisplaySchema.ToDisplaySettings(p, Palettes, onBattery: false, lightTheme: false).Features & 0x010u);
        Assert.AreEqual(0u, AppDisplaySchema.ToDisplaySettings(p, Palettes, onBattery: true, lightTheme: false).Features & 0x010u);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void DefaultsEqualRendererDefaultsExceptTheLightTheme()
    {
        var expected = new DisplaySettings(0, true, -110f, -30f, 1f, 0, 0.3f, 0x3E7u, 0.3f, 10f, 0, 1); // theme 1: a new profile is light
        Assert.AreEqual(expected, AppDisplaySchema.ToDisplaySettings(DisplayPrefs.Default, Palettes, onBattery: false, lightTheme: false));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void MapsOddInputs()
    {
        DisplaySettings s = AppDisplaySchema.ToDisplaySettings(
            DisplayPrefs.Default with { Palette = "Gone", SpectrumHeight = 0.05, Theme = "system", Reduction = "average", MaxFps = "60" },
            Palettes, onBattery: false, lightTheme: true);
        Assert.AreEqual(0, s.Palette);
        Assert.AreEqual(0.1f, s.Split);
        Assert.AreEqual(1, s.Theme);
        Assert.AreEqual(1, s.Reduction);
        Assert.AreEqual(60, s.MaxFps);
        Assert.AreEqual(2, AppDisplaySchema.ToDisplaySettings(DisplayPrefs.Default with { Palette = "Ocean" }, Palettes, false, false).Palette);
        Assert.AreEqual(0f, AppDisplaySchema.ToDisplaySettings(DisplayPrefs.Default with { SpectrumHeight = 0 }, Palettes, false, false).Split);
        Assert.AreEqual(0.8f, AppDisplaySchema.ToDisplaySettings(DisplayPrefs.Default with { SpectrumHeight = 5 }, Palettes, false, false).Split);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NewProfilesAreLightAndDarkAndSystemStayChoices()
    {
        Assert.AreEqual("light", DisplayPrefs.Default.Theme);
        Assert.AreEqual("light", new DisplayPrefs().Theme);
        // Windows being dark does not make a light-default profile dark.
        Assert.AreEqual(1, AppDisplaySchema.ToDisplaySettings(DisplayPrefs.Default, Palettes, false, lightTheme: false).Theme);
        Assert.AreEqual(0, AppDisplaySchema.ToDisplaySettings(DisplayPrefs.Default with { Theme = "dark" }, Palettes, false, true).Theme);
        Assert.AreEqual(0, AppDisplaySchema.ToDisplaySettings(DisplayPrefs.Default with { Theme = "system" }, Palettes, false, false).Theme);
        CollectionAssert.AreEqual((string[])["system", "dark", "light"], DisplayPrefs.ThemeChoices.ToArray());
        Assert.AreEqual("system", (DisplayPrefs.Default with { Theme = "system" }).Clamped().Theme, "a saved choice is kept");
        Assert.AreEqual("dark", (DisplayPrefs.Default with { Theme = "dark" }).Clamped().Theme);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ClampedFixesUntrustedValues()
    {
        DisplayPrefs c = (DisplayPrefs.Default with { Contrast = 1e9, MinDb = double.NaN, MaxFps = "7", Theme = "neon", Reduction = "x", Palette = "" }).Clamped();
        Assert.AreEqual(4, c.Contrast);
        Assert.AreEqual(-110, c.MinDb);
        Assert.AreEqual("0", c.MaxFps);
        Assert.AreEqual("light", c.Theme, "an unknown theme falls back to the default, light");
        Assert.AreEqual("peak", c.Reduction);
        Assert.AreEqual("Aurora", c.Palette);
        DisplayPrefs inverted = (DisplayPrefs.Default with { MinDb = -10, MaxDb = -50 }).Clamped();
        Assert.IsLessThan(inverted.MaxDb, inverted.MinDb);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SchemaLintFlagsMissingHelp()
    {
        SettingDescriptor d = TierFilterTests.Get("Radio", "volume");
        Assert.IsEmpty(SchemaLint.Check([d]));
        Assert.IsNotEmpty(SchemaLint.Check([d with { Help = SettingHelp.Empty }]));
        Assert.IsNotEmpty(SchemaLint.Check([d with { Help = d.Help with { Effect = "" } }]));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RealEngineSchemaHasNoProblems()
    {
        IReadOnlyList<string> problems = SchemaLint.Check(TierFilterTests.Fixture());
        Assert.IsEmpty(problems, string.Join("; ", problems));
    }
}
