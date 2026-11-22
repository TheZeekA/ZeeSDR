// SPDX-License-Identifier: GPL-3.0-or-later
using System.Reflection;
using System.Text.Json;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Onboarding;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class HelpPackTests
{
    internal static readonly string[] Palettes = ["Aurora", "Ember"];
    internal static readonly string[] Plans = ["General", "Amateur"];

    private static IEnumerable<(string Name, string Value)> Consts(Type t) =>
        t.GetFields(BindingFlags.Public | BindingFlags.Static)
            .Where(f => f.IsLiteral && f.FieldType == typeof(string))
            .Select(f => (f.Name, (string)f.GetRawConstantValue()!));

    internal static JsonElement Num(double x) => JsonDocument.Parse(x.ToString(System.Globalization.CultureInfo.InvariantCulture)).RootElement.Clone();

    internal static JsonElement Str(string s) => JsonDocument.Parse("\"" + s + "\"").RootElement.Clone();

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EmbeddedParses()
    {
        HelpPack p = HelpPack.Embedded;
        Assert.IsNotNull(p);
        Assert.AreSame(p, HelpPack.Embedded, "parsed once");
        Assert.IsFalse(string.IsNullOrWhiteSpace(p.Toolbar(ToolbarHelpIds.Start).Short));
        Assert.IsNull(p.Override(new SettingId("Radio", "volume")), "no overrides in 1d");
        Assert.ThrowsExactly<KeyNotFoundException>(() => p.Text("no.such.key"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EmbeddedHasEveryKey()
    {
        HelpPack p = HelpPack.Embedded;
        var missing = new List<string>();
        foreach ((string name, string key) in Consts(typeof(HelpKeys)))
        {
            try
            {
                if (name.EndsWith("Steps", StringComparison.Ordinal))
                {
                    IReadOnlyList<string> lines = p.Lines(key);
                    if (lines.Count == 0 || lines.Any(string.IsNullOrWhiteSpace))
                    {
                        missing.Add($"{name} ({key}): empty lines");
                    }
                }
                else if (string.IsNullOrWhiteSpace(p.Text(key)))
                {
                    missing.Add($"{name} ({key}): empty text");
                }
            }
            catch (KeyNotFoundException)
            {
                missing.Add($"{name} ({key}): missing");
            }
        }

        foreach ((string name, string id) in Consts(typeof(ToolbarHelpIds)))
        {
            try
            {
                SettingHelp h = p.Toolbar(id);
                if (string.IsNullOrWhiteSpace(h.Short) || string.IsNullOrWhiteSpace(h.Detail) || string.IsNullOrWhiteSpace(h.Effect)
                    || string.IsNullOrWhiteSpace(h.WhenToChange))
                {
                    missing.Add($"toolbar {name} ({id}): incomplete");
                }
            }
            catch (KeyNotFoundException)
            {
                missing.Add($"toolbar {name} ({id}): missing");
            }
        }

        foreach ((string name, string id) in Consts(typeof(TipIds)))
        {
            try
            {
                TipText t = p.Tip(id);
                if (string.IsNullOrWhiteSpace(t.Title) || string.IsNullOrWhiteSpace(t.Text))
                {
                    missing.Add($"tip {name} ({id}): empty");
                }
            }
            catch (KeyNotFoundException)
            {
                missing.Add($"tip {name} ({id}): missing");
            }
        }

        Assert.IsGreaterThanOrEqualTo(35, Consts(typeof(HelpKeys)).Count(), "the HelpKeys of the plan");
        Assert.IsEmpty(missing, string.Join("; ", missing));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SpecCopyVerbatim()
    {
        HelpPack p = HelpPack.Embedded;
        Assert.AreEqual("Signal is clipping — try lowering Gain", p.Text(HelpKeys.CoachOverload));
        Assert.AreEqual("Squelch is muting everything — lower it", p.Text(HelpKeys.CoachSquelch));
        Assert.AreEqual("Click a bright line to tune to it.", p.Tip(TipIds.Tune).Text);
        Assert.AreEqual("coach.overload", HelpKeys.CoachOverload);
        Assert.AreEqual("Custom", p.Text(HelpKeys.PresetCustom));
        Assert.AreEqual("Just explore", p.Text(HelpKeys.PresetJustExplore));
        Assert.AreEqual("What are you listening to?", p.Text(HelpKeys.PresetPlaceholder));
        Assert.AreEqual("In the settings panel: ", p.Text(HelpKeys.TipFallbackPrefix));
        Assert.AreEqual("Tips will show again.", p.Text(HelpKeys.TipsReset));
        Assert.AreEqual("You chose not to allow it. Nothing changed.", p.Text(HelpKeys.DriverDeclined));
        Assert.AreEqual("Another driver install is still running.", p.Text(HelpKeys.DriverAlreadyRunning));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void DriverCopyPinned()
    {
        HelpPack p = HelpPack.Embedded;
        Assert.Contains("Windows will ask", p.Text(HelpKeys.DriverExplain));
        Assert.Contains("{device}", p.Text(HelpKeys.DriverExplain));
        Assert.IsTrue(p.Lines(HelpKeys.DriverZadigSteps).Any(l => l.Contains("Zadig", StringComparison.Ordinal)));
        foreach (string key in new[] { HelpKeys.DriverFailed, HelpKeys.DriverNoInboxDriver, HelpKeys.DriverTimedOut, HelpKeys.DriverAlreadyRunning })
        {
            Assert.DoesNotContain("Nothing changed", p.Text(key), key);
        }

        Assert.AreEqual("Windows couldn't finish; your device may need the steps below.", p.Text(HelpKeys.DriverFailed));
        Assert.AreEqual("Windows couldn't finish; your device may need the steps below.", p.Text(HelpKeys.DriverNoInboxDriver));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RejectsWrongSchema()
    {
        Assert.ThrowsExactly<HelpPackException>(() => HelpPack.Parse("""{"schema":"x"}"""));
        Assert.ThrowsExactly<HelpPackException>(() => HelpPack.Parse("""{"text":{}}"""));
        Assert.ThrowsExactly<HelpPackException>(() => HelpPack.Parse("""{"schema":"zeesdr-help/1","extra":1}"""));
        Assert.ThrowsExactly<HelpPackException>(() => HelpPack.Parse("""{"schema":"zeesdr-help/1","text":{"a":1}}"""));
        Assert.ThrowsExactly<HelpPackException>(() => HelpPack.Parse("not json"));
        Assert.ThrowsExactly<HelpPackException>(() => HelpPack.Parse(
            """{"schema":"zeesdr-help/1","valueHints":{"a/b":[{"below":null,"text":"x"},{"below":1,"text":"y"}]}}"""));
        string deep = """{"schema":"zeesdr-help/1","settings":""" + new string('[', 40) + new string(']', 40) + "}";
        Assert.ThrowsExactly<HelpPackException>(() => HelpPack.Parse(deep));
        Assert.IsNotNull(HelpPack.Parse("""{"schema":"zeesdr-help/1"}"""));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SourceWildcardHints()
    {
        HelpPack p = HelpPack.Embedded;
        IReadOnlyList<ValueHint> tcp = p.ValueHints(new SettingId("source.RTL-TCP", "gain"));
        IReadOnlyList<ValueHint> sdr = p.ValueHints(new SettingId("source.RTL-SDR", "gain"));
        Assert.IsNotEmpty(tcp);
        CollectionAssert.AreEqual(sdr.ToList(), tcp.ToList());
        Assert.IsEmpty(p.ValueHints(new SettingId("Radio", "gain")), "the wildcard applies to source owners only");
        Assert.IsEmpty(p.ValueHints(new SettingId("Radio", "mode")));
    }
}

[TestClass]
public class HelpResolverTests
{
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void OverrideFieldWins()
    {
        HelpPack pack = HelpPack.Parse("""{"schema":"zeesdr-help/1","settings":{"Radio/volume":{"short":"Loudness."}}}""");
        SettingDescriptor d = TierFilterTests.Get("Radio", "volume");
        SettingHelp h = HelpResolver.Resolve(d, pack);
        Assert.AreEqual("Loudness.", h.Short);
        Assert.AreEqual(d.Help.Detail, h.Detail, "an empty override field keeps the descriptor's");
        Assert.AreEqual(d.Help.Effect, h.Effect);
        Assert.AreEqual(d.Help.WhenToChange, h.WhenToChange);
        Assert.AreEqual(d.Help, HelpResolver.Resolve(d, HelpPack.Embedded));
    }
}

[TestClass]
public class ValueMeaningTests
{
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EnumUsesOptionHelp()
    {
        SettingDescriptor d = TierFilterTests.Get("core", "fft.window");
        string expected = d.Options.Single(o => o.Value == "nuttall").Help;
        Assert.IsFalse(string.IsNullOrEmpty(expected));
        Assert.AreEqual(expected, ValueMeaning.Describe(d, HelpPackTests.Str("nuttall"), HelpPack.Embedded));
        Assert.IsNull(ValueMeaning.Describe(d, HelpPackTests.Str("unknown"), HelpPack.Embedded));
        Assert.IsNull(ValueMeaning.Describe(TierFilterTests.Get("Radio", "squelchEnabled"), JsonDocument.Parse("true").RootElement,
            HelpPack.Embedded), "bool has no meaning");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void BandwidthRanges()
    {
        SettingDescriptor d = TierFilterTests.Get("Radio", "bandwidth");
        HelpPack p = HelpPack.Embedded;
        StringAssert.Contains(ValueMeaning.Describe(d, HelpPackTests.Num(12_500), p), "walkie-talkies");
        StringAssert.Contains(ValueMeaning.Describe(d, HelpPackTests.Num(150_000), p), "FM music");
        StringAssert.Contains(ValueMeaning.Describe(d, HelpPackTests.Num(500), p), "Morse");
        Assert.AreEqual("medium", ValueMeaning.Describe(d, HelpPackTests.Num(16_000), p), "the bound is exclusive");
        Assert.AreEqual("silent", ValueMeaning.Describe(TierFilterTests.Get("Radio", "volume"), HelpPackTests.Num(0), p));
        Assert.IsNull(ValueMeaning.Describe(TierFilterTests.Get("Radio", "volume"), HelpPackTests.Num(0.5), p));
        StringAssert.Contains(ValueMeaning.Describe(TierFilterTests.Get("source.RTL-SDR", "gain"), HelpPackTests.Num(45), p), "high");
        Assert.IsNull(ValueMeaning.Describe(TierFilterTests.Get("Radio", "snrDb"), HelpPackTests.Num(3), p), "read-only has no meaning");
    }
}

[TestClass]
public class TooltipTextTests
{
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void HasLabelShortAndNow()
    {
        SettingDescriptor d = TierFilterTests.Get("Radio", "bandwidth");
        string[] lines = TooltipText.Build(d, HelpPackTests.Num(12_500), HelpPack.Embedded).Split('\n');
        Assert.HasCount(3, lines);
        Assert.AreEqual(d.Label, lines[0]);
        Assert.AreEqual(d.Help.Short, lines[1]);
        Assert.StartsWith("Now: 12.5 kHz — narrow", lines[2], StringComparison.Ordinal);

        string[] noMeaning = TooltipText.Build(TierFilterTests.Get("Radio", "volume"), HelpPackTests.Num(0.5), HelpPack.Embedded).Split('\n');
        Assert.HasCount(3, noMeaning);
        Assert.AreEqual("Now: 50 %", noMeaning[2]);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NullValueHasNoNowLine()
    {
        SettingDescriptor d = TierFilterTests.Get("Radio", "bandwidth");
        string nul = TooltipText.Build(d, JsonDocument.Parse("null").RootElement, HelpPack.Embedded);
        Assert.AreEqual(d.Label + "\n" + d.Help.Short, nul);
        Assert.AreEqual(nul, TooltipText.Build(d, default, HelpPack.Embedded));
        Assert.DoesNotContain("Now:", nul);
    }
}

[TestClass]
public class HelpCoverageTests
{
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EveryRowSettingHasFullHelp()
    {
        (IReadOnlyList<SettingDescriptor> display, _) = AppDisplaySchema.Build(HelpPackTests.Palettes, HelpPackTests.Plans, DisplayPrefs.Default);
        var gaps = new List<string>();
        (IReadOnlyList<SettingDescriptor> signals, _) = AppSignalsSchema.Build(new ZeeSDR.Shell.Storage.AppSettings());
        (IReadOnlyList<SettingDescriptor> decoders, _) = AppDecodersSchema.Build(new ZeeSDR.Shell.Storage.AppSettings());
        (IReadOnlyList<SettingDescriptor> satellites, _) = AppSatellitesSchema.Build(new ZeeSDR.Shell.Storage.AppSettings());
        foreach (SettingDescriptor d in TierFilterTests.Fixture().Concat(display).Concat(signals).Concat(decoders).Concat(satellites))
        {
            if (d.ReadOnly || d.Type == SettingType.Action)
            {
                continue;
            }

            SettingHelp h = HelpResolver.Resolve(d, HelpPack.Embedded);
            if (string.IsNullOrWhiteSpace(h.Detail) || string.IsNullOrWhiteSpace(h.Effect) || string.IsNullOrWhiteSpace(h.WhenToChange))
            {
                gaps.Add(d.Id.ToString());
            }
        }

        Assert.IsEmpty(gaps, "settings without full help: " + string.Join(", ", gaps));
    }
}
