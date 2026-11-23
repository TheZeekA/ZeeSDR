// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using ZeeSDR.Shell.Presets;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class PresetCatalogTests
{
    public TestContext TestContext { get; set; } = null!;

    internal static string ShippedDir => Path.Combine(TestPaths.RepoRoot, "presets");

    private static readonly string[] ShippedOrder =
    [
        "fm-broadcast", "airband", "vor-beacons", "marine-vhf", "ham-2m-70cm", "hf-ham-ssb", "shortwave-broadcast", "pmr446-frs",
        "pagers", "iss-sstv", "aprs",
    ];

    internal static PresetCatalog LoadShipped()
    {
        var log = new List<string>();
        PresetCatalog c = PresetCatalog.Load(ShippedDir, "", log.Add);
        Assert.IsEmpty(log, string.Join("\n", log));
        return c;
    }

    /// <summary>
    /// The bandwidth range of each radio mode, as the engine's demodulators allow it
    /// (<c>engine/sdrpp/decoder_modules/radio/src/demodulators/*.h</c>, getMinBandwidth / getMaxBandwidth).
    /// </summary>
    private static readonly Dictionary<string, (double Min, double Max)> ModeBandwidth = new(StringComparer.Ordinal)
    {
        ["NFM"] = (1000, 50000), ["WFM"] = (50000, 250000), ["AM"] = (1000, 15000), ["DSB"] = (1000, 12000),
        ["USB"] = (500, 12000), ["LSB"] = (500, 12000), ["CW"] = (50, 500),
    };

    [TestMethod]
    public void ShippedBandwidthsFitTheirMode()
    {
        // Owner bug (0.2.0-beta.2): Airport beacons asked AM for 25 kHz; the radio refused it and the preset stopped.
        foreach (Preset p in LoadShipped().All.Where(p => p.BandwidthHz is not null))
        {
            Assert.IsNotNull(p.Mode, $"{p.Id}: a bandwidth needs a mode");
            Assert.IsTrue(ModeBandwidth.TryGetValue(p.Mode, out (double Min, double Max) range), $"{p.Id}: unknown mode {p.Mode}");
            Assert.IsTrue(p.BandwidthHz >= range.Min && p.BandwidthHz <= range.Max,
                $"{p.Id}: {p.BandwidthHz} Hz is outside what {p.Mode} allows ({range.Min}..{range.Max} Hz)");
        }
    }

    /// <summary>
    /// Every shipped preset against the engine's own schema dump (Fixtures/schema-v3.json) and every region variant:
    /// the mode and de-emphasis are options the radio has, every step fits its range, every tune frequency is inside
    /// that region's band, and a preset that sets a mode also sets its own step (a coarse step from the last preset,
    /// VOR's 50 kHz say, must not carry over to the next band).
    /// </summary>
    [TestMethod]
    public void ShippedPresetsFitTheEngineSchema()
    {
        SettingDescriptor mode = TierFilterTests.Get("Radio", "mode");
        SettingDescriptor deemphasis = TierFilterTests.Get("Radio", "deemphasis");
        SettingDescriptor snap = TierFilterTests.Get("Radio", "snapInterval");
        var problems = new List<string>();
        foreach (Preset p in LoadShipped().All.Where(p => !p.InfoOnly))
        {
            if (p.Mode is { } m && !mode.Options.Any(o => o.Value == m))
            {
                problems.Add($"{p.Id}: mode {m} isn't one of the radio's ({string.Join(", ", mode.Options.Select(o => o.Value))})");
            }

            if (p.Mode is not null && p.StepHz is null)
            {
                problems.Add($"{p.Id}: sets the mode but not its own step");
            }

            foreach (int step in Variants(p.StepHz))
            {
                if (step < snap.Min || (snap.Max > snap.Min && step > snap.Max))
                {
                    problems.Add($"{p.Id}: step {step} is outside {snap.Min}..{snap.Max}");
                }
            }

            foreach (string d in Variants(p.Deemphasis))
            {
                if (!deemphasis.Options.Any(o => o.Value == d))
                {
                    problems.Add($"{p.Id}: de-emphasis {d} isn't one of the radio's");
                }
            }

            if (p.TuneHz is { } tune)
            {
                foreach (string region in tune.Regions.Keys.Concat(p.Ranges.Regions.Keys).Append("").Distinct())
                {
                    if (!p.Covers(tune.For(region), region))
                    {
                        problems.Add($"{p.Id}: tunes to {tune.For(region)} in region '{region}', outside its band there");
                    }
                }
            }
        }

        Assert.IsEmpty(problems, string.Join("\n", problems));
    }

    /// <summary>
    /// Every shipped preset against the standard of its band (owner request, 0.2.0-beta.7): mode, bandwidth, tuning step,
    /// de-emphasis and RDS. A new preset must be added here, so nobody ships one half set up.
    /// </summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void EveryShippedPresetMatchesItsBandStandard()
    {
        // id: mode, bandwidth, step (default region), de-emphasis (default region, null = not set), RDS
        var expected = new Dictionary<string, (string Mode, double Bw, int Step, string? De, bool? Rds)>(StringComparer.Ordinal)
        {
            ["fm-broadcast"] = ("WFM", 200_000, 100_000, "50us", true),
            ["airband"] = ("AM", 10_000, 25_000, null, null),          // 25 kHz channels, 8-10 kHz audio, no FM de-emphasis
            ["vor-beacons"] = ("AM", 15_000, 50_000, null, null),      // 50 kHz raster; the 9.96 kHz subcarrier needs 15 kHz
            ["marine-vhf"] = ("NFM", 16_000, 25_000, "none", null),    // 25 kHz channels, 5 kHz deviation
            ["ham-2m-70cm"] = ("NFM", 12_500, 12_500, "none", null),
            ["hf-ham-ssb"] = ("USB", 2_800, 100, null, null),
            ["shortwave-broadcast"] = ("AM", 8_000, 5_000, null, null),
            ["pmr446-frs"] = ("NFM", 12_500, 6_250, "none", null),     // 12.5 kHz channels, 6.25 kHz raster
            ["pagers"] = ("NFM", 12_500, 12_500, "none", null),
            ["iss-sstv"] = ("NFM", 12_500, 12_500, "none", null),      // 145.800 MHz, 12.5 kHz raster
            ["aprs"] = ("NFM", 12_500, 12_500, "none", null),       // 12.5 kHz raster; the channel depends on the region
        };
        PresetCatalog c = LoadShipped();
        var problems = new List<string>();
        foreach (Preset p in c.All.Where(p => !p.InfoOnly))
        {
            if (!expected.TryGetValue(p.Id, out var e))
            {
                problems.Add($"{p.Id}: not in the standards table of this test");
                continue;
            }

            if (p.Mode != e.Mode) problems.Add($"{p.Id}: mode {p.Mode}, expected {e.Mode}");
            if (p.BandwidthHz != e.Bw) problems.Add($"{p.Id}: bandwidth {p.BandwidthHz}, expected {e.Bw}");
            if (p.StepHz?.Default != e.Step) problems.Add($"{p.Id}: step {p.StepHz?.Default}, expected {e.Step}");
            if (p.Deemphasis?.Default != e.De) problems.Add($"{p.Id}: de-emphasis {p.Deemphasis?.Default ?? "unset"}, expected {e.De ?? "unset"}");
            if (p.Rds != e.Rds) problems.Add($"{p.Id}: rds {p.Rds?.ToString() ?? "unset"}, expected {e.Rds?.ToString() ?? "unset"}");
            if (p.TuneHz is null) problems.Add($"{p.Id}: no frequency to tune to");
            if (p.Mode == "AM" && p.Deemphasis is not null) problems.Add($"{p.Id}: AM has no de-emphasis");
            if (p.Mode == "NFM" && p.Deemphasis?.Default != "none") problems.Add($"{p.Id}: NFM voice should be 'none'");
        }

        foreach (string id in expected.Keys.Where(id => c.Get(id) is null))
        {
            problems.Add($"{id}: missing from the shipped presets");
        }

        Preset fm = c.Get("fm-broadcast")!;
        foreach (string us in new[] { "US", "CA", "MX", "BR" })
        {
            Assert.AreEqual("75us", fm.Deemphasis!.For(us), us);
            Assert.AreEqual(us is "US" or "CA" ? 200_000 : 100_000, fm.StepHz!.For(us), us);
        }

        foreach (string eu in new[] { "NZ", "AU", "DE", "GB" })
        {
            Assert.AreEqual("50us", fm.Deemphasis!.For(eu), eu);
        }

        Assert.AreEqual(146_500_000, c.Get("ham-2m-70cm")!.TuneHz!.For("NZ"), "the NZ 2 m simplex calling channel");
        Assert.IsEmpty(problems, string.Join("\n", problems));
    }

    private static IEnumerable<T> Variants<T>(Regional<T>? r) => r is null ? [] : [r.Default, .. r.Regions.Values];

    /// <summary>A valid preset with <paramref name="extra"/> appended as raw JSON members (each starting with a comma).</summary>
    private static string Json(string extra = "", string id = "test", string ranges = "[[100000000, 200000000]]") =>
        "{\"schema\":\"zeesdr-preset/1\",\"id\":\"" + id + "\",\"label\":\"Test\",\"description\":\"A test.\",\"rangesHz\":" + ranges + extra + "}";

    private static void Refused(string json, string expectInProblem)
    {
        Preset? p = PresetCatalog.Parse(json, shipped: false, out string? problem);
        Assert.IsNull(p, "accepted: " + json);
        Assert.IsNotNull(problem);
        StringAssert.Contains(problem, expectInProblem, json);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void LoadsAllShipped()
    {
        PresetCatalog c = LoadShipped();
        CollectionAssert.AreEqual(ShippedOrder, c.All.Select(p => p.Id).ToArray());
        Assert.AreEqual("fm-broadcast", c.All[0].Id);
        Assert.IsTrue(c.All.All(p => p.Shipped));
        Assert.AreEqual("Airband (AM)", c.Get("airband")!.Label);
        Assert.IsNull(c.Get("nope"));
        Assert.IsTrue(c.All.All(p => p.Label.Length <= PresetCatalog.MaxLabel && p.Description.Length > 0));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ShippedValuesAsPlanned()
    {
        PresetCatalog c = LoadShipped();
        Preset fm = c.Get("fm-broadcast")!;
        Assert.AreEqual("75us", fm.Deemphasis!.For("US"));
        Assert.AreEqual("50us", fm.Deemphasis!.For("DE"));
        Assert.AreEqual(80_000_000, fm.TuneHz!.For("JP"));
        Assert.AreEqual(100_000_000, fm.TuneHz!.For("GB"));
        Assert.AreEqual("WFM", fm.Mode);
        Assert.AreEqual(200_000, fm.BandwidthHz);
        Assert.AreEqual(100_000, fm.StepHz!.For("DE"));
        Assert.IsTrue(fm.Rds, "FM broadcast turns RDS on so the station name shows");

        Preset pmr = c.Get("pmr446-frs")!;
        Assert.AreEqual(462_562_500, pmr.TuneHz!.For("US"));
        Assert.AreEqual(446_006_250, pmr.TuneHz!.For("DE"));
        Assert.IsTrue(pmr.Covers(462_562_500, "US"));
        Assert.IsFalse(pmr.Covers(462_562_500, "DE"));

        Assert.IsNull(c.Get("adsb"), "ZeeSDR cannot decode ADS-B, so there is no preset for it");
        Assert.IsNull(c.Get("weather-satellites"), "ZeeSDR cannot turn weather satellite signals into pictures, so there is no preset");
        StringAssert.Contains(c.Get("pagers")!.Description, "POCSAG");

        Preset air = c.Get("airband")!;
        Assert.AreEqual("AM", air.Mode);
        Assert.AreEqual(10000, air.BandwidthHz);
        Assert.AreEqual(25000, air.StepHz!.For("US"));
        Assert.AreEqual(125_000_000, air.TuneHz!.For("US"));
        Assert.IsNull(air.Deemphasis);
        Assert.IsNull(air.Rds, "a preset without the field leaves RDS alone");

        Assert.AreEqual(5000, c.Get("ham-2m-70cm")!.StepHz!.For("CA"));
        StringAssert.Contains(c.Get("hf-ham-ssb")!.Note, "direct sampling");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RefusesUnknownFields()
    {
        Assert.IsNotNull(PresetCatalog.Parse(Json(), false, out string? ok), ok);
        Refused(Json(",\"source.File/path\":\"C:\\\\x.wav\""), "source.File/path");
        Refused(Json(",\"modules\":[]"), "modules");
        Refused(Json(",\"gain\":40"), "gain");
        Refused(Json(",\"modulesDirectory\":\"x\""), "modulesDirectory");
        Refused(Json(",\"tuneHz\":{\"default\":150000000,\"extra\":1}"), "extra");
        // Security review M6: a preset can never reach a network tool.
        Refused(Json(",\"Rigctl Server/enabled\":true"), "Rigctl Server/enabled");
        Refused(Json(",\"allowLan\":true"), "allowLan");
        Refused(Json(",\"port\":4532"), "port");
        Refused(Json(",\"host\":\"0.0.0.0\""), "host");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ParsesOptionalNoiseReduction()
    {
        foreach (string level in new[] { "off", "light", "medium", "strong" })
        {
            Preset? p = PresetCatalog.Parse(Json($",\"noiseReduction\":\"{level}\""), false, out string? why);
            Assert.IsNotNull(p, why);
            Assert.AreEqual(level, p.NoiseReduction);
        }

        Assert.IsNull(PresetCatalog.Parse(Json(), false, out _)!.NoiseReduction, "absent means null (off)");
        Refused(Json(",\"noiseReduction\":\"custom\""), "noiseReduction must be");
        Refused(Json(",\"noiseReduction\":\"loud\""), "noiseReduction must be");
        Refused(Json(",\"noiseReduction\":true"), "noiseReduction must be");
        Refused(Json(",\"noiseReduction\":null"), "noiseReduction must be");
    }

    /// <summary>Owner request: airband Light, shortwave Medium, FM broadcast Off; the data-only presets say nothing.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ShippedPresetsCarryTheirNoiseReductionLevel()
    {
        PresetCatalog c = LoadShipped();
        var expected = new Dictionary<string, string?>(StringComparer.Ordinal)
        {
            ["fm-broadcast"] = "off", ["airband"] = "light", ["shortwave-broadcast"] = "medium", ["hf-ham-ssb"] = "medium",
            ["marine-vhf"] = "light", ["ham-2m-70cm"] = "light", ["pmr446-frs"] = "light",
            ["vor-beacons"] = null, ["pagers"] = null, ["iss-sstv"] = null, ["aprs"] = null,
        };
        foreach ((string id, string? level) in expected)
        {
            Assert.AreEqual(level, c.Get(id)!.NoiseReduction, id);
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AnInfoOnlyPresetCannotSetNoiseReduction()
    {
        Refused(Json(",\"infoOnly\":true,\"noiseReduction\":\"light\""), "infoOnly");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ParsesOptionalRds()
    {
        Preset? on = PresetCatalog.Parse(Json(",\"rds\":true"), false, out string? p1);
        Assert.IsNotNull(on, p1);
        Assert.IsTrue(on.Rds);
        Preset? off = PresetCatalog.Parse(Json(",\"rds\":false"), false, out string? p2);
        Assert.IsNotNull(off, p2);
        Assert.IsFalse(off.Rds);
        Assert.IsNull(PresetCatalog.Parse(Json(), false, out _)!.Rds);

        Refused(Json(",\"rds\":\"true\""), "rds must be true or false");
        Refused(Json(",\"rds\":1"), "rds must be true or false");
        Refused(Json(",\"rds\":null"), "rds must be true or false");
        Refused(Json(",\"infoOnly\":true,\"rds\":true"), "infoOnly preset can't set rds");
    }

    /// <summary>Phase 4b: <c>"wizard": false</c> keeps a preset out of the first-run choices only.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void WizardFlagParsesAndTheNewDecoderPresetsStayOutOfTheWizard()
    {
        Assert.IsTrue(PresetCatalog.Parse(Json(), false, out _)!.InWizard, "in the wizard unless it says otherwise");
        Assert.IsFalse(PresetCatalog.Parse(Json(",\"wizard\":false"), false, out _)!.InWizard);
        Refused(Json(",\"wizard\":\"no\""), "wizard must be true or false");
        PresetCatalog c = LoadShipped();
        string[] outOfWizard = [.. c.All.Where(p => !p.InWizard).Select(p => p.Id)];
        CollectionAssert.AreEqual((string[])["iss-sstv", "aprs"], outOfWizard);
        Assert.AreEqual("sstv_decoder", c.Get("iss-sstv")!.Decoder);
        Assert.AreEqual("aprs_decoder", c.Get("aprs")!.Decoder);
        Assert.AreEqual(145_800_000, c.Get("iss-sstv")!.TuneHz!.Default);
        Assert.AreEqual(144_800_000, c.Get("aprs")!.TuneHz!.Default);
        Assert.AreEqual(144_390_000, c.Get("aprs")!.TuneHz!.For("US"), "North America");
        Assert.AreEqual(144_575_000, c.Get("aprs")!.TuneHz!.For("NZ"), "New Zealand");
        Assert.AreEqual(145_175_000, c.Get("aprs")!.TuneHz!.For("AU"), "Australia");
        Assert.AreEqual(144_800_000, c.Get("aprs")!.TuneHz!.For("DE"), "Europe");
        Assert.IsNull(c.All.FirstOrDefault(p => p.Decoder == "meteor_demodulator"), "no weather-satellite preset until a real pass works");
        StringAssert.Contains(c.Get("iss-sstv")!.Note, "ARISS or AMSAT");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ProblemTextCannotForgeLogLines()
    {
        string[] hostile =
        [
            Json(",\"x\\n2026-11-20 INFO forged\":1"),                         // an unknown field with a new line
            Json(",\"mode\":\"AM\\r\\n\\u001b[31mred\"", id: "t1"),             // CR LF and ESC in a value
            Json(",\"deemphasis\":\"\\u202Eevil\\u2028line\"", id: "t2"),       // a bidi override and a line separator
            Json(",\"tuneHz\":{\"default\":150000000,\"regions\":{\"\\u0085X\":1}}", id: "t3"), // NEL in a region name
        ];
        foreach (string json in hostile)
        {
            Preset? p = PresetCatalog.Parse(json, shipped: false, out string? problem);
            Assert.IsNull(p, json);
            Assert.IsNotNull(problem, json);
            Assert.IsFalse(problem.Any(c => char.IsControl(c) || c is '\u2028' or '\u2029' or '\u202E'), "raw control text in: " + problem);
            StringAssert.Contains(problem, "\\u", "escaped, not dropped: " + problem);
        }

        Assert.AreEqual("a\\u000Ab", PresetCatalog.Clip("a\nb"));
        Assert.AreEqual(new string('x', 64) + "…", PresetCatalog.Clip(new string('x', 100)));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void StringSizeLimitCountsUtf8Bytes()
    {
        // 40 000 two-byte characters: under the limit in chars, over it in UTF-8 bytes, as the same file would be.
        string json = Json(",\"note\":\"" + new string('é', 40_000) + "\"");
        Assert.IsLessThan(PresetCatalog.MaxFileBytes, json.Length);

        Refused(json, $"larger than {PresetCatalog.MaxFileBytes} bytes");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RefusesBadValues()
    {
        Refused(Json(",\"mode\":\"FM\""), "mode");
        Refused(Json(",\"bandwidthHz\":NaN"), "JSON");
        Refused(Json(",\"bandwidthHz\":1e400"), "finite");
        Refused(Json(ranges: "[[-5, 100]]"), "between 0 and 1e12");
        Refused(Json(ranges: "[[200, 100]]"), "low end");
        Refused(Json(",\"infoOnly\":true,\"mode\":\"AM\""), "infoOnly");
        Refused(Json(id: "../x"), "id");
        Refused(Json(id: "custom"), "reserved");
        Refused(Json(",\"bandwidthHz\":300000"), "bandwidthHz");
        Refused(Json(",\"stepHz\":0"), "stepHz");
        Refused(Json(",\"stepHz\":1.5"), "stepHz");
        Refused(Json(",\"deemphasis\":\"60us\""), "deemphasis");
        Refused(Json(",\"tuneHz\":250000000"), "outside");
        Refused(Json(",\"tuneHz\":{\"default\":150000000,\"regions\":{\"US\":250000000}}"), "region US");
        Refused(Json(",\"tuneHz\":150000000", ranges: "{\"default\":[[100000000,200000000]],\"regions\":{\"US\":[[300000000,400000000]]}}"),
            "region US");
        Refused(Json(",\"tuneHz\":{\"default\":150000000,\"regions\":{\"us\":150000000}}"), "region");
        Refused(Json(",\"label\":\"x\""), "twice");
        Refused(Json().Replace("\"Test\"", "\"" + new string('L', 49) + "\"", StringComparison.Ordinal), "label");
        Refused("{\"schema\":\"zeesdr-preset/2\"}", "schema");
        Refused("[]", "object");
        Refused(Json().Replace(",\"rangesHz\":[[100000000, 200000000]]", "", StringComparison.Ordinal), "rangesHz");

        Preset? regional = PresetCatalog.Parse(
            Json(",\"tuneHz\":{\"default\":150000000,\"regions\":{\"US\":350000000}}",
                ranges: "{\"default\":[[100000000,200000000]],\"regions\":{\"US\":[[300000000,400000000]]}}"),
            false, out string? problem);
        Assert.IsNotNull(regional, problem);
        Assert.AreEqual(350_000_000, regional.TuneHz!.For("us"), "region lookup ignores case");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void HostileFolderYieldsWarningsOnly()
    {
        string dir = TestPaths.NewTempDir("presets-hostile");
        foreach (string f in Directory.GetFiles(Path.Combine(AppContext.BaseDirectory, "Fixtures", "presets-hostile")))
        {
            File.Copy(f, Path.Combine(dir, Path.GetFileName(f)));
        }

        // 66 valid presets after the four hostile files: 70 files, of which only the first 64 by name are read.
        for (int i = 0; i < 66; i++)
        {
            File.WriteAllText(Path.Combine(dir, $"p-{i:00}.json"), Json(id: $"p-{i:00}"));
        }

        Assert.HasCount(70, Directory.GetFiles(dir, "*.json"));
        var log = new List<string>();
        PresetCatalog c = Bounded.Run(() => PresetCatalog.Load("", dir, log.Add), Bounded.Io, "load hostile presets", TestContext.CancellationToken);
        string all = string.Join("\n", log);
        TestContext.WriteLine(all);

        Assert.IsTrue(log.Any(l => l.Contains("00-big.json", StringComparison.Ordinal) && l.Contains("larger", StringComparison.Ordinal)), all);
        Assert.IsTrue(log.Any(l => l.Contains("01-deep.json", StringComparison.Ordinal)), all);
        Assert.IsTrue(log.Any(l => l.Contains("02-bad-utf8.json", StringComparison.Ordinal)), all);
        Assert.IsTrue(log.Any(l => l.Contains("03-empty.json", StringComparison.Ordinal)), all);
        Assert.IsTrue(log.Any(l => l.Contains("more than 64", StringComparison.Ordinal)), all);
        Assert.HasCount(60, c.All, "64 files read, four of them refused");
        Assert.IsNull(c.Get("p-60"), "files past the 64th are not read");
        Assert.IsTrue(c.All.All(p => !p.Shipped));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void UserPresetLoadsAndShippedIdWins()
    {
        string user = TestPaths.NewTempDir("presets-user");
        File.WriteAllText(Path.Combine(user, "mine.json"), Json(",\"order\":1", id: "my-repeater").Replace("\"Test\"", "\"My repeater\"", StringComparison.Ordinal));
        File.WriteAllText(Path.Combine(user, "fm.json"), Json(id: "fm-broadcast").Replace("\"Test\"", "\"Fake FM\"", StringComparison.Ordinal));
        var log = new List<string>();

        PresetCatalog c = PresetCatalog.Load(ShippedDir, user, log.Add);

        Assert.HasCount(12, c.All);
        Assert.AreEqual("my-repeater", c.All[^1].Id, "user presets come after the shipped ones, whatever their order");
        Assert.IsFalse(c.Get("my-repeater")!.Shipped);
        Assert.AreEqual("FM broadcast", c.Get("fm-broadcast")!.Label);
        Assert.IsTrue(c.Get("fm-broadcast")!.Shipped);
        Assert.IsTrue(log.Any(l => l.Contains("fm.json", StringComparison.Ordinal) && l.Contains("shipped", StringComparison.Ordinal)),
            string.Join("\n", log));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SkipsReparsePoints()
    {
        string user = TestPaths.NewTempDir("presets-link");
        string outside = Path.Combine(TestPaths.NewTempDir("presets-outside"), "outside.json");
        File.WriteAllText(outside, Json(id: "outside"));
        File.WriteAllText(Path.Combine(user, "real.json"), Json(id: "real"));
        if (!TryMakeFileLink(Path.Combine(user, "link.json"), outside))
        {
            Assert.Inconclusive("This account can't create symbolic links (Developer Mode is off).");
        }

        var log = new List<string>();
        PresetCatalog c = PresetCatalog.Load("", user, log.Add);

        Assert.IsNull(c.Get("outside"));
        Assert.IsNotNull(c.Get("real"), "the real preset beside the link still loads");
        Assert.IsTrue(log.Any(l => l.Contains("link.json", StringComparison.Ordinal)), string.Join("\n", log));
    }

    private bool TryMakeFileLink(string link, string target)
    {
        var psi = new ProcessStartInfo("cmd.exe")
        {
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
        };
        psi.ArgumentList.Add("/c");
        psi.ArgumentList.Add("mklink");
        psi.ArgumentList.Add(link);
        psi.ArgumentList.Add(target);
        using Process p = Process.Start(psi)!;
        Task<string> stdout = p.StandardOutput.ReadToEndAsync(TestContext.CancellationToken);
        Task<string> stderr = p.StandardError.ReadToEndAsync(TestContext.CancellationToken);
        if (!p.WaitForExit(20000))
        {
            p.Kill();
            return false;
        }

        TestContext.WriteLine(stdout.Result + stderr.Result);
        return p.ExitCode == 0 && File.Exists(link);
    }
}
