// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using Microsoft.Extensions.Time.Testing;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Shell.Waterfall;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class MainViewModelTests
{
    private static string[] A(params string[] items) => items;

    private const string Garbage = "Type a frequency like 100.3 or 7074k";

    public TestContext TestContext { get; set; } = null!;

    /// <summary>
    /// A <see cref="MainViewModel"/> over the fake engine, a real catalog, sync, panel and stores (the settings store is
    /// never loaded, so it never touches the disk; bookmarks live in a temporary folder) and a <see cref="FakeWaterfall"/>.
    /// Everything runs on the test thread, which is the dispatcher's UI thread.
    /// </summary>
    internal sealed class MainRig : IDisposable
    {
        private static readonly TimeSpan Wait = Bounded.Io;
        private readonly CancellationToken ct;

        /// <param name="storesShareFolder">The settings store also lives in <see cref="Paths"/> (not loaded: the test loads it).</param>
        public MainRig(TestContext tc, Action<FakeEngine>? setup = null, bool storesShareFolder = false)
        {
            ct = tc.CancellationToken;
            Engine = new FakeEngine(Time);
            setup?.Invoke(Engine);
            Sync = new SettingsSync(Engine, Catalog);
            Paths = new AppPaths(TestPaths.NewTempDir("main"));
            AppSettingsStore? existing = storesShareFolder ? new AppSettingsStore(Paths, Ui, Time, _ => { }) : null;
            Panel = SettingsPanelViewModelTests.NewPanel(Engine, Catalog, Sync, Ui, Time, out AppSettingsStore store, existing: existing,
                applyToWaterfall: () => Main?.ApplyDisplay());
            Store = store;
            Bookmarks = new BookmarkStore(Paths, _ => { });
            Main = new MainViewModel(Engine, Catalog, Sync, Panel, Store, Bookmarks, Waterfall, () => ["General", "Amateur"], Ui, Time);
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

        public FakeWaterfall Waterfall { get; } = new();

        public MainViewModel Main { get; }

        public StartupResult Init(StartupOptions? o = null) =>
            Complete(Main.InitializeAsync(o ?? new StartupOptions("cfg", "mods", null, null)));

        public T Complete<T>(Task<T> t)
        {
            Bounded.Wait(() => t.IsCompleted, Wait, "view-model task", ct);
            return t.GetAwaiter().GetResult();
        }

        public void Complete(Task t)
        {
            Bounded.Wait(() => t.IsCompleted, Wait, "view-model task", ct);
            t.GetAwaiter().GetResult();
        }

        /// <summary>Starts the selected source (the fake starts at once) and checks it runs.</summary>
        public void Start()
        {
            Complete(Main.StartStopCommand.ExecuteAsync(null));
            Assert.AreEqual(RunState.Running, Main.RunState);
        }

        public string[] CallsOf(params string[] methods) =>
            Engine.Calls.Where(c => methods.Any(m => c == m || c.StartsWith(m + "(", StringComparison.Ordinal))).ToArray();

        public void Dispose()
        {
            Main.Dispose();
            Panel.Dispose();
            Sync.Dispose();
            Bookmarks.Flush();
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void InitializeLoadsSourcesAndFrequency()
    {
        using var rig = new MainRig(TestContext);
        MainViewModel m = rig.Main;

        StartupResult r = rig.Init();

        Assert.IsTrue(r.Ok, r.Message);
        StringAssert.StartsWith(rig.Engine.Calls[0], "InitAsync(cfg, mods)");
        CollectionAssert.AreEqual(A("File", "RTL-SDR"), m.Sources.ToArray());
        Assert.AreEqual("File", m.SelectedSource);
        Assert.AreEqual("File", rig.Panel.SelectedSource, "the panel shows the selected source's settings");
        Assert.AreEqual(100_000_000d, m.TunedHz);
        Assert.AreEqual("100.000 000 MHz", m.TunedText);
        Assert.AreEqual(RunState.Stopped, m.RunState);
        Assert.AreEqual(0, rig.Engine.CountCalls("StartAsync"), "no auto-start");
        Assert.IsNotNull(m.Mode);
        Assert.AreEqual(Tier.Simple, m.Tier);

        // The VFO moves and the centre retunes: the tuned frequency follows both.
        rig.Engine.Emit(new EngineEvent(EngineEventType.VfoChanged, "Radio",
            rig.Engine.ListVfosJson.Replace("\"offsetHz\":0", "\"offsetHz\":300000", StringComparison.Ordinal)[1..^1]));
        Assert.AreEqual("100.300 000 MHz", m.TunedText);
        rig.Engine.Emit(new EngineEvent(EngineEventType.FrequencyChanged, "core", "{\"hz\":7000000,\"locked\":true}"));
        Assert.AreEqual(7_300_000d, m.TunedHz);
        Assert.IsTrue(m.CenterLocked);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SlowStartKeepsUiResponsiveAndIgnoresRepeats()
    {
        using var rig = new MainRig(TestContext, e => e.StartDelay = TimeSpan.FromSeconds(2));
        MainViewModel m = rig.Main;
        rig.Init();

        m.StartStopCommand.Execute(null);
        Assert.AreEqual(RunState.Starting, m.RunState);

        m.StartStopCommand.Execute(null);
        m.StartStopCommand.Execute(null);
        m.StartStopCommand.Execute(null);
        Assert.AreEqual(1, rig.Engine.CountCalls("StartAsync"), "repeats while starting are ignored");

        var sw = Stopwatch.StartNew();
        rig.Ui.RunAll();
        Assert.IsLessThan(1000, sw.ElapsedMilliseconds, "nothing blocks the dispatcher");
        Assert.AreEqual(RunState.Starting, m.RunState);

        rig.Time.Advance(TimeSpan.FromSeconds(2));
        Bounded.Wait(() => m.RunState == RunState.Running, Bounded.Io, "running after the delay", TestContext.CancellationToken);
        Assert.AreEqual(1, rig.Engine.CountCalls("StartAsync"));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void StopIsEnabledOnceRunningEvenWhileTheStartCallIsStillOut()
    {
        // CI (no audio devices): SOURCE_STARTED arrived while zse_start had not yet returned. The button read "Stop"
        // (RunState Running) but the command was still executing, so it was disabled: label and state disagreed.
        using var rig = new MainRig(TestContext, e => e.StartDelay = TimeSpan.FromSeconds(2));
        MainViewModel m = rig.Main;
        rig.Init();

        m.StartStopCommand.Execute(null);
        Assert.AreEqual(RunState.Starting, m.RunState);
        Assert.IsFalse(m.StartStopCommand.CanExecute(null), "disabled while starting");

        rig.Engine.Emit(new EngineEvent(EngineEventType.SourceStarted, "File", "{}"));
        Assert.AreEqual(RunState.Running, m.RunState, "the button reads Stop");
        Assert.IsTrue(m.StartStopCommand.CanExecute(null), "and Stop can be pressed");

        // Pressed now (twice), the stop waits for the start to finish, then runs once (queued, not lost, not doubled).
        m.StartStopCommand.Execute(null);
        m.StartStopCommand.Execute(null);
        Assert.AreEqual(0, rig.Engine.CountCalls("StopAsync"), "not before the start has returned");
        rig.Time.Advance(TimeSpan.FromSeconds(2));
        Bounded.Wait(() => m.RunState == RunState.Stopped, Bounded.Io, "stopped after the start returned", TestContext.CancellationToken);
        Assert.AreEqual(1, rig.Engine.CountCalls("StartAsync"));
        Assert.AreEqual(1, rig.Engine.CountCalls("StopAsync"));
        Assert.IsTrue(m.StartStopCommand.CanExecute(null), "Start can be pressed again");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SaveFailuresReachTheUserOncePerEpisode()
    {
        using var rig = new MainRig(TestContext, storesShareFolder: true);
        Directory.CreateDirectory(rig.Paths.Root);
        File.WriteAllText(rig.Paths.ShellJson, "{}");
        File.WriteAllText(rig.Paths.BookmarksJson, "{\"version\":1,\"lists\":[]}");
        rig.Store.Load();
        rig.Init();
        rig.Ui.RunAll();
        int shown = 0;
        rig.Main.Notifications.Visible.CollectionChanged += (_, e) =>
        {
            if (e.Action == System.Collections.Specialized.NotifyCollectionChangedAction.Add)
            {
                shown++;
            }
        };

        using (new FileStream(rig.Paths.ShellJson, FileMode.Open, FileAccess.ReadWrite, FileShare.None))
        using (new FileStream(rig.Paths.BookmarksJson, FileMode.Open, FileAccess.ReadWrite, FileShare.None))
        {
            for (int i = 0; i < 2; i++)
            {
                bool first = i == 0;
                rig.Store.Update(a => a.FirstRunCompleted = first);
                rig.Store.Flush();
                rig.Bookmarks.Add(new Bookmark("b" + i, 7e6 + i, null, null, "L"));
                rig.Bookmarks.Flush();
            }

            // The bookmark store raises its failure on a thread-pool thread: nothing UI-side happens until the UI thread runs.
            Assert.IsFalse(rig.Main.Notifications.Visible.Any(n => n.Id.Contains("save", StringComparison.Ordinal)),
                "the failures are marshalled to the UI thread");
            Bounded.Wait(() => rig.Ui.PendingCount > 0, Bounded.Io, "the failure posts", TestContext.CancellationToken);
            rig.Ui.RunAll();
        }

        string[] ids = [.. rig.Main.Notifications.Visible.Select(n => n.Id)];
        CollectionAssert.Contains(ids, "settings-save-failed");
        CollectionAssert.Contains(ids, "bookmarks-save-failed");
        Assert.AreEqual(2, shown, "one notification per store for the whole failure episode");
        ShellNotification bm = rig.Main.Notifications.Visible.Single(n => n.Id == "bookmarks-save-failed");
        StringAssert.Contains(bm.Message, "bookmarks");
        Assert.AreEqual(NotificationSeverity.Warning, bm.Severity);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void DeviceLostShowsNotificationAndStops()
    {
        using var rig = new MainRig(TestContext);
        MainViewModel m = rig.Main;
        rig.Init();
        rig.Complete(m.SelectSourceAsync("RTL-SDR"));
        rig.Start();
        rig.Engine.Emit(new EngineEvent(EngineEventType.Telemetry, "Radio", "{\"owner\":\"Radio\",\"key\":\"signalDbfs\",\"value\":-42.0}"));
        Assert.AreNotEqual("Signal —", m.Status.SignalText);

        rig.Engine.Emit([
            new EngineEvent(EngineEventType.DeviceLost, "RTL-SDR", "{\"message\":\"unplugged\",\"code\":-1}"),
            new EngineEvent(EngineEventType.SourceStopped, "RTL-SDR", "{\"reason\":\"lost\"}"),
        ]);

        Assert.AreEqual(RunState.Stopped, m.RunState, "the Start button is back to start");
        ShellNotification n = m.Notifications.Visible[0];
        Assert.AreEqual("device-lost", n.Id);
        Assert.AreEqual(NotificationSeverity.Warning, n.Severity);
        Assert.AreEqual("RTL-SDR disconnected", n.Title);
        Assert.AreEqual("unplugged", n.Message);
        Assert.AreEqual("Start again", n.Actions.Single().Label);
        Assert.IsNotNull(m.Status.Message);
        StringAssert.Contains(m.Status.Message, "RTL-SDR");

        rig.Engine.Emit([
            new EngineEvent(EngineEventType.Telemetry, "Radio", "{\"owner\":\"Radio\",\"key\":\"signalDbfs\",\"value\":null}"),
            new EngineEvent(EngineEventType.Telemetry, "Radio", "{\"owner\":\"Radio\",\"key\":\"snrDb\",\"value\":null}"),
        ]);
        Assert.AreEqual("Signal —", m.Status.SignalText, "no stale readouts");

        // "Start again" starts the source.
        rig.Complete(n.Actions[0].Execute());
        Assert.AreEqual(RunState.Running, m.RunState);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SinkDeviceLostIsInformationalOnly()
    {
        using var rig = new MainRig(TestContext);
        MainViewModel m = rig.Main;
        rig.Init();
        rig.Start();
        SettingViewModel? revealed = null;
        rig.Panel.RevealRequested += vm => revealed = vm;

        rig.Engine.Emit(new EngineEvent(EngineEventType.DeviceLost, "sink.Radio.Audio", "{\"message\":\"The headphones are gone\"}"));

        Assert.AreEqual(RunState.Running, m.RunState, "the radio keeps running");
        ShellNotification n = m.Notifications.Visible.Single();
        Assert.AreEqual("audio-output", n.Id);
        Assert.AreEqual(NotificationSeverity.Informational, n.Severity);
        Assert.AreEqual("Can't play sound on this output", n.Title);
        Assert.AreEqual("The headphones are gone", n.Message);
        Assert.AreEqual("Audio settings", n.Actions.Single().Label);

        rig.Complete(n.Actions[0].Execute());
        Assert.AreEqual(new SettingId("sink.Radio.Audio", "device"), revealed?.Id);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void StartAfterDeviceLostClearsNotification()
    {
        using var rig = new MainRig(TestContext);
        MainViewModel m = rig.Main;
        rig.Init();
        rig.Complete(m.SelectSourceAsync("RTL-SDR"));
        rig.Start();
        rig.Engine.Emit([
            new EngineEvent(EngineEventType.DeviceLost, "RTL-SDR", "{\"message\":\"unplugged\",\"code\":-1}"),
            new EngineEvent(EngineEventType.SourceStopped, "RTL-SDR", "{\"reason\":\"lost\"}"),
        ]);

        rig.Engine.FailNext("StartAsync", EngineStatus.Device, "No RTL-SDR found");
        rig.Complete(m.StartStopCommand.ExecuteAsync(null));
        Assert.AreEqual(RunState.Stopped, m.RunState);
        ShellNotification failed = m.Notifications.Visible[0];
        Assert.AreEqual("start-failed", failed.Id);
        Assert.AreEqual(NotificationSeverity.Error, failed.Severity);
        Assert.AreEqual("Couldn't start RTL-SDR", failed.Title);
        Assert.AreEqual("No RTL-SDR found", failed.Message);
        Assert.AreEqual("Try again", failed.Actions.Single().Label);
        CollectionAssert.Contains(m.Notifications.Visible.Select(x => x.Id).ToArray(), "device-lost");

        rig.Complete(failed.Actions[0].Execute()); // plugged back in: try again

        Assert.AreEqual(RunState.Running, m.RunState);
        Assert.IsFalse(m.Notifications.Visible.Any(x => x.Id is "device-lost" or "start-failed"), "a successful start clears both");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void RtlStartFailureOffersDriverInstallWhenNeeded()
    {
        using var rig = new MainRig(TestContext);
        MainViewModel m = rig.Main;
        rig.Init();
        rig.Complete(m.SelectSourceAsync("RTL-SDR"));
        int checks = 0, shown = 0;
        m.RtlNeedsDriverAsync = _ =>
        {
            checks++;
            return Task.FromResult(true);
        };
        m.ShowDriverSetup = () =>
        {
            shown++;
            return Task.CompletedTask;
        };
        rig.Engine.FailNext("StartAsync", EngineStatus.Device, "usb_claim_interface error -12");

        rig.Complete(m.StartStopCommand.ExecuteAsync(null));

        Assert.AreEqual(1, checks);
        Assert.AreEqual(RunState.Stopped, m.RunState);
        ShellNotification failed = m.Notifications.Visible.Single(n => n.Id == "start-failed");
        Assert.AreEqual("Couldn't start RTL-SDR", failed.Title);
        Assert.AreEqual(HelpPack.Embedded.Text(HelpKeys.DriverStartFailedNeedsDriver), failed.Message);
        CollectionAssert.AreEqual(A("Install driver…", "Try again"), failed.Actions.Select(a => a.Label).ToArray());
        Assert.AreEqual(0, shown, "the driver page opens only from the click");

        rig.Complete(failed.Actions[0].Execute());
        Assert.AreEqual(1, shown);
        Assert.AreEqual(1, rig.Engine.CountCalls("StartAsync"), "Install driver… doesn't start the radio");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NoDriverOfferWhenDriverIsFine()
    {
        using var rig = new MainRig(TestContext);
        MainViewModel m = rig.Main;
        rig.Init();
        rig.Complete(m.SelectSourceAsync("RTL-SDR"));
        m.RtlNeedsDriverAsync = _ => Task.FromResult(false);
        m.ShowDriverSetup = () => Task.CompletedTask;
        rig.Engine.FailNext("StartAsync", EngineStatus.Device, "No RTL-SDR found");

        rig.Complete(m.StartStopCommand.ExecuteAsync(null));

        ShellNotification failed = m.Notifications.Visible.Single(n => n.Id == "start-failed");
        Assert.AreEqual("No RTL-SDR found", failed.Message);
        Assert.AreEqual("Try again", failed.Actions.Single().Label);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void DriverCheckTimeoutShowsPlainFailure()
    {
        using var rig = new MainRig(TestContext);
        MainViewModel m = rig.Main;
        rig.Init();
        rig.Complete(m.SelectSourceAsync("RTL-SDR"));
        CancellationToken seen = default;
        m.RtlNeedsDriverAsync = ct =>
        {
            seen = ct;
            return new TaskCompletionSource<bool>().Task; // never completes
        };
        m.ShowDriverSetup = () => Task.CompletedTask;
        rig.Engine.FailNext("StartAsync", EngineStatus.Device, "No RTL-SDR found");

        Task start = m.StartStopCommand.ExecuteAsync(null);
        rig.Time.Advance(TimeSpan.FromSeconds(2.9));
        Assert.IsFalse(start.IsCompleted, "still checking before 3 s");
        Assert.IsFalse(m.Notifications.Visible.Any(n => n.Id == "start-failed"));
        rig.Time.Advance(TimeSpan.FromSeconds(0.2));
        rig.Complete(start);

        ShellNotification failed = m.Notifications.Visible.Single(n => n.Id == "start-failed");
        Assert.AreEqual("No RTL-SDR found", failed.Message);
        Assert.AreEqual("Try again", failed.Actions.Single().Label);
        Assert.IsTrue(seen.IsCancellationRequested, "the check is told to stop");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void FileStartFailureNeverChecksDriver()
    {
        using var rig = new MainRig(TestContext);
        MainViewModel m = rig.Main;
        rig.Init();
        int checks = 0;
        m.RtlNeedsDriverAsync = _ =>
        {
            checks++;
            return Task.FromResult(true);
        };
        m.ShowDriverSetup = () => Task.CompletedTask;
        rig.Engine.FailNext("StartAsync", EngineStatus.Device, "file missing");

        rig.Complete(m.StartStopCommand.ExecuteAsync(null));

        Assert.AreEqual("File", m.SelectedSource);
        Assert.AreEqual(0, checks);
        Assert.AreEqual("file missing", m.Notifications.Visible.Single(n => n.Id == "start-failed").Message);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void LockedCentreTuneOutsideBandExplains()
    {
        using var rig = new MainRig(TestContext, e => e.CenterLocked = true);
        MainViewModel m = rig.Main;
        rig.Init();
        Assert.IsTrue(m.CenterLocked);
        rig.Engine.Emit(new EngineEvent(EngineEventType.SampleRateChanged, "core", "{\"sampleRate\":1024000,\"effectiveSampleRate\":1024000}"));
        rig.Engine.FailNext("TuneVfoAsync", EngineStatus.Rejected, "outside the band");

        string? error = rig.Complete(m.SubmitFrequencyAsync("120"));

        Assert.IsNotNull(error);
        StringAssert.Contains(error, "covers");
        StringAssert.Contains(error, "99.488");
        StringAssert.Contains(error, "100.512");
        CollectionAssert.Contains(rig.Engine.Calls.ToArray(), "TuneVfoAsync(Radio, 120000000)");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SubmitFrequencyRejectsGarbage()
    {
        using var rig = new MainRig(TestContext);
        MainViewModel m = rig.Main;
        rig.Init();

        Assert.AreEqual(Garbage, rig.Complete(m.SubmitFrequencyAsync("abc")));
        Assert.AreEqual(0, rig.Engine.CountCalls("TuneVfoAsync"), "nothing reaches the engine");

        Assert.IsNull(rig.Complete(m.SubmitFrequencyAsync("100.3")));
        CollectionAssert.Contains(rig.Engine.Calls.ToArray(), "TuneVfoAsync(Radio, 100300000)");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SlowSourceSwitchShowsProgress()
    {
        // Final review m1: a source switch that takes seconds (an RTL-SDR opening) says what is happening.
        using var rig = new MainRig(TestContext, e => e.SelectDelay = TimeSpan.FromSeconds(2));
        MainViewModel m = rig.Main;
        rig.Init();

        Task switching = m.SelectSourceAsync("RTL-SDR");
        Assert.AreEqual("Switching to RTL-SDR…", m.Status.Message);
        rig.Time.Advance(TimeSpan.FromSeconds(2));
        rig.Complete(switching);

        Assert.AreEqual("RTL-SDR", m.SelectedSource);
        Assert.AreNotEqual("Switching to RTL-SDR…", m.Status.Message, "the progress text goes when the switch is done");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SourceSwitchStopsFirst()
    {
        using var rig = new MainRig(TestContext, e => e.SelectDelay = TimeSpan.FromSeconds(1));
        MainViewModel m = rig.Main;
        rig.Init();
        rig.Start();
        rig.Engine.ClearCalls();

        Task switching = m.SelectSourceAsync("RTL-SDR");
        Assert.IsTrue(m.IsSourceSwitching);
        Assert.IsFalse(m.StartStopCommand.CanExecute(null), "Start is disabled while switching");
        m.StartStopCommand.Execute(null);
        rig.Time.Advance(TimeSpan.FromSeconds(1));
        rig.Complete(switching);

        CollectionAssert.AreEqual(A("StopAsync", "SelectSourceAsync(RTL-SDR)"), rig.CallsOf("StopAsync", "SelectSourceAsync", "StartAsync"));
        Assert.IsFalse(m.IsSourceSwitching);
        Assert.AreEqual("RTL-SDR", m.SelectedSource);
        Assert.AreEqual("RTL-SDR", rig.Panel.SelectedSource);
        Assert.AreEqual(RunState.Stopped, m.RunState);
        Assert.IsTrue(m.StartStopCommand.CanExecute(null));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void TierToggleWritesCoreUiTier()
    {
        using var rig = new MainRig(TestContext);
        MainViewModel m = rig.Main;
        rig.Init();

        rig.Complete(m.SetTierAsync(Tier.Advanced));

        CollectionAssert.Contains(rig.Engine.Calls.ToArray(), "SetValueAsync(core, ui.tier, \"advanced\")");
        Assert.AreEqual(Tier.Advanced, m.Tier);
        Assert.AreEqual(Tier.Advanced, rig.Panel.Tier);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void TierDoubleToggleDoesNotFlipBack()
    {
        var gate = new TaskCompletionSource();
        using var rig = new MainRig(TestContext);
        MainViewModel m = rig.Main;
        rig.Init();
        rig.Engine.SetValueGate = gate.Task;
        var seen = new List<Tier>();
        m.PropertyChanged += (_, e) =>
        {
            if (e.PropertyName == nameof(MainViewModel.Tier))
            {
                seen.Add(m.Tier);
            }
        };
        rig.Panel.PropertyChanged += (_, e) =>
        {
            if (e.PropertyName == nameof(SettingsPanelViewModel.Tier))
            {
                seen.Add(rig.Panel.Tier);
            }
        };

        Task first = m.SetTierAsync(Tier.Advanced);
        Task second = m.SetTierAsync(Tier.Simple);
        Assert.AreEqual(Tier.Simple, m.Tier);
        seen.Clear();

        gate.SetResult(); // both sets land; their echoes ("advanced", then "simple") arrive
        rig.Complete(first);
        rig.Complete(second);
        rig.Time.Advance(SettingViewModel.EditWindow);
        rig.Ui.RunAll();

        Assert.AreEqual(Tier.Simple, m.Tier);
        Assert.AreEqual(Tier.Simple, rig.Panel.Tier);
        CollectionAssert.DoesNotContain(seen, Tier.Advanced, "the stale echo never flips the tier back");

        // Once the edit is over, a change made elsewhere (the engine, an import) is followed.
        rig.Engine.Emit(new EngineEvent(EngineEventType.SettingChanged, "core", "{\"key\":\"ui.tier\",\"value\":\"advanced\"}"));
        Assert.AreEqual(Tier.Advanced, m.Tier);
        Assert.AreEqual(Tier.Advanced, rig.Panel.Tier);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void IqFileSetsFloat32FalseBeforePath()
    {
        const string Path = @"C:\Recordings\Zoë 100000000Hz.wav";
        using var rig = new MainRig(TestContext);

        StartupResult r = rig.Init(new StartupOptions("cfg", "mods", "RTL-SDR", Path));

        Assert.IsTrue(r.Ok, r.Message);
        CollectionAssert.AreEqual(
            A("SelectSourceAsync(File)",
                "SetValueAsync(source.File, float32, false)",
                "SetValueAsync(source.File, path, \"C:\\\\Recordings\\\\Zoë 100000000Hz.wav\")"),
            rig.CallsOf("SelectSourceAsync", "SetValueAsync"));
        Assert.AreEqual("File", rig.Main.SelectedSource);
        Assert.AreEqual(0, rig.Engine.CountCalls("StartAsync"), "no auto-start");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SourceOptionSelectsIt()
    {
        using var rig = new MainRig(TestContext);

        rig.Init(new StartupOptions("cfg", "mods", "RTL-SDR", null));

        Assert.AreEqual("RTL-SDR", rig.Main.SelectedSource);
        CollectionAssert.AreEqual(A("SelectSourceAsync(RTL-SDR)"), rig.CallsOf("SelectSourceAsync"));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ApplyDisplayRepushesBandPlanWhenItsJsonChanges()
    {
        using var rig = new MainRig(TestContext);
        string json = "{\"name\":\"General\",\"bands\":[{\"name\":\"a\",\"start\":1,\"end\":2}]}";
        rig.Main.BandPlanJson = _ => json;
        rig.Init();
        int pushes = rig.Waterfall.BandPlans.Count;
        Assert.AreEqual(json, rig.Waterfall.BandPlans[^1]);

        rig.Main.ApplyDisplay();
        Assert.HasCount(pushes, rig.Waterfall.BandPlans, "the same plan is not sent again");

        // A re-import rewrote the plan under the same name.
        json = "{\"name\":\"General\",\"bands\":[{\"name\":\"b\",\"start\":1,\"end\":2}]}";
        rig.Main.ApplyDisplay();
        Assert.HasCount(pushes + 1, rig.Waterfall.BandPlans);
        Assert.AreEqual(json, rig.Waterfall.BandPlans[^1]);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void InitializeInsertsAppDisplayOwner()
    {
        using var rig = new MainRig(TestContext);
        rig.Bookmarks.Add(new Waterfall.Bookmark("Local FM", 100_300_000, 200_000, "WFM", "General"));
        rig.Waterfall.Calls.Clear();

        rig.Init();

        Assert.IsTrue(rig.Catalog.TryGet(new SettingId(AppDisplaySchema.Owner, "palette"), out SettingDescriptor palette));
        Assert.HasCount(7, palette.Options);
        Assert.IsTrue(rig.Catalog.TryGet(new SettingId(AppDisplaySchema.Owner, "bandPlan"), out SettingDescriptor plans));
        CollectionAssert.AreEqual(A("None", "General", "Amateur"), plans.Options.Select(o => o.Value).ToArray());
        Assert.IsNotNull(rig.Panel.Find(palette.Id), "the panel shows it");
        CollectionAssert.IsSubsetOf(A("ApplyDisplay", "SetBookmarks(1)"), rig.Waterfall.Calls);
        Assert.IsTrue(rig.Waterfall.Calls.Any(c => c.StartsWith("SetBandPlan(", StringComparison.Ordinal)));

        // A palette import adds a name: the owner is rebuilt with it.
        rig.Waterfall.ImportPalette("{\"name\":\"Mine\"}");
        rig.Main.RefreshDisplayOwner();
        Assert.IsTrue(rig.Catalog.TryGet(palette.Id, out SettingDescriptor rebuilt));
        Assert.HasCount(8, rebuilt.Options);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ModeFollowsSelectedVfoOwner()
    {
        using var rig = new MainRig(TestContext);
        MainViewModel m = rig.Main;
        rig.Init();
        Assert.AreEqual(new SettingId("Radio", "mode"), m.Mode?.Id);
        Assert.AreEqual("WFM", m.Mode!.SelectedOption?.Value);

        // A second radio appears and its VFO becomes the selected one.
        string schema = rig.Complete(rig.Engine.GetSchemaJsonAsync("Radio")).Value!;
        rig.Engine.SetSchema("Radio 2", schema.Replace("\"owner\": \"Radio\"", "\"owner\": \"Radio 2\"", StringComparison.Ordinal));
        rig.Engine.Emit(new EngineEvent(EngineEventType.SchemaChanged, "Radio 2", "{}"));
        Assert.IsTrue(rig.Catalog.TryGet(new SettingId("Radio 2", "mode"), out _));
        rig.Engine.Emit(new EngineEvent(EngineEventType.VfoChanged, "Radio 2",
            "{\"name\":\"Radio 2\",\"offsetHz\":50000,\"bandwidthHz\":12500,\"minBw\":1000,\"maxBw\":50000,\"snapInterval\":2500,\"reference\":1,\"bandwidthLocked\":false,\"selected\":true}"));

        Assert.AreEqual(new SettingId("Radio 2", "mode"), m.Mode?.Id);
        Assert.AreEqual(100_050_000d, m.TunedHz);
        rig.Engine.Emit(new EngineEvent(EngineEventType.SettingChanged, "Radio 2", "{\"key\":\"mode\",\"value\":\"NFM\"}"));
        Assert.AreEqual("NFM", m.Mode!.SelectedOption?.Value);
        rig.Engine.Emit(new EngineEvent(EngineEventType.SettingChanged, "Radio", "{\"key\":\"mode\",\"value\":\"AM\"}"));
        Assert.AreEqual("NFM", m.Mode!.SelectedOption?.Value, "another radio's mode");

        rig.Engine.ClearCalls();
        m.Mode.SelectedOption = m.Mode.Options.Single(o => o.Value == "USB");
        CollectionAssert.AreEqual(A("SetValueCoalesced(Radio 2, mode, \"USB\")"), rig.CallsOf("SetValueCoalesced"));

        // The selected VFO goes away: the mode picker follows the remaining radio.
        rig.Engine.Emit(new EngineEvent(EngineEventType.VfoChanged, "Radio 2", "{\"name\":\"Radio 2\",\"removed\":true}"));
        Assert.AreEqual(new SettingId("Radio", "mode"), m.Mode?.Id);
        Assert.AreEqual("AM", m.Mode!.SelectedOption?.Value);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void BusyAndErrorLogsReachTheStatusBar()
    {
        using var rig = new MainRig(TestContext);
        MainViewModel m = rig.Main;
        rig.Init();

        rig.Engine.RaiseBusy(true);
        Assert.IsTrue(m.IsEngineBusy);
        Assert.AreEqual("The radio engine is busy…", m.Status.Message);
        rig.Engine.RaiseBusy(false);
        Assert.IsFalse(m.IsEngineBusy);
        Assert.AreEqual(StatusBarViewModel.DefaultTip, m.Status.Message);

        rig.Engine.Emit(new EngineEvent(EngineEventType.Log, "core", "{\"level\":\"warning\",\"message\":\"meh\",\"suppressed\":0}"));
        Assert.AreEqual(StatusBarViewModel.DefaultTip, m.Status.Message, "warnings go to the log only");
        rig.Engine.Emit(new EngineEvent(EngineEventType.Log, "core", "{\"level\":\"error\",\"message\":\"boom\",\"suppressed\":0}"));
        Assert.AreEqual("boom", m.Status.Message);
        rig.Time.Advance(TimeSpan.FromSeconds(8));
        rig.Ui.RunAll();
        Assert.AreEqual(StatusBarViewModel.DefaultTip, m.Status.Message, "gone after 8 s");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void EventsForThe1dCoach()
    {
        using var rig = new MainRig(TestContext);
        MainViewModel m = rig.Main;
        rig.Init();
        rig.Complete(m.SelectSourceAsync("RTL-SDR"));
        var log = new List<string>();
        m.SourceStarted += () => log.Add("started");
        m.SourceStopped += reason => log.Add("stopped:" + reason);
        m.OverloadChanged += on => log.Add("overload:" + on);
        m.TelemetryUpdated += (id, v) => log.Add($"tel:{id}={v.GetRawText()}");

        rig.Start();
        rig.Engine.Emit([
            new EngineEvent(EngineEventType.Overload, "File", "{\"overloaded\":true,\"fraction\":0.2}"),
            new EngineEvent(EngineEventType.Overload, "RTL-SDR", "{\"overloaded\":true,\"fraction\":0.2}"),
            new EngineEvent(EngineEventType.Telemetry, "Radio", "{\"owner\":\"Radio\",\"key\":\"snrDb\",\"value\":12.5}"),
        ]);
        Assert.IsTrue(m.Status.OverloadVisible);

        rig.Engine.Emit(new EngineEvent(EngineEventType.SourceStopped, "RTL-SDR", "{\"reason\":\"lost\"}"));

        CollectionAssert.AreEqual(A("started", "overload:True", "tel:Radio/snrDb=12.5", "overload:False", "stopped:lost"), log);
        Assert.IsFalse(m.Status.OverloadVisible, "a stopped source shows no overload");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ShutdownFlushesThenStopsTheEngine()
    {
        using var rig = new MainRig(TestContext);
        rig.Init();
        rig.Bookmarks.Add(new Waterfall.Bookmark("Before exit", 145_500_000, null, null, "General"));

        rig.Complete(rig.Main.ShutdownAsync(Bounded.Io));

        Assert.AreEqual("ShutdownAsync", rig.Engine.Calls[^1]);
        StringAssert.Contains(File.ReadAllText(rig.Paths.BookmarksJson), "Before exit", "the bookmarks were saved before the engine stopped");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ShutdownReturnsTheEngineResult()
    {
        using var rig = new MainRig(TestContext);
        rig.Init();

        rig.Engine.FailNext("ShutdownAsync", EngineStatus.Timeout, "stuck");
        EngineResult r = rig.Complete(rig.Main.ShutdownAsync(Bounded.Io));

        Assert.AreEqual(EngineStatus.Timeout, r.Status, "the composition must see a timeout to skip the renderer and terminate");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NotificationActionsOnlyStart()
    {
        using var rig = new MainRig(TestContext);
        MainViewModel m = rig.Main;
        rig.Init();
        rig.Complete(m.SelectSourceAsync("RTL-SDR"));
        rig.Start();
        rig.Engine.Emit([
            new EngineEvent(EngineEventType.DeviceLost, "RTL-SDR", "{\"message\":\"unplugged\",\"code\":-1}"),
            new EngineEvent(EngineEventType.SourceStopped, "RTL-SDR", "{\"reason\":\"lost\"}"),
        ]);
        ShellNotification lost = m.Notifications.Visible.Single(n => n.Id == "device-lost");

        // The engine reports the source running again on its own: the stale notifications go.
        rig.Engine.Emit(new EngineEvent(EngineEventType.SourceStarted, "RTL-SDR", "{}"));
        Assert.AreEqual(RunState.Running, m.RunState);
        Assert.IsFalse(m.Notifications.Visible.Any(n => n.Id is "device-lost" or "start-failed"));

        // An action clicked anyway (an old copy still on screen) must never stop the running radio.
        rig.Engine.ClearCalls();
        rig.Complete(lost.Actions[0].Execute());
        Assert.AreEqual(RunState.Running, m.RunState);
        Assert.AreEqual(0, rig.Engine.CountCalls("StopAsync"), "\"Start again\" never stops");
        Assert.AreEqual(0, rig.Engine.CountCalls("StartAsync"), "already running: nothing to do");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void TryAgainNeverStops()
    {
        using var rig = new MainRig(TestContext);
        MainViewModel m = rig.Main;
        rig.Init();
        rig.Engine.FailNext("StartAsync", EngineStatus.Device, "busy");
        rig.Complete(m.StartStopCommand.ExecuteAsync(null));
        ShellNotification failed = m.Notifications.Visible.Single(n => n.Id == "start-failed");
        rig.Start();

        rig.Engine.ClearCalls();
        rig.Complete(failed.Actions[0].Execute());

        Assert.AreEqual(RunState.Running, m.RunState);
        Assert.AreEqual(0, rig.Engine.CountCalls("StopAsync"));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SourceSwitchForgetsTheOldBand()
    {
        using var rig = new MainRig(TestContext);
        MainViewModel m = rig.Main;
        rig.Init();
        rig.Complete(m.SelectSourceAsync("RTL-SDR"));
        rig.Engine.Emit(new EngineEvent(EngineEventType.SampleRateChanged, "core", "{\"sampleRate\":2400000,\"effectiveSampleRate\":2400000}"));
        rig.Complete(m.SelectSourceAsync("File"));
        Assert.IsTrue(m.CenterLocked);
        rig.Engine.FailNext("TuneVfoAsync", EngineStatus.Rejected, "outside the band");

        string? error = rig.Complete(m.SubmitFrequencyAsync("120"));

        Assert.IsNotNull(error);
        StringAssert.Contains(error, "around", "the recording's band is not known yet");
        Assert.IsFalse(error.Contains("98.8", StringComparison.Ordinal), "not the RTL-SDR's 2.4 MHz band: " + error);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void DeviceLostNoteSurvivesOtherMessages()
    {
        using var rig = new MainRig(TestContext);
        MainViewModel m = rig.Main;
        rig.Init();
        rig.Complete(m.SelectSourceAsync("RTL-SDR"));
        rig.Start();
        rig.Engine.Emit([
            new EngineEvent(EngineEventType.DeviceLost, "RTL-SDR", "{\"message\":\"unplugged\",\"code\":-1}"),
            new EngineEvent(EngineEventType.SourceStopped, "RTL-SDR", "{\"reason\":\"lost\"}"),
        ]);
        string? note = m.Status.Message;
        StringAssert.Contains(note, "disconnected");

        rig.Engine.Emit(new EngineEvent(EngineEventType.Log, "core", "{\"level\":\"error\",\"message\":\"boom\",\"suppressed\":0}"));
        Assert.AreEqual("boom", m.Status.Message);
        rig.Time.Advance(TimeSpan.FromSeconds(8));
        rig.Ui.RunAll();
        Assert.AreEqual(note, m.Status.Message, "the device is still lost: the note comes back");

        rig.Start();
        Assert.AreEqual(StatusBarViewModel.DefaultTip, m.Status.Message, "a successful start clears it");
    }

    private static EngineEvent Rds(string key, string json) =>
        new(EngineEventType.Telemetry, "Radio", "{\"owner\":\"Radio\",\"key\":\"" + key + "\",\"value\":" + json + "}");

    /// <summary>Initialised and started, in WFM with RDS on (as the FM broadcast preset leaves it).</summary>
    private static MainRig RdsRig(TestContext tc)
    {
        var rig = new MainRig(tc);
        rig.Init();
        rig.Start();
        Assert.AreEqual("\"WFM\"", rig.Catalog.ValueOf(new SettingId("Radio", "mode")).GetRawText());
        Assert.IsTrue(rig.Complete(rig.Engine.SetValueAsync("Radio", "rds", "true")).Ok);
        return rig;
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void StationNameShowsInWfmWithRds()
    {
        using MainRig rig = RdsRig(TestContext);
        MainViewModel m = rig.Main;
        var changed = new List<string?>();
        m.PropertyChanged += (_, e) => changed.Add(e.PropertyName);
        Assert.IsNull(m.StationName);

        rig.Engine.Emit([Rds("rdsRT", "\"Now playing: a song\""), Rds("rdsPS", "\"MORE FM \"")]);

        Assert.AreEqual("MORE FM", m.StationName, "trimmed");
        Assert.AreEqual("Now playing: a song", m.StationText);
        CollectionAssert.Contains(changed, nameof(MainViewModel.StationName));

        rig.Engine.Emit(Rds("rdsRT", "null"));
        Assert.AreEqual("MORE FM", m.StationName);
        Assert.IsNull(m.StationText, "no radio text: the tooltip falls back");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void StationNameHiddenWhenBlankOrNotWfmOrRdsOff()
    {
        using MainRig rig = RdsRig(TestContext);
        MainViewModel m = rig.Main;

        rig.Engine.Emit(Rds("rdsPS", "\"        \""));
        Assert.IsNull(m.StationName, "a blank name");
        rig.Engine.Emit(Rds("rdsPS", "null"));
        Assert.IsNull(m.StationName, "no name");

        rig.Engine.Emit(Rds("rdsPS", "\"MORE FM\""));
        Assert.AreEqual("MORE FM", m.StationName);

        Assert.IsTrue(rig.Complete(rig.Engine.SetValueAsync("Radio", "rds", "false")).Ok);
        Assert.IsNull(m.StationName, "RDS off");
        Assert.IsNull(m.StationText);
        Assert.IsTrue(rig.Complete(rig.Engine.SetValueAsync("Radio", "rds", "true")).Ok);
        Assert.AreEqual("MORE FM", m.StationName, "RDS on again with the name still current");

        Assert.IsTrue(rig.Complete(rig.Engine.SetValueAsync("Radio", "mode", "\"NFM\"")).Ok);
        Assert.IsNull(m.StationName, "not WFM");
        Assert.IsTrue(rig.Complete(rig.Engine.SetValueAsync("Radio", "mode", "\"WFM\"")).Ok);
        Assert.IsNull(m.StationName, "a mode change clears the name until a new one arrives");
        rig.Engine.Emit(Rds("rdsPS", "\"RADIO 2\""));
        Assert.AreEqual("RADIO 2", m.StationName);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void StationNameClearsOnTuneAndStop()
    {
        using MainRig rig = RdsRig(TestContext);
        MainViewModel m = rig.Main;
        rig.Engine.Emit([Rds("rdsPS", "\"MORE FM\""), Rds("rdsRT", "\"A song\"")]);
        Assert.AreEqual("MORE FM", m.StationName);

        // A tune hides it at once; a new name shows as soon as it arrives.
        Assert.IsTrue(rig.Complete(m.TuneAsync(101_100_000)).Ok);
        Assert.AreEqual(101_100_000d, m.TunedHz);
        Assert.IsNull(m.StationName, "the previous station's name must not stay");
        Assert.IsNull(m.StationText);
        rig.Engine.Emit(Rds("rdsPS", "\"RADIO 2\""));
        Assert.AreEqual("RADIO 2", m.StationName);

        // A small retune on the same station: the engine sends nothing new (it repeats no unchanged readout), so the
        // name comes back once the decoder would have dropped a stale one.
        Assert.IsTrue(rig.Complete(m.TuneAsync(101_200_000)).Ok);
        Assert.IsNull(m.StationName);
        rig.Time.Advance(MainViewModel.StationNameHold - TimeSpan.FromSeconds(1));
        rig.Ui.RunAll();
        Assert.IsNull(m.StationName, "still within the hold");
        rig.Time.Advance(TimeSpan.FromSeconds(1));
        rig.Ui.RunAll();
        Assert.AreEqual("RADIO 2", m.StationName);

        // An older hold's timer never ends a newer hold early.
        Assert.IsTrue(rig.Complete(m.TuneAsync(101_300_000)).Ok);
        rig.Time.Advance(TimeSpan.FromSeconds(3));
        Assert.IsTrue(rig.Complete(m.TuneAsync(101_400_000)).Ok);
        rig.Time.Advance(TimeSpan.FromSeconds(3.5));
        rig.Ui.RunAll();
        Assert.IsNull(m.StationName, "the second tune's hold still runs");

        rig.Engine.Emit(Rds("rdsPS", "\"RADIO 3\""));
        Assert.AreEqual("RADIO 3", m.StationName);
        rig.Complete(m.StartStopCommand.ExecuteAsync(null));
        Assert.AreEqual(RunState.Stopped, m.RunState);
        Assert.IsNull(m.StationName, "stopped");
        Assert.IsNull(m.StationText);
    }
}
