// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using System.Globalization;
using System.Text;
using System.Text.Json;
using ZeeSDR.Shell.Import;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class SdrppImporterTests
{
    public TestContext TestContext { get; set; } = null!;

    internal static string Fixture(string name) => Path.Combine(AppContext.BaseDirectory, "Fixtures", name);

    /// <summary>The targets of the fake engine's schema (<c>Fixtures/schema-v3.json</c>): sources File and RTL-SDR, General shipped, the 7 built-in palettes.</summary>
    internal static ImportTargets Targets()
    {
        var engine = new FakeEngine();
        var schema = new Dictionary<SettingId, SettingDescriptor>();
        foreach (string owner in engine.Owners)
        {
            string json = engine.GetSchemaJsonAsync(owner).GetAwaiter().GetResult().Value!;
            foreach (SettingDescriptor d in SchemaParser.Parse(json).Settings)
            {
                schema[d.Id] = d;
            }
        }

        return new ImportTargets(["File", "RTL-SDR"], schema, ["General"], FakeWaterfall.BuiltIns);
    }

    /// <summary>A copy of a fixture folder in a fresh temporary directory (optionally under a sub-folder name).</summary>
    internal static string CopyFixture(string name, string? folderName = null, bool withRes = true)
    {
        string dest = Path.Combine(TestPaths.NewTempDir("sdrpp"), folderName ?? name);
        CopyDir(Fixture(name), dest, withRes);
        return dest;
    }

    internal static string? Value(ImportPlan p, string owner, string key, string? demod = null) =>
        p.Ops.SingleOrDefault(o => o.Target == new SettingId(owner, key) && o.Demod == demod)?.JsonValue;

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void BasicFolderMapsEveryRow()
    {
        ImportPlan p = new SdrppImporter().Read(Fixture("sdrpp-basic"), Targets());

        Assert.IsTrue(p.IsSdrppFolder);
        Assert.AreEqual("\"131072\"", Value(p, "core", "fft.size"), string.Join("\n", p.Warnings));
        Assert.AreEqual("30", Value(p, "core", "fft.rate"));
        Assert.AreEqual("\"blackman\"", Value(p, "core", "fft.window"));
        Assert.AreEqual("\"normal\"", Value(p, "core", "tuning.mode"));
        Assert.AreEqual("12500", Value(p, "Radio", "bandwidth", "NFM"));
        Assert.AreEqual("\"none\"", Value(p, "Radio", "deemphasis", "NFM"));
        Assert.AreEqual("200000", Value(p, "Radio", "bandwidth", "WFM"));
        Assert.AreEqual("true", Value(p, "Radio", "squelchEnabled", "NFM"));
        Assert.AreEqual("-60", Value(p, "Radio", "squelchLevel", "NFM"));
        Assert.AreEqual("2500", Value(p, "Radio", "snapInterval", "NFM"));
        Assert.AreEqual("\"manual\"", Value(p, "source.RTL-SDR", "gainMode"));
        Assert.AreEqual("37.2", Value(p, "source.RTL-SDR", "gain"));
        Assert.AreEqual("3", Value(p, "source.RTL-SDR", "ppm"));
        Assert.AreEqual("\"off\"", Value(p, "source.RTL-SDR", "directSampling"));
        Assert.AreEqual("\"2400000\"", Value(p, "source.RTL-SDR", "sampleRate"));
        Assert.AreEqual("\"48000\"", Value(p, "sink.Radio.Audio", "sampleRate"));
        Assert.AreEqual("NFM", p.RadioMode);
        Assert.AreEqual("RTL-SDR", p.Source);
        Assert.AreEqual(98_500_000d, p.CenterHz);
        Assert.HasCount(2, p.Bookmarks);
        Assert.AreEqual(5, p.Bookmarks.Sum(l => l.Bookmarks.Count));
        Waterfall.Bookmark tower = p.Bookmarks.Single(l => l.Name == "Airband").Bookmarks.Single(b => b.Name == "Tower");
        Assert.AreEqual(118_300_000d, tower.FrequencyHz);
        Assert.AreEqual("AM", tower.Mode);
        Assert.IsFalse(p.Bookmarks.Single(l => l.Name == "Airband").Shown);
        Assert.HasCount(1, p.BandPlans);
        Assert.AreEqual("MyPlan", p.BandPlans[0].Name);
        Assert.HasCount(1, p.Palettes);
        Assert.AreEqual("MyColors", p.Palettes[0].Name);
        Assert.IsNotNull(p.Display);
        Assert.AreEqual(-100d, p.Display.MinDb);
        Assert.AreEqual(-20d, p.Display.MaxDb);
        Assert.AreEqual("MyColors", p.Display.PaletteName);
        Assert.AreEqual("MyPlan", p.Display.BandPlan);
        Assert.IsTrue(p.Display.BandStrip);

        // The SDR++ device name is not one of ZeeSDR's device options (the real engine lists its own keys).
        Assert.IsNull(Value(p, "source.RTL-SDR", "device"));
        Assert.IsTrue(p.Warnings.Any(w => w.Contains("Generic RTL2832U OEM [00000001]", StringComparison.Ordinal)), string.Join("\n", p.Warnings));
        foreach (ImportOp op in p.Ops)
        {
            using JsonDocument _ = JsonDocument.Parse(op.JsonValue); // every value is JSON text
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NeverCarriesFileSettingsOrModules()
    {
        string folder = Fixture("sdrpp-basic");
        ImportTargets targets = Targets();

        ImportPlan p = new SdrppImporter().Read(folder, targets);

        Assert.IsNotEmpty(p.Ops);
        foreach (ImportOp op in p.Ops)
        {
            Assert.IsTrue(targets.Schema.TryGetValue(op.Target, out SettingDescriptor? d), op.Target.ToString());
            Assert.AreNotEqual(SettingType.File, d.Type, op.Target.ToString());
            Assert.DoesNotContain("secret.wav", op.JsonValue);
            Assert.DoesNotContain("module", op.From, StringComparison.OrdinalIgnoreCase);
            Assert.DoesNotContain("evil", op.JsonValue);
        }

        Assert.IsFalse(p.Warnings.Any(w => w.Contains("secret.wav", StringComparison.Ordinal) || w.Contains("evil", StringComparison.Ordinal)));
        Assert.IsNotEmpty(p.ReadPaths);
        string root = Path.GetFullPath(folder).TrimEnd('\\') + "\\";
        foreach (string path in p.ReadPaths)
        {
            StringAssert.StartsWith(Path.GetFullPath(path), root, StringComparison.OrdinalIgnoreCase);
            Assert.DoesNotContain("file_source_config", path);
        }
    }

    /// <summary>Ruling I2, security review M6: SDR++'s rigctl server, IQ exporter and network sink settings are never imported.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NeverImportsNetworkSettings()
    {
        string folder = TestPaths.NewTempDir("sdrpp-net");
        foreach (string f in Directory.GetFiles(Fixture("sdrpp-basic"), "*", SearchOption.AllDirectories))
        {
            string to = Path.Combine(folder, Path.GetRelativePath(Fixture("sdrpp-basic"), f));
            Directory.CreateDirectory(Path.GetDirectoryName(to)!);
            File.Copy(f, to);
        }

        File.WriteAllText(Path.Combine(folder, "rigctl_server_config.json"),
            "{\"Rigctl Server\":{\"host\":\"0.0.0.0\",\"port\":4532,\"tuning\":true,\"recording\":true,\"autoStart\":true,\"vfo\":\"Radio\"}}");
        File.WriteAllText(Path.Combine(folder, "iq_exporter_config.json"), "{\"IQ Exporter\":{\"host\":\"0.0.0.0\",\"port\":1234,\"enabled\":true}}");
        File.WriteAllText(Path.Combine(folder, "network_sink_config.json"), "{\"Radio\":{\"hostname\":\"0.0.0.0\",\"port\":7355,\"protocol\":1}}");

        ImportPlan p = new SdrppImporter().Read(folder, Targets());
        Assert.IsNotEmpty(p.Ops, "the rest still imports");
        foreach (ImportOp op in p.Ops)
        {
            Assert.IsFalse(Connections.NetworkOwners.IsNetworkOwner(op.Target.Owner), op.Target.ToString());
            Assert.AreNotEqual("allowLan", op.Target.Key, op.Target.ToString());
            Assert.DoesNotContain("0.0.0.0", op.JsonValue, op.Target.ToString());
        }
    }
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void HostileFolderYieldsWarningsOnly()
    {
        string folder = Path.Combine(TestPaths.NewTempDir("hostile"), "sdrpp-hostile");
        Directory.CreateDirectory(Path.Combine(folder, "res", "bandplans"));
        WriteHostile(folder);

        ImportPlan p = new SdrppImporter().Read(folder, Targets());

        Assert.IsTrue(p.IsSdrppFolder, "config.json exists, even if it is too large to read");
        string all = string.Join("\n", p.Warnings);
        foreach (string file in new[] { "config.json", "radio_config.json", "rtl_sdr_config.json", "audio_sink_config.json", "frequency_manager_config.json" })
        {
            Assert.IsTrue(p.Warnings.Any(w => w.StartsWith(file, StringComparison.Ordinal)), $"no warning for {file}:\n{all}");
        }

        Assert.IsEmpty(p.Ops.Where(o => o.Target.Owner != "source.RTL-SDR"), "nothing came from the unreadable files");
        Assert.IsEmpty(p.Ops, "every RTL-SDR value has the wrong type");
        int count = p.Bookmarks.Sum(l => l.Bookmarks.Count);
        Assert.IsGreaterThan(0, count);
        Assert.AreEqual(BookmarkStore.MaxShown, count, "the fixture has about 6 600 usable bookmarks: exactly the cap is kept");
        foreach (Waterfall.Bookmark b in p.Bookmarks.SelectMany(l => l.Bookmarks))
        {
            Assert.IsTrue(double.IsFinite(b.FrequencyHz) && b.FrequencyHz > 0 && b.FrequencyHz <= 1e12, b.FrequencyHz.ToString(CultureInfo.InvariantCulture));
            Assert.IsTrue(b.BandwidthHz is null || (double.IsFinite(b.BandwidthHz.Value) && b.BandwidthHz > 0));
            Assert.IsFalse(HasLoneSurrogate(b.Name) || HasLoneSurrogate(b.List), "names are valid text");
        }

        Assert.HasCount(1, p.BandPlans);
        using JsonDocument plan = JsonDocument.Parse(p.BandPlans[0].Json);
        JsonElement bands = plan.RootElement.GetProperty("bands");
        Assert.AreEqual(1, bands.GetArrayLength());
        foreach (JsonElement band in bands.EnumerateArray())
        {
            Assert.IsLessThan(band.GetProperty("end").GetDouble(), band.GetProperty("start").GetDouble());
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void MissingConfigJsonIsNotSdrpp()
    {
        string empty = TestPaths.NewTempDir("not-sdrpp");

        ImportPlan p = new SdrppImporter().Read(empty, Targets());

        Assert.IsFalse(p.IsSdrppFolder);
        Assert.IsEmpty(p.Ops);
        Assert.HasCount(1, p.Warnings);

        ImportViewModelTests.Rig rig = new(TestContext);
        rig.Vm.FolderPath = empty;
        rig.Run(rig.Vm.PreviewCommand.ExecuteAsync(null));
        Assert.AreEqual("This folder doesn't look like SDR++ — it has no config.json", rig.Vm.FolderError);
        Assert.IsFalse(rig.Vm.ApplyCommand.CanExecute(null));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SkipsReparsePoints()
    {
        string folder = CopyFixture("sdrpp-basic", withRes: false);
        string outside = Path.Combine(TestPaths.NewTempDir("outside"), "res");
        CopyDir(Path.Combine(Fixture("sdrpp-basic"), "res"), outside, true);
        MakeJunction(Path.Combine(folder, "res"), outside);
        Assert.IsTrue((File.GetAttributes(Path.Combine(folder, "res")) & FileAttributes.ReparsePoint) != 0, "the junction exists");

        ImportPlan p = new SdrppImporter().Read(folder, Targets());

        Assert.IsTrue(p.Warnings.Contains("skipped a link: res"), string.Join("\n", p.Warnings));
        Assert.IsEmpty(p.BandPlans);
        Assert.IsEmpty(p.Palettes);
        string target = Path.GetFullPath(outside);
        Assert.IsFalse(p.ReadPaths.Any(r => Path.GetFullPath(r).StartsWith(target, StringComparison.OrdinalIgnoreCase)), string.Join("\n", p.ReadPaths));
        string link = Path.Combine(Path.GetFullPath(folder), "res");
        Assert.IsFalse(p.ReadPaths.Any(r => Path.GetFullPath(r).StartsWith(link, StringComparison.OrdinalIgnoreCase)), "nothing under the link was opened");
        Assert.IsNotEmpty(p.Ops, "the rest of the folder still imports");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NonAsciiFolderParses()
    {
        string folder = CopyFixture("sdrpp-basic", "SDR++ Zoë");

        ImportPlan p = new SdrppImporter().Read(folder, Targets());

        Assert.IsTrue(p.IsSdrppFolder);
        Assert.AreEqual("\"131072\"", Value(p, "core", "fft.size"), string.Join("\n", p.Warnings));
        Assert.AreEqual(5, p.Bookmarks.Sum(l => l.Bookmarks.Count));
        Assert.HasCount(1, p.BandPlans);
        Assert.HasCount(1, p.Palettes);
        StringAssert.Contains(p.ReadPaths[0], "Zoë");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SkipsLinksInsideRes()
    {
        string folder = CopyFixture("sdrpp-basic");
        string outside = Path.Combine(TestPaths.NewTempDir("outside"), "res");
        CopyDir(Path.Combine(Fixture("sdrpp-basic"), "res"), outside, true);
        foreach (string sub in new[] { "bandplans", "colormaps" })
        {
            Directory.Delete(Path.Combine(folder, "res", sub), recursive: true);
            MakeJunction(Path.Combine(folder, "res", sub), Path.Combine(outside, sub));
        }

        ImportPlan p = new SdrppImporter().Read(folder, Targets());

        string all = string.Join("\n", p.Warnings);
        Assert.IsTrue(p.Warnings.Contains(@"skipped a link: res\bandplans"), all);
        Assert.IsTrue(p.Warnings.Contains(@"skipped a link: res\colormaps"), all);
        Assert.IsEmpty(p.BandPlans);
        Assert.IsEmpty(p.Palettes);
        Assert.IsFalse(p.ReadPaths.Any(r => Path.GetFullPath(r).StartsWith(Path.GetFullPath(outside), StringComparison.OrdinalIgnoreCase)), string.Join("\n", p.ReadPaths));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SkipsFileLinkEntries()
    {
        string folder = CopyFixture("sdrpp-basic");
        string outside = Path.Combine(TestPaths.NewTempDir("outside"), "plan.json");
        File.WriteAllText(outside, "{\"name\":\"Outside\",\"bands\":[{\"name\":\"x\",\"start\":1,\"end\":2}]}");
        if (!TryMakeFileLink(Path.Combine(folder, "res", "bandplans", "link.json"), outside))
        {
            Assert.Inconclusive("This account can't create symbolic links (Developer Mode is off).");
        }

        ImportPlan p = new SdrppImporter().Read(folder, Targets());

        Assert.IsTrue(p.Warnings.Contains(@"skipped a link: res\bandplans\link.json"), string.Join("\n", p.Warnings));
        Assert.IsFalse(p.BandPlans.Any(b => b.Name == "Outside"));
        Assert.HasCount(1, p.BandPlans, "the real plan beside the link still imports");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void OpeningThroughALinkIsRefusedAtTheHandle()
    {
        // What a link swapped in after the attribute check would look like: the path runs through a junction.
        string root = TestPaths.NewTempDir("handle");
        string outside = TestPaths.NewTempDir("handle-outside");
        File.WriteAllText(Path.Combine(outside, "x.json"), "{}");
        File.WriteAllText(Path.Combine(root, "a.json"), "{\"a\":1}");
        MakeJunction(Path.Combine(root, "res"), outside);
        string rootFinal = ContainedFile.DirectoryFinalPath(root)!;
        Assert.IsNotNull(rootFinal);

        using (FileStream? plain = ContainedFile.OpenRead(rootFinal, Path.Combine(root, "a.json"), "a.json"))
        {
            Assert.IsNotNull(plain, "a plain file inside the folder opens");
        }

        using (FileStream? linked = ContainedFile.OpenRead(rootFinal, Path.Combine(root, "res", "x.json"), @"res\x.json"))
        {
            Assert.IsNull(linked, "the handle resolves outside the folder");
        }

        Assert.IsFalse(ContainedFile.IsPlainDirectory(rootFinal, Path.Combine(root, "res"), "res"));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void DriveRootIsAFolderLikeAnyOther()
    {
        Assert.IsTrue(ContainedFile.IsInside(@"E:\", @"E:\config.json"));
        Assert.IsTrue(ContainedFile.IsInside(@"E:\", @"E:\res\bandplans\x.json"));
        Assert.IsTrue(ContainedFile.IsInside(@"C:\a", @"C:\a\b.json"));
        Assert.IsFalse(ContainedFile.IsInside(@"C:\a", @"C:\ab\b.json"));
        Assert.IsFalse(ContainedFile.IsInside(@"C:\a", @"C:\a"));
        Assert.IsFalse(ContainedFile.IsInside(@"E:\", @"F:\config.json"));

        // A real drive root: the basic fixture behind a subst drive letter (no admin rights needed).
        string folder = CopyFixture("sdrpp-basic");
        char? letter = FreeDriveLetter();
        if (letter is null)
        {
            Assert.Inconclusive("No free drive letter for subst.");
        }

        string drive = letter + ":";
        if (RunCmd("subst", drive, folder) != 0)
        {
            Assert.Inconclusive("subst is not available.");
        }

        try
        {
            ImportPlan p = new SdrppImporter().Read(drive + @"\", Targets());

            Assert.IsTrue(p.IsSdrppFolder, string.Join("\n", p.Warnings));
            Assert.AreEqual("\"131072\"", Value(p, "core", "fft.size"), string.Join("\n", p.Warnings));
            Assert.HasCount(1, p.BandPlans, string.Join("\n", p.Warnings));
            Assert.HasCount(1, p.Palettes);
            Assert.IsFalse(p.Warnings.Any(w => w.Contains("outside", StringComparison.Ordinal)), string.Join("\n", p.Warnings));
        }
        finally
        {
            RunCmd("subst", drive, "/d");
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void OtherRowsMap()
    {
        string folder = WriteFolder(new()
        {
            ["config.json"] = "{\"fftWindow\":2,\"centerTuning\":true,\"fftRate\":500,\"colorMap\":\"turbo\",\"min\":-200,\"max\":50,"
                + "\"bandPlan\":\"general\",\"bandPlanEnabled\":false}",
            ["radio_config.json"] = "{\"Radio\":{\"selectedDemodId\":5,"
                + "\"NFM\":{\"FMIFNREnabled\":true,\"fmifnrPreset\":\"NOAA APT\",\"squelchMode\":\"ctcss_mute\",\"noiseBlankerEnabled\":true,\"noiseBlankerLevel\":5},"
                + "\"CW\":{\"tone\":800.4,\"agcAttack\":50,\"agcDecay\":5},"
                + "\"WFM\":{\"squelchMode\":\"bogus\",\"deempMode\":\"75us\",\"stereo\":true,\"rds\":true},"
                + "\"AM\":{\"carrierAgc\":true}}}",
            ["rtl_sdr_config.json"] = "{\"device\":\"Generic RTL2832U OEM [00000001]\",\"devices\":{\"Generic RTL2832U OEM [00000001]\":"
                + "{\"biasT\":true,\"offsetTuning\":true,\"rtlAgc\":true,\"tunerAgc\":true,\"gain\":3,\"gainDb\":12.5,\"directSampling\":2,\"sampleRate\":1024000}}}",
            ["audio_sink_config.json"] = "{\"Radio\":{\"device\":\"Speakers (Test)\",\"devices\":{\"Speakers (Test)\":{\"sampleRate\":44100}}}}",
        });
        ImportTargets t = Targets();
        var schema = new Dictionary<SettingId, SettingDescriptor>(t.Schema);
        var device = new SettingId("source.RTL-SDR", "device");
        schema[device] = schema[device] with { Options = [new SettingOption("Generic RTL2832U OEM [00000001]", "RTL", "")] };

        ImportPlan p = new SdrppImporter().Read(folder, t with { Schema = schema });

        string all = string.Join("\n", p.Warnings);
        Assert.AreEqual("\"nuttall\"", Value(p, "core", "fft.window"), all);
        Assert.AreEqual("\"center\"", Value(p, "core", "tuning.mode"));
        Assert.AreEqual("200", Value(p, "core", "fft.rate"), "clamped to the descriptor's maximum");
        Assert.AreEqual("CW", p.RadioMode);
        Assert.AreEqual("true", Value(p, "Radio", "ifNoiseReduction", "NFM"));
        Assert.AreEqual("\"noaa_apt\"", Value(p, "Radio", "ifNoiseReductionPreset", "NFM"));
        Assert.AreEqual("\"ctcss_mute\"", Value(p, "Radio", "squelchMode", "NFM"));
        Assert.AreEqual("true", Value(p, "Radio", "noiseBlankerEnabled", "NFM"));
        Assert.AreEqual("5", Value(p, "Radio", "noiseBlankerLevel", "NFM"));
        Assert.AreEqual("800", Value(p, "Radio", "cwTone", "CW"), "an integer setting is rounded");
        Assert.AreEqual("50", Value(p, "Radio", "agcAttack", "CW"));
        Assert.AreEqual("5", Value(p, "Radio", "agcDecay", "CW"));
        Assert.IsNull(Value(p, "Radio", "squelchMode", "WFM"));
        Assert.IsTrue(p.Warnings.Any(w => w.Contains("bogus", StringComparison.Ordinal)), all);
        Assert.AreEqual("\"75us\"", Value(p, "Radio", "deemphasis", "WFM"));
        Assert.AreEqual("true", Value(p, "Radio", "stereo", "WFM"));
        Assert.AreEqual("true", Value(p, "Radio", "rds", "WFM"));
        Assert.AreEqual("true", Value(p, "Radio", "carrierAgc", "AM"));
        Assert.AreEqual("\"Generic RTL2832U OEM [00000001]\"", Value(p, "source.RTL-SDR", "device"), "a device the engine lists is selected");
        Assert.AreEqual("true", Value(p, "source.RTL-SDR", "biasT"));
        Assert.AreEqual("true", Value(p, "source.RTL-SDR", "offsetTuning"));
        Assert.AreEqual("true", Value(p, "source.RTL-SDR", "rtlAgc"));
        Assert.AreEqual("\"auto\"", Value(p, "source.RTL-SDR", "gainMode"));
        Assert.AreEqual("12.5", Value(p, "source.RTL-SDR", "gain"), "gainDb wins over the gain index");
        Assert.AreEqual("\"Q\"", Value(p, "source.RTL-SDR", "directSampling"));
        Assert.AreEqual("\"1024000\"", Value(p, "source.RTL-SDR", "sampleRate"));
        Assert.AreEqual("\"Speakers (Test)\"", Value(p, "sink.Radio.Audio", "device"));
        Assert.AreEqual("\"44100\"", Value(p, "sink.Radio.Audio", "sampleRate"));
        Assert.IsNotNull(p.Display);
        Assert.AreEqual("Turbo", p.Display.PaletteName, "a built-in palette matches whatever its case");
        Assert.AreEqual(AppDisplaySchema.MinDbLowest, p.Display.MinDb, "clamped to the display's range");
        Assert.AreEqual(AppDisplaySchema.MaxDbHighest, p.Display.MaxDb);
        Assert.AreEqual("General", p.Display.BandPlan);
        Assert.IsFalse(p.Display.BandStrip);
        Assert.IsEmpty(p.Palettes, "a built-in palette is not imported");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void OutOfRangeValuesWarn()
    {
        string folder = WriteFolder(new()
        {
            ["config.json"] = "{\"fftWindow\":7,\"frequency\":2e12,\"fftSize\":1000,\"min\":-20,\"max\":-100,\"colorMap\":\"Nope\"}",
            ["radio_config.json"] = "{\"Radio\":{\"selectedDemodId\":9}}",
            ["rtl_sdr_config.json"] = "{\"device\":\"d\",\"devices\":{\"d\":{\"gain\":29,\"directSampling\":5}}}",
        });

        ImportPlan p = new SdrppImporter().Read(folder, Targets());

        string all = string.Join("\n", p.Warnings);
        Assert.IsEmpty(p.Ops, all);
        Assert.IsNull(p.CenterHz);
        Assert.AreEqual("", p.RadioMode);
        Assert.IsNull(p.Display, "no usable display value");
        foreach (string key in new[] { "fftWindow", "frequency", "fftSize", "min and max", "selectedDemodId", "gain", "directSampling", "Nope" })
        {
            Assert.IsTrue(p.Warnings.Any(w => w.Contains(key, StringComparison.Ordinal)), $"no warning for {key}:\n{all}");
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ListedNamesAreCleanInWarnings()
    {
        string folder = CopyFixture("sdrpp-basic");
        File.WriteAllText(Path.Combine(folder, "res", "bandplans", "bad\ud800.json"), "{ not json");

        ImportPlan p = new SdrppImporter().Read(folder, Targets());

        Assert.IsTrue(p.Warnings.Any(w => w.Contains("bad", StringComparison.Ordinal)), string.Join("\n", p.Warnings));
        Assert.IsFalse(p.Warnings.Any(HasLoneSurrogate), "warnings are valid text");
        Assert.HasCount(1, p.BandPlans);
    }

    private static string WriteFolder(Dictionary<string, string> files)
    {
        string folder = TestPaths.NewTempDir("sdrpp-rows");
        foreach (KeyValuePair<string, string> f in files)
        {
            File.WriteAllText(Path.Combine(folder, f.Key), f.Value);
        }

        if (!files.ContainsKey("config.json"))
        {
            File.WriteAllText(Path.Combine(folder, "config.json"), "{}");
        }

        return folder;
    }

    private static char? FreeDriveLetter()
    {
        HashSet<char> used = [.. DriveInfo.GetDrives().Select(d => char.ToUpperInvariant(d.Name[0]))];
        for (char c = 'Z'; c >= 'M'; c--)
        {
            if (!used.Contains(c))
            {
                return c;
            }
        }

        return null;
    }

    /// <summary>Runs <c>cmd /c</c> with the arguments, bounded to 5 s (killed on timeout); returns the exit code.</summary>
    private int RunCmd(params string[] args)
    {
        var psi = new ProcessStartInfo("cmd.exe")
        {
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
        };
        psi.ArgumentList.Add("/c");
        foreach (string a in args)
        {
            psi.ArgumentList.Add(a);
        }

        using Process proc = Process.Start(psi)!;
        try
        {
            Bounded.Wait(() => proc.HasExited, Bounded.Io, string.Join(' ', args), TestContext.CancellationToken);
            return proc.ExitCode;
        }
        finally
        {
            if (!proc.HasExited)
            {
                proc.Kill();
            }
        }
    }

    private bool TryMakeFileLink(string link, string target) => RunCmd("mklink", link, target) == 0 && File.Exists(link);

    internal static void WriteHostile(string folder)
    {
        // 50 MB config.json: far over the 4 MiB limit.
        using (var fs = new FileStream(Path.Combine(folder, "config.json"), FileMode.Create, FileAccess.Write))
        {
            byte[] head = Encoding.ASCII.GetBytes("{\"frequency\": 100000000, \"pad\": \"");
            fs.Write(head);
            byte[] chunk = Encoding.ASCII.GetBytes(new string('a', 1 << 20));
            for (int i = 0; i < 50; i++)
            {
                fs.Write(chunk);
            }

            fs.Write(Encoding.ASCII.GetBytes("\"}"));
        }

        // radio_config.json nested 10 000 deep.
        var deep = new StringBuilder("{\"Radio\":");
        deep.Insert(deep.Length, "{\"a\":", 10_000).Append('1').Append('}', 10_000).Append('}');
        File.WriteAllText(Path.Combine(folder, "radio_config.json"), deep.ToString());

        // rtl_sdr_config.json: every value has the wrong type.
        File.WriteAllText(Path.Combine(folder, "rtl_sdr_config.json"),
            "{\"device\":\"X\",\"devices\":{\"X\":{\"sampleRate\":\"fast\",\"directSampling\":\"yes\",\"ppm\":\"3\",\"biasT\":1,"
            + "\"offsetTuning\":\"no\",\"rtlAgc\":null,\"tunerAgc\":\"off\",\"gain\":\"high\",\"gainDb\":[1]}}}");

        // audio_sink_config.json: a bare NaN is not JSON.
        File.WriteAllText(Path.Combine(folder, "audio_sink_config.json"), "{\"Radio\":{\"device\":\"x\",\"devices\":{\"x\":NaN}}}");

        // frequency_manager_config.json: 10 000 bookmarks, with bad frequencies and lone surrogates mixed in.
        var fm = new StringBuilder("{\"lists\":{\"Big\\ud800\":{\"showOnWaterfall\":true,\"bookmarks\":{");
        string[] bad = ["null", "\"NaN\"", "1e300", "1e999", "-5", "\"100\"", "{}"];
        for (int i = 0; i < 10_000; i++)
        {
            if (i > 0)
            {
                fm.Append(',');
            }

            string freq = i % 3 == 0 ? bad[i / 3 % bad.Length] : (100_000_000 + i).ToString(CultureInfo.InvariantCulture);
            string name = i % 5 == 0 ? $"bm\\udc00{i}" : $"bm{i}";
            string bw = i % 7 == 0 ? "1e999" : "12500";
            fm.Append(CultureInfo.InvariantCulture, $"\"{name}\":{{\"frequency\":{freq},\"bandwidth\":{bw},\"mode\":{i % 11}}}");
        }

        fm.Append("}},\"Wrong\":5,\"Also wrong\":{\"bookmarks\":[1,2]}}}");
        File.WriteAllText(Path.Combine(folder, "frequency_manager_config.json"), fm.ToString());

        // A band plan with one band whose start is above its end.
        File.WriteAllText(Path.Combine(folder, "res", "bandplans", "x.json"),
            "{\"name\":\"X\",\"bands\":[{\"name\":\"bad\",\"type\":\"x\",\"start\":200,\"end\":100},{\"name\":\"ok\",\"type\":\"x\",\"start\":100,\"end\":200}]}");
    }

    private static bool HasLoneSurrogate(string s)
    {
        for (int i = 0; i < s.Length; i++)
        {
            if (char.IsHighSurrogate(s[i]) && (i + 1 >= s.Length || !char.IsLowSurrogate(s[i + 1])))
            {
                return true;
            }

            if (char.IsLowSurrogate(s[i]) && (i == 0 || !char.IsHighSurrogate(s[i - 1])))
            {
                return true;
            }
        }

        return false;
    }

    private static void CopyDir(string from, string to, bool withRes)
    {
        Directory.CreateDirectory(to);
        foreach (string f in Directory.GetFiles(from))
        {
            File.Copy(f, Path.Combine(to, Path.GetFileName(f)));
        }

        foreach (string d in Directory.GetDirectories(from))
        {
            if (withRes || !Path.GetFileName(d).Equals("res", StringComparison.OrdinalIgnoreCase))
            {
                CopyDir(d, Path.Combine(to, Path.GetFileName(d)), true);
            }
        }
    }

    /// <summary>A directory junction (no admin rights needed), made with <c>cmd /c mklink /J</c>; the process is bounded and killed on timeout.</summary>
    private void MakeJunction(string link, string target)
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
        psi.ArgumentList.Add("/J");
        psi.ArgumentList.Add(link);
        psi.ArgumentList.Add(target);
        using Process proc = Process.Start(psi)!;
        try
        {
            Bounded.Wait(() => proc.HasExited, Bounded.Io, "mklink", TestContext.CancellationToken);
            Assert.AreEqual(0, proc.ExitCode, proc.StandardError.ReadToEnd());
        }
        finally
        {
            if (!proc.HasExited)
            {
                proc.Kill();
            }
        }
    }
}
