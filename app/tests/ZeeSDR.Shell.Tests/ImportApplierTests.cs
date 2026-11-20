// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using Microsoft.Extensions.Time.Testing;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Import;
using ZeeSDR.Shell.Palette;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class ImportApplierTests
{
    private static readonly ImportSelection DisplayOnly = new(false, false, false, true, false, false);
    private static readonly ImportSelection FilesOnly = new(false, false, false, true, false, true);

    public TestContext TestContext { get; set; } = null!;

    /// <summary>
    /// The applier wired as the app wires it: a real <see cref="MainViewModel"/> (fake engine and waterfall) whose
    /// <see cref="MainViewModel.RefreshAfterImportAsync"/> runs after every import, and a band-plan catalog over the
    /// shipped fixture plans and the import folder. Everything runs on the test thread.
    /// </summary>
    private sealed class Rig : IDisposable
    {
        private readonly CancellationToken ct;

        public Rig(TestContext tc)
        {
            ct = tc.CancellationToken;
            Engine = new FakeEngine(Time);
            Sync = new SettingsSync(Engine, Catalog);
            Paths = new AppPaths(TestPaths.NewTempDir("import"));
            Store = new AppSettingsStore(Paths, Ui, Time, _ => { });
            Panel = SettingsPanelViewModelTests.NewPanel(Engine, Catalog, Sync, Ui, Time, out _, existing: Store, applyToWaterfall: () => Main?.ApplyDisplay());
            Bookmarks = new BookmarkStore(Paths, _ => { });
            Bands = new BandPlanCatalog(PaletteProviderTests.ShippedDir, Paths.BandPlansDir, _ => { });
            Main = new MainViewModel(Engine, Catalog, Sync, Panel, Store, Bookmarks, Waterfall, () => Bands.Names, Ui, Time) { BandPlanJson = Bands.RawJson };
            Applier = new ImportApplier(Engine, Store, Bookmarks, Bands, Waterfall, Paths) { AfterApply = Main.RefreshAfterImportAsync };
            Complete(Main.InitializeAsync(new StartupOptions("cfg", "mods", null, null)));
        }

        public FakeTimeProvider Time { get; } = new(new DateTimeOffset(2026, 11, 17, 8, 0, 0, TimeSpan.Zero));

        public QueueDispatcher Ui { get; } = new();

        public FakeEngine Engine { get; }

        public SettingsCatalog Catalog { get; } = new();

        public SettingsSync Sync { get; }

        public SettingsPanelViewModel Panel { get; }

        public AppSettingsStore Store { get; }

        public AppPaths Paths { get; }

        public BookmarkStore Bookmarks { get; }

        public BandPlanCatalog Bands { get; }

        public FakeWaterfall Waterfall { get; } = new();

        public MainViewModel Main { get; }

        public ImportApplier Applier { get; }

        public ImportPlan Read(string folder) =>
            new SdrppImporter().Read(folder, ImportTargets.FromCatalog(Catalog, Main.Sources, ["General"], Waterfall.PaletteNames));

        public ImportReport Apply(ImportPlan p, ImportSelection? sel = null, IProgress<string>? progress = null) =>
            Complete(Applier.ApplyAsync(p, sel ?? ImportSelection.All, progress));

        public T Complete<T>(Task<T> t)
        {
            Bounded.Wait(() => t.IsCompleted, Bounded.Io, "import task", ct);
            return t.GetAwaiter().GetResult();
        }

        public void Complete(Task t)
        {
            Bounded.Wait(() => t.IsCompleted, Bounded.Io, "import task", ct);
            t.GetAwaiter().GetResult();
        }

        public void Dispose()
        {
            Main.Dispose();
            Panel.Dispose();
            Sync.Dispose();
            Bookmarks.Flush();
        }
    }

    private sealed class ListProgress : IProgress<string>
    {
        public List<string> Items { get; } = [];

        public void Report(string value) => Items.Add(value);
    }

    /// <summary>Applied items for the basic fixture with everything selected: ops, source, mode, centre, palette, band plan, display, 5 bookmarks.</summary>
    private static int AllItems(ImportPlan p) => p.Ops.Count + 1 + 1 + 1 + 1 + 1 + 1 + 5;

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SafeFileNameRejectsDeviceNames()
    {
        Assert.AreEqual("_NUL", ImportApplier.SafeFileName("NUL"));
        Assert.AreEqual("_com1.json", ImportApplier.SafeFileName("com1.json"));
        Assert.AreEqual("_lpt9.txt.json", ImportApplier.SafeFileName("lpt9.txt.json"));
        Assert.AreEqual("_Aux", ImportApplier.SafeFileName("Aux"));
        Assert.AreEqual("COM10", ImportApplier.SafeFileName("COM10"));
        Assert.AreEqual("_", ImportApplier.SafeFileName(".."));
        Assert.AreEqual("_", ImportApplier.SafeFileName(""));
        Assert.AreEqual("_", ImportApplier.SafeFileName("\\/:*?\"<>|"));
        Assert.AreEqual("a..b", ImportApplier.SafeFileName("a/../b"));
        Assert.AreEqual("x", ImportApplier.SafeFileName("  x. "));
        Assert.AreEqual("Zo", ImportApplier.SafeFileName("Zoë"));
        Assert.AreEqual("abc", ImportApplier.SafeFileName("ab\ud800c"));
        Assert.AreEqual(new string('a', 64), ImportApplier.SafeFileName(new string('a', 100)));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void AppliesInOrderAndReports()
    {
        using var rig = new Rig(TestContext);
        rig.Complete(rig.Main.SelectSourceAsync("File"));
        rig.Complete(rig.Main.StartStopCommand.ExecuteAsync(null));
        Assert.AreEqual(RunState.Running, rig.Main.RunState);
        ImportPlan p = rig.Read(SdrppImporterTests.Fixture("sdrpp-basic"));
        rig.Engine.ClearCalls();
        var progress = new ListProgress();

        ImportReport r = rig.Apply(p, progress: progress);

        string[] calls = rig.Engine.Calls.Where(c => c is "StopAsync" or "StartAsync" || c.StartsWith("SetValueAsync(", StringComparison.Ordinal)
            || c.StartsWith("SelectSourceAsync(", StringComparison.Ordinal) || c.StartsWith("TuneVfoAsync(", StringComparison.Ordinal)).ToArray();
        string all = string.Join("\n", calls);
        Assert.AreEqual("StopAsync", calls[0], all);
        Assert.AreEqual("SelectSourceAsync(RTL-SDR)", calls[1], all);
        Assert.DoesNotContain("StartAsync", calls, "a stopped source is not restarted");
        string[] order =
        [
            "SetValueAsync(core, fft.size, \"131072\")",
            "SetValueAsync(core, fft.rate, 30)",
            "SetValueAsync(core, fft.window, \"blackman\")",
            "SetValueAsync(core, tuning.mode, \"normal\")",
            "SetValueAsync(source.RTL-SDR, gainMode, \"manual\")",
            "SetValueAsync(source.RTL-SDR, gain, 37.2)",
            "SetValueAsync(Radio, mode, \"NFM\")",
            "SetValueAsync(Radio, bandwidth, 12500)",
            "SetValueAsync(Radio, deemphasis, \"none\")",
            "SetValueAsync(Radio, mode, \"WFM\")",
            "SetValueAsync(Radio, bandwidth, 200000)",
            "SetValueAsync(Radio, mode, \"AM\")",
            "SetValueAsync(Radio, bandwidth, 10000)",
            "SetValueAsync(sink.Radio.Audio, sampleRate, \"48000\")",
            "TuneVfoAsync((selected), 98500000)",
        ];
        int last = 1;
        foreach (string step in order)
        {
            int at = Array.IndexOf(calls, step, last + 1);
            Assert.IsGreaterThan(last, at, $"{step} not after step {last}:\n{all}");
            last = at;
        }

        int finalMode = Array.FindLastIndex(calls, c => c.StartsWith("SetValueAsync(Radio, mode,", StringComparison.Ordinal));
        Assert.AreEqual("SetValueAsync(Radio, mode, \"NFM\")", calls[finalMode], "the selected demodulator is applied last");
        Assert.IsGreaterThan(Array.IndexOf(calls, "SetValueAsync(Radio, bandwidth, 10000)"), finalMode);
        Assert.AreEqual("TuneVfoAsync((selected), 98500000)", calls[^1]);

        Assert.AreEqual(0, r.Skipped, string.Join("\n", r.Lines));
        Assert.AreEqual(AllItems(p), r.Applied, string.Join("\n", r.Lines));
        Assert.IsNotEmpty(progress.Items);

        // Files, display, bookmarks, and the main window brought up to date.
        DisplayPrefs d = rig.Store.Current.Display;
        Assert.AreEqual("MyColors", d.Palette);
        Assert.AreEqual(-100d, d.MinDb);
        Assert.AreEqual(-20d, d.MaxDb);
        Assert.IsTrue(d.AutoLevels, "auto levels stay on");
        Assert.AreEqual("MyPlan", d.BandPlan);
        Assert.IsTrue(d.BandStrip);
        Assert.IsTrue(File.Exists(Path.Combine(rig.Paths.PalettesDir, "MyColors.json")));
        Assert.IsTrue(File.Exists(Path.Combine(rig.Paths.BandPlansDir, "MyPlan.json")));
        Assert.IsNotNull(rig.Bands.Get("MyPlan"));
        Assert.IsTrue(rig.Catalog.TryGet(new SettingId(AppDisplaySchema.Owner, "palette"), out SettingDescriptor palette));
        CollectionAssert.Contains(palette.Options.Select(o => o.Value).ToArray(), "MyColors");
        Assert.IsTrue(rig.Catalog.TryGet(new SettingId(AppDisplaySchema.Owner, "bandPlan"), out SettingDescriptor plans));
        CollectionAssert.Contains(plans.Options.Select(o => o.Value).ToArray(), "MyPlan");
        Assert.AreEqual("\"MyColors\"", rig.Catalog.ValueOf(palette.Id).GetRawText());
        StringAssert.Contains(rig.Waterfall.BandPlans[^1], "PMR446");
        Assert.AreEqual(7, rig.Waterfall.Displays[^1].Palette, "MyColors is the 8th palette");
        Assert.AreEqual(5, rig.Bookmarks.Lists.Sum(l => l.Bookmarks.Count));
        Assert.AreEqual("RTL-SDR", rig.Main.SelectedSource);
        Assert.AreEqual(RunState.Stopped, rig.Main.RunState);
    }

    /// <summary>Ruling I2: an import never sets a network owner's keys (turn on, allow other computers, host, port).</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NetworkKeysRefused()
    {
        using var rig = new Rig(TestContext);
        var p = new ImportPlan
        {
            Ops =
            [
                new ImportOp(new SettingId("Rigctl Server", "enabled"), "true", "rigctl_server_config.json enabled", ImportCategory.General),
                new ImportOp(new SettingId("Rigctl Server", "allowLan"), "true", "rigctl_server_config.json", ImportCategory.General),
                new ImportOp(new SettingId("Rigctl Server", "port"), "5000", "rigctl_server_config.json port", ImportCategory.General),
            ],
        };
        rig.Engine.ClearCalls();
        ImportReport r = rig.Apply(p);
        Assert.AreEqual(0, rig.Engine.Calls.Count(c => c.Contains("Rigctl Server", StringComparison.Ordinal)), string.Join(" | ", rig.Engine.Calls));
        Assert.AreEqual(3, r.Skipped, string.Join("\n", r.Lines));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void FailureOfOneOpContinues()
    {
        using var rig = new Rig(TestContext);
        ImportPlan p = rig.Read(SdrppImporterTests.Fixture("sdrpp-basic"));
        rig.Engine.FailNext("SetValueAsync", EngineStatus.OutOfRange, "too far");

        ImportReport r = rig.Apply(p);

        Assert.AreEqual(1, r.Skipped, string.Join("\n", r.Lines));
        Assert.AreEqual(AllItems(p) - 1, r.Applied, string.Join("\n", r.Lines));
        Assert.IsTrue(r.Lines.Any(l => l.Contains("fftSize", StringComparison.Ordinal) && l.Contains("too far", StringComparison.Ordinal)), string.Join("\n", r.Lines));
        Assert.AreEqual(1, rig.Engine.CountCalls("TuneVfoAsync"));
        Assert.AreEqual("MyColors", rig.Store.Current.Display.Palette);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NeverOverwritesPaletteFiles()
    {
        using var rig = new Rig(TestContext);
        ImportPlan p = rig.Read(SdrppImporterTests.Fixture("sdrpp-basic"));
        Directory.CreateDirectory(rig.Paths.PalettesDir);
        Directory.CreateDirectory(rig.Paths.BandPlansDir);
        string oldPalette = Path.Combine(rig.Paths.PalettesDir, "MyColors.json");
        string oldPlan = Path.Combine(rig.Paths.BandPlansDir, "MyPlan.json");
        File.WriteAllText(oldPalette, "original palette");
        File.WriteAllText(oldPlan, "original plan");

        ImportReport r = rig.Apply(p, FilesOnly);

        Assert.AreEqual(0, r.Skipped, string.Join("\n", r.Lines));
        Assert.AreEqual("original palette", File.ReadAllText(oldPalette));
        Assert.AreEqual("original plan", File.ReadAllText(oldPlan));
        Assert.AreEqual(p.Palettes[0].Json, File.ReadAllText(Path.Combine(rig.Paths.PalettesDir, "MyColors (2).json")));
        Assert.AreEqual(p.BandPlans[0].Json, File.ReadAllText(Path.Combine(rig.Paths.BandPlansDir, "MyPlan (2).json")));
        Assert.AreEqual(1, rig.Waterfall.Calls.Count(c => c.StartsWith("ImportPalette(", StringComparison.Ordinal)));

        // The palette is there now: importing it again neither writes nor imports another copy.
        rig.Apply(p, DisplayOnly);
        Assert.IsFalse(File.Exists(Path.Combine(rig.Paths.PalettesDir, "MyColors (3).json")));
        Assert.AreEqual(1, rig.Waterfall.Calls.Count(c => c.StartsWith("ImportPalette(", StringComparison.Ordinal)));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void HostileNamesStayInsideTheirFolders()
    {
        using var rig = new Rig(TestContext);
        const string plan = "{\"name\":\"..\\\\..\\\\NUL\",\"bands\":[{\"name\":\"a\",\"start\":1,\"end\":2}]}";
        const string palette = "{\"name\":\"../../CON\",\"map\":[\"#000000\",\"#FFFFFF\"]}";
        var p = new ImportPlan
        {
            IsSdrppFolder = true,
            BandPlans = [(@"..\..\NUL", plan)],
            Palettes = [("../../CON", palette)],
        };

        ImportReport r = rig.Apply(p, FilesOnly);

        Assert.AreEqual(0, r.Skipped, string.Join("\n", r.Lines));
        Assert.AreEqual("_CON.json", Path.GetFileName(Directory.GetFiles(rig.Paths.PalettesDir).Single()));
        Assert.AreEqual("_NUL.json", Path.GetFileName(Directory.GetFiles(rig.Paths.BandPlansDir).Single()));
        string parent = Path.GetDirectoryName(rig.Paths.Root)!;
        Assert.IsEmpty(Directory.GetFiles(parent, "*.json"), "nothing above the shell folder");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ReimportedBandPlanReachesTheDisplay()
    {
        using var rig = new Rig(TestContext);
        ImportPlan p = rig.Read(SdrppImporterTests.Fixture("sdrpp-basic"));
        rig.Apply(p, FilesOnly);
        StringAssert.Contains(rig.Waterfall.BandPlans[^1], "PMR446");

        // The same plan name, new content: the newer file wins and the renderer gets it.
        string changed = p.BandPlans[0].Json.Replace("PMR446", "PMR446 new", StringComparison.Ordinal);
        rig.Apply(new ImportPlan { IsSdrppFolder = true, BandPlans = [("MyPlan", changed)], Display = new DisplayPrefsPatch(BandPlan: "MyPlan") }, FilesOnly);

        StringAssert.Contains(rig.Waterfall.BandPlans[^1], "PMR446 new");
        using JsonDocument doc = JsonDocument.Parse(rig.Bands.RawJson("MyPlan")!);
        Assert.IsTrue(doc.RootElement.GetProperty("bands").EnumerateArray().Any(b => b.GetProperty("name").GetString() == "PMR446 new"));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void FailedWriteLeavesNoPartialFiles()
    {
        using var rig = new Rig(TestContext);
        ImportPlan p = rig.Read(SdrppImporterTests.Fixture("sdrpp-basic"));
        int attempts = 0;
        rig.Applier.WriteFaultForTests = _ =>
        {
            attempts++;
            throw new IOException("There is not enough space on the disk.");
        };

        ImportReport r = rig.Apply(p, FilesOnly);

        Assert.AreEqual(2, attempts, "one attempt per file, no retry under another name");
        Assert.AreEqual(2, r.Skipped, string.Join("\n", r.Lines));
        Assert.IsTrue(r.Lines.Any(l => l.Contains("MyColors", StringComparison.Ordinal)), string.Join("\n", r.Lines));
        Assert.IsTrue(r.Lines.Any(l => l.Contains("MyPlan", StringComparison.Ordinal)), string.Join("\n", r.Lines));
        foreach (string dir in new[] { rig.Paths.PalettesDir, rig.Paths.BandPlansDir })
        {
            Assert.IsEmpty(Directory.Exists(dir) ? Directory.GetFiles(dir) : [], "no partial or temporary file is left");
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void IdenticalReimportWritesNothing()
    {
        using var rig = new Rig(TestContext);
        ImportPlan p = rig.Read(SdrppImporterTests.Fixture("sdrpp-basic"));
        rig.Apply(p, FilesOnly);

        ImportReport again = rig.Apply(p, FilesOnly);

        Assert.AreEqual(0, again.Skipped, string.Join("\n", again.Lines));
        Assert.HasCount(1, Directory.GetFiles(rig.Paths.BandPlansDir), "the same plan is not saved twice");
        Assert.HasCount(1, Directory.GetFiles(rig.Paths.PalettesDir));
        Assert.IsTrue(again.Lines.Any(l => l.Contains("MyPlan", StringComparison.Ordinal) && l.Contains("already", StringComparison.Ordinal)), string.Join("\n", again.Lines));
    }

    /// <summary>The radio's mode as the engine holds it now.</summary>
    private static string ModeNow(Rig rig) => rig.Complete(rig.Engine.GetValueJsonAsync("Radio", "mode")).Value ?? "";

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void MissingSelectedDemodRestoresTheUsersMode()
    {
        // B-I2: demodulator blocks but no usable selectedDemodId (an older SDR++, a hand edit): each block switches the
        // mode to apply its settings, so the import must put the user's own mode back rather than end in the last one.
        using var rig = new Rig(TestContext);
        Assert.IsTrue(rig.Complete(rig.Engine.SetValueAsync("Radio", "mode", "\"USB\"")).Ok);
        foreach (string? id in new[] { null, "\"two\"", "99" })
        {
            string folder = SdrppImporterTests.CopyFixture("sdrpp-basic");
            string radio = Path.Combine(folder, "radio_config.json");
            string text = File.ReadAllText(radio);
            text = id is null ? text.Replace(",\n    \"selectedDemodId\": 0", "", StringComparison.Ordinal).Replace(",\r\n    \"selectedDemodId\": 0", "", StringComparison.Ordinal)
                : text.Replace("\"selectedDemodId\": 0", "\"selectedDemodId\": " + id, StringComparison.Ordinal);
            File.WriteAllText(radio, text);
            ImportPlan p = rig.Read(folder);
            Assert.AreEqual("", p.RadioMode, $"selectedDemodId {id ?? "missing"} gives no mode");
            Assert.IsTrue(p.Ops.Any(o => o.Demod is not null), "the demodulator blocks are still imported");

            ImportReport r = rig.Apply(p);

            Assert.AreEqual("\"USB\"", ModeNow(rig), $"selectedDemodId {id ?? "missing"}:\n" + string.Join("\n", r.Lines));
            Assert.AreEqual(0, r.Skipped, string.Join("\n", r.Lines));
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void RefusedSelectedModeRestoresTheUsersMode()
    {
        // The intended mode is refused: the radio goes back to the user's mode, never stays on the last demodulator.
        using var rig = new Rig(TestContext);
        Assert.IsTrue(rig.Complete(rig.Engine.SetValueAsync("Radio", "mode", "\"USB\"")).Ok);
        ImportPlan read = rig.Read(SdrppImporterTests.Fixture("sdrpp-basic"));
        var p = new ImportPlan { Ops = read.Ops, RadioMode = "NoSuchMode", IsSdrppFolder = true };

        ImportReport r = rig.Apply(p);

        Assert.AreEqual("\"USB\"", ModeNow(rig), string.Join("\n", r.Lines));
        Assert.IsTrue(r.Lines.Any(l => l.Contains("NoSuchMode", StringComparison.Ordinal)), string.Join("\n", r.Lines));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void UnreadableModeSkipsDemodulatorSettings()
    {
        // Without the user's mode to go back to, the per-demodulator settings are skipped rather than leave the radio in one.
        using var rig = new Rig(TestContext);
        Assert.IsTrue(rig.Complete(rig.Engine.SetValueAsync("Radio", "mode", "\"USB\"")).Ok);
        ImportPlan read = rig.Read(SdrppImporterTests.Fixture("sdrpp-basic"));
        var p = new ImportPlan { Ops = read.Ops, IsSdrppFolder = true };
        int demodOps = p.Ops.Count(o => o.Demod is not null);
        rig.Engine.ClearCalls();
        rig.Engine.FailNext("GetValueJsonAsync", EngineStatus.Unavailable, "busy");

        ImportReport r = rig.Apply(p);

        Assert.AreEqual("\"USB\"", ModeNow(rig), string.Join("\n", r.Lines));
        Assert.AreEqual(demodOps, r.Skipped, string.Join("\n", r.Lines));
        Assert.IsFalse(rig.Engine.Calls.Any(c => c.StartsWith("SetValueAsync(Radio, mode,", StringComparison.Ordinal)), string.Join("\n", rig.Engine.Calls));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void DisplayPatchNamesAPlanThatWasNotImported()
    {
        using var rig = new Rig(TestContext);
        ImportPlan p = rig.Read(SdrppImporterTests.Fixture("sdrpp-basic"));

        ImportReport r = rig.Apply(p, DisplayOnly);

        Assert.AreEqual("General", rig.Store.Current.Display.BandPlan);
        Assert.IsTrue(r.Lines.Any(l => l.Contains("MyPlan", StringComparison.Ordinal) && l.Contains("wasn't imported", StringComparison.Ordinal)), string.Join("\n", r.Lines));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void BookmarkCountIsWhatWasAdded()
    {
        using var rig = new Rig(TestContext);
        ImportPlan p = rig.Read(SdrppImporterTests.Fixture("sdrpp-basic"));
        var bookmarksOnly = new ImportSelection(false, false, false, false, true, false);

        ImportReport first = rig.Apply(p, bookmarksOnly);
        ImportReport second = rig.Apply(p, bookmarksOnly);

        Assert.AreEqual(5, first.Applied);
        Assert.AreEqual(0, second.Applied, "every bookmark was already there");
        Assert.IsTrue(second.Lines.Any(l => l.Contains("0 bookmarks", StringComparison.Ordinal)), string.Join("\n", second.Lines));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ReportCountsEachKindSeparately()
    {
        using var rig = new Rig(TestContext);
        ImportPlan p = rig.Read(SdrppImporterTests.Fixture("sdrpp-basic"));

        ImportReport r = rig.Apply(p);

        Assert.AreEqual(5, r.Bookmarks, string.Join("\n", r.Lines));
        Assert.AreEqual(1, r.ColourSchemes, string.Join("\n", r.Lines));
        Assert.AreEqual(1, r.BandPlans, string.Join("\n", r.Lines));
        Assert.AreEqual(r.Applied - 7, r.Settings, "settings are what is left: no bookmarks, colour schemes or band plans");
        Assert.IsGreaterThan(0, r.Settings);
    }
}
