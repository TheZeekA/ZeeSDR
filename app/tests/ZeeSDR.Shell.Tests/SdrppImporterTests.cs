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

    /// <summary>The targets of the fake engine's schema (<c>Fixtures/schema-v2.json</c>): sources File and RTL-SDR, General shipped, the 7 built-in palettes.</summary>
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

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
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

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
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

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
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
        Assert.IsLessThanOrEqualTo(BookmarkStore.MaxShown, count);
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

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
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

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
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

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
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
            Bounded.Wait(() => proc.HasExited, TimeSpan.FromSeconds(5), "mklink", TestContext.CancellationToken);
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
