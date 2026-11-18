// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.Extensions.Time.Testing;
using ZeeSDR.Shell.Import;
using ZeeSDR.Shell.Palette;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Shell.Waterfall;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class ImportViewModelTests
{
    public TestContext TestContext { get; set; } = null!;

    /// <summary>An <see cref="ImportViewModel"/> over a real applier (fake engine and waterfall, stores in a temporary folder).</summary>
    internal sealed class Rig
    {
        private readonly CancellationToken ct;

        public Rig(TestContext tc, SdrppImporter? importer = null)
        {
            ct = tc.CancellationToken;
            Paths = new AppPaths(TestPaths.NewTempDir("import-vm"));
            Store = new AppSettingsStore(Paths, Ui, Time, _ => { });
            Bookmarks = new BookmarkStore(Paths, _ => { });
            Bands = new BandPlanCatalog(PaletteProviderTests.ShippedDir, Paths.BandPlansDir, _ => { });
            Applier = new ImportApplier(Engine, Store, Bookmarks, Bands, Waterfall, Paths);
            Vm = new ImportViewModel(importer ?? new SdrppImporter(), Applier, Picker, SdrppImporterTests.Targets);
        }

        public FakeTimeProvider Time { get; } = new(new DateTimeOffset(2026, 11, 17, 8, 0, 0, TimeSpan.Zero));

        public QueueDispatcher Ui { get; } = new();

        public FakeEngine Engine { get; } = new();

        public FakeWaterfall Waterfall { get; } = new();

        public SettingViewModelTests.FakePicker Picker { get; } = new();

        public AppPaths Paths { get; }

        public AppSettingsStore Store { get; }

        public BookmarkStore Bookmarks { get; }

        public BandPlanCatalog Bands { get; }

        public ImportApplier Applier { get; }

        public ImportViewModel Vm { get; }

        public void Run(Task t)
        {
            Bounded.Wait(() => t.IsCompleted, Bounded.Io, "import task", ct);
            t.GetAwaiter().GetResult();
        }
    }

    /// <summary>Records the thread <see cref="Read"/> ran on and whether the view-model was busy meanwhile.</summary>
    private sealed class StubImporter(ImportPlan result) : SdrppImporter
    {
        public ImportViewModel? Vm { get; set; }

        public int Thread { get; private set; }

        public bool BusyWhileRunning { get; private set; }

        public string? Folder { get; private set; }

        public override ImportPlan Read(string folder, ImportTargets targets)
        {
            Thread = Environment.CurrentManagedThreadId;
            BusyWhileRunning = Vm?.IsBusy ?? false;
            Folder = folder;
            return result;
        }
    }

    /// <summary>A folder read that doesn't return until released (an offline mapped drive).</summary>
    private sealed class HangingImporter : SdrppImporter, IDisposable
    {
        public ManualResetEventSlim Release { get; } = new();

        public override ImportPlan Read(string folder, ImportTargets targets)
        {
            Release.Wait(TimeSpan.FromSeconds(20));
            return new ImportPlan { IsSdrppFolder = true };
        }

        public void Dispose() => Release.Dispose();
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void PreviewThatNeverAnswersGivesUp()
    {
        // Final review M4: a folder on a share that went offline must not keep the dialog busy (and unclosable) for minutes.
        using var stub = new HangingImporter();
        var rig = new Rig(TestContext, stub);
        rig.Vm.PreviewTimeout = TimeSpan.FromMilliseconds(300);
        rig.Vm.FolderPath = @"C:\SDR++";

        rig.Run(rig.Vm.PreviewCommand.ExecuteAsync(null));

        Assert.IsFalse(rig.Vm.IsBusy);
        Assert.IsNull(rig.Vm.Plan);
        StringAssert.Contains(rig.Vm.FolderError, "didn't answer");
        stub.Release.Set();
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void PreviewRunsOffUiThread()
    {
        var plan = new ImportPlan { IsSdrppFolder = true };
        var stub = new StubImporter(plan);
        var rig = new Rig(TestContext, stub);
        stub.Vm = rig.Vm;
        rig.Vm.FolderPath = @"C:\SDR++";
        int testThread = Environment.CurrentManagedThreadId;
        var changes = new List<(string? Name, int Thread)>();
        rig.Vm.PropertyChanged += (_, e) => changes.Add((e.PropertyName, Environment.CurrentManagedThreadId));
        SynchronizationContext? before = SynchronizationContext.Current;
        SynchronizationContext.SetSynchronizationContext(new DispatcherContext(rig.Ui)); // the UI thread, as in the app
        try
        {
            Task t = rig.Vm.PreviewCommand.ExecuteAsync(null);
            Bounded.Wait(() =>
            {
                rig.Ui.RunAll();
                return t.IsCompleted;
            }, Bounded.Io, "preview", TestContext.CancellationToken);
            t.GetAwaiter().GetResult();
        }
        finally
        {
            SynchronizationContext.SetSynchronizationContext(before);
        }

        Assert.AreEqual(@"C:\SDR++", stub.Folder);
        Assert.AreNotEqual(testThread, stub.Thread, "the folder is read on the thread pool");
        Assert.IsTrue(stub.BusyWhileRunning, "busy while it reads");
        Assert.IsFalse(rig.Vm.IsBusy);
        Assert.AreSame(plan, rig.Vm.Plan);
        Assert.IsNull(rig.Vm.FolderError);
        Assert.IsTrue(changes.Any(c => c.Name == nameof(ImportViewModel.Plan)));
        Assert.IsTrue(changes.Any(c => c.Name == nameof(ImportViewModel.IsBusy)));
        Assert.IsTrue(changes.All(c => c.Thread == testThread), "every change is made on the UI thread");
    }

    /// <summary>A single-threaded context: continuations are queued on the test's dispatcher and run by its pump.</summary>
    private sealed class DispatcherContext(QueueDispatcher ui) : SynchronizationContext
    {
        public override void Post(SendOrPostCallback d, object? state) => ui.Post(() => d(state));

        public override void Send(SendOrPostCallback d, object? state) => d(state);

        public override SynchronizationContext CreateCopy() => this;
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SummariesCountItems()
    {
        var plan = new ImportPlan
        {
            IsSdrppFolder = true,
            Ops =
            [
                new(new SettingId("core", "tuning.mode"), "\"normal\"", "config.json centerTuning", ImportCategory.General),
                new(new SettingId("Radio", "bandwidth"), "12500", "radio_config.json Radio.NFM.bandwidth", ImportCategory.Radio, "NFM"),
                new(new SettingId("source.RTL-SDR", "ppm"), "3", "rtl_sdr_config.json ppm", ImportCategory.Source),
                new(new SettingId("core", "fft.size"), "\"65536\"", "config.json fftSize", ImportCategory.Display),
            ],
            RadioMode = "NFM",
            CenterHz = 100e6,
            Source = "RTL-SDR",
            Display = new DisplayPrefsPatch(MinDb: -100, MaxDb: -20),
            Bookmarks = [new BookmarkList("General", true, [new Bookmark("FM", 98.5e6, null, "WFM", "General")])],
            BandPlans = [("A", "{}"), ("B", "{}")],
        };
        var rig = new Rig(TestContext, new StubImporter(plan));
        rig.Vm.FolderPath = @"C:\SDR++";

        rig.Run(rig.Vm.PreviewCommand.ExecuteAsync(null));

        Assert.AreEqual("4 radio settings", rig.Vm.RadioSummary);
        Assert.AreEqual("2 source settings", rig.Vm.SourceSummary);
        Assert.AreEqual("Nothing to import", rig.Vm.AudioSummary);
        Assert.AreEqual("3 display settings", rig.Vm.DisplaySummary);
        Assert.AreEqual("1 bookmark in 1 list", rig.Vm.BookmarksSummary);
        Assert.AreEqual("2 band plans", rig.Vm.BandPlansSummary);
        Assert.IsTrue(rig.Vm.IncludeRadio && rig.Vm.IncludeSource && rig.Vm.IncludeDisplay && rig.Vm.IncludeBookmarks && rig.Vm.IncludeBandPlans);
        Assert.IsFalse(rig.Vm.IncludeAudio, "nothing to import there");
        Assert.IsTrue(rig.Vm.ApplyCommand.CanExecute(null));

        // The real fixture.
        var real = new Rig(TestContext);
        real.Vm.FolderPath = SdrppImporterTests.Fixture("sdrpp-basic");
        real.Run(real.Vm.PreviewCommand.ExecuteAsync(null));
        Assert.AreEqual("5 bookmarks in 2 lists", real.Vm.BookmarksSummary);
        Assert.AreEqual("1 band plan", real.Vm.BandPlansSummary);
        Assert.AreEqual("1 audio setting", real.Vm.AudioSummary);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ApplyUsesTheSelectionAndShowsTheReport()
    {
        var rig = new Rig(TestContext);
        rig.Picker.NextFolder = SdrppImporterTests.Fixture("sdrpp-basic");

        rig.Run(rig.Vm.BrowseCommand.ExecuteAsync(null));
        Assert.AreEqual(SdrppImporterTests.Fixture("sdrpp-basic"), rig.Vm.FolderPath);
        Assert.IsNotNull(rig.Vm.Plan, "choosing a folder previews it");
        rig.Vm.IncludeSource = false;
        rig.Vm.IncludeBookmarks = false;

        rig.Run(rig.Vm.ApplyCommand.ExecuteAsync(null));

        Assert.IsNotNull(rig.Vm.Report);
        Assert.IsGreaterThan(0, rig.Vm.Report.Applied);
        Assert.IsFalse(rig.Vm.IsBusy);
        Assert.AreEqual(0, rig.Engine.CountCalls("SelectSourceAsync"));
        Assert.IsFalse(rig.Engine.Calls.Any(c => c.Contains("source.RTL-SDR", StringComparison.Ordinal)));
        Assert.IsTrue(rig.Engine.Calls.Any(c => c.StartsWith("SetValueAsync(Radio, bandwidth", StringComparison.Ordinal)));
        Assert.IsEmpty(rig.Bookmarks.Lists.SelectMany(l => l.Bookmarks));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NetworkOrDeviceFolderIsRefusedWithoutReading()
    {
        var stub = new StubImporter(new ImportPlan { IsSdrppFolder = true });
        var rig = new Rig(TestContext, stub);
        foreach (string folder in new[] { @"\\nas\sdrpp", @"\\?\C:\sdrpp", @"\\.\PhysicalDrive0", "sdrpp" })
        {
            rig.Vm.FolderPath = folder;
            rig.Run(rig.Vm.PreviewCommand.ExecuteAsync(null));

            Assert.IsNull(stub.Folder, $"{folder} was never read");
            Assert.IsNull(rig.Vm.Plan, folder);
            Assert.IsNotNull(rig.Vm.FolderError, folder);
        }

        Assert.AreEqual(LocalFilePath.NetworkFolder, PreviewError(rig, @"\\nas\sdrpp"));
        Assert.AreEqual(LocalFilePath.NotFullFolder, PreviewError(rig, "sdrpp"));

        // A quoted, slash-separated local path is cleaned up before it is read.
        rig.Vm.FolderPath = "\"C:/SDR++/\"";
        rig.Run(rig.Vm.PreviewCommand.ExecuteAsync(null));
        Assert.AreEqual(@"C:\SDR++", stub.Folder);
        Assert.IsNotNull(rig.Vm.Plan);
    }

    private static string? PreviewError(Rig rig, string folder)
    {
        rig.Vm.FolderPath = folder;
        rig.Run(rig.Vm.PreviewCommand.ExecuteAsync(null));
        return rig.Vm.FolderError;
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ResetGoesBackToTheFirstPage()
    {
        var rig = new Rig(TestContext);
        rig.Vm.FolderPath = SdrppImporterTests.Fixture("sdrpp-basic");
        rig.Run(rig.Vm.PreviewCommand.ExecuteAsync(null));
        Assert.IsNotNull(rig.Vm.Plan);
        rig.Run(rig.Vm.ApplyCommand.ExecuteAsync(null));
        Assert.IsNotNull(rig.Vm.Report);

        rig.Vm.Reset();

        Assert.IsNull(rig.Vm.Plan);
        Assert.IsNull(rig.Vm.Report);
        Assert.IsNull(rig.Vm.FolderError);
        Assert.IsEmpty(rig.Vm.Warnings);
        Assert.IsFalse(rig.Vm.ApplyCommand.CanExecute(null), "nothing to apply until the next preview");
        Assert.AreEqual(SdrppImporterTests.Fixture("sdrpp-basic"), rig.Vm.FolderPath, "the folder is kept for the next time");
    }
}
