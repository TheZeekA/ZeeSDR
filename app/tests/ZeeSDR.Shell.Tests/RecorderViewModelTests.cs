// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Recording;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Tests.Shared;
using static ZeeSDR.Shell.Tests.MainViewModelTests;

namespace ZeeSDR.Shell.Tests;

/// <summary>The recorder's toolbar toggle, status and Recordings list over the fake engine's Recorder (Task 11).</summary>
[TestClass]
public class RecorderViewModelTests
{
    public TestContext TestContext { get; set; } = null!;

    private static void Telemetry(MainRig rig, string key, string json) =>
        rig.Engine.Emit(new EngineEvent(EngineEventType.Telemetry, "Recorder", "{\"owner\":\"Recorder\",\"key\":\"" + key + "\",\"value\":" + json + "}"));

    private sealed class FakeLauncher : IRecordingLauncher
    {
        public List<string> Opened { get; } = [];

        public bool Result { get; set; } = true;

        public bool OpenFolder(string path)
        {
            Opened.Add("folder " + path);
            return Result;
        }

        public bool OpenFile(string path, string folder)
        {
            Opened.Add("file " + path);
            return Result;
        }
    }

    private static MainRig Started(TestContext tc, out List<string?> labels)
    {
        var rig = new MainRig(tc);
        var seen = new List<string?>();
        rig.Engine.Methods[("Recorder", "setLabel")] = p =>
        {
            seen.Add(p);
            return new EngineResult<string>(EngineStatus.Ok, "", "null");
        };
        rig.Engine.Methods[("Recorder", "estimate")] = _ => new EngineResult<string>(EngineStatus.Ok, "", "{\"bytesPerSecond\":9600000}");
        rig.Init();
        rig.Start();
        labels = seen;
        return rig;
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ToggleStartsWithLabelAndStops()
    {
        using MainRig rig = Started(TestContext, out List<string?> labels);
        RecorderViewModel r = rig.Main.Recorder;
        rig.Bookmarks.Add(new Waterfall.Bookmark("Radio Hauraki", 100_000_000, null, "WFM", "FM"));
        Assert.IsTrue(r.IsAvailable);
        Assert.IsTrue(r.CanToggle);
        Assert.IsFalse(r.IsRecording);

        rig.Complete(r.ToggleCommand.ExecuteAsync(null));
        CollectionAssert.AreEqual((string?[])["{\"text\":\"Radio Hauraki\"}"], labels.ToArray(), "the station label names the file");
        string[] calls = rig.CallsOf("CallAsync", "InvokeActionAsync").Where(c => !c.StartsWith("CallAsync(IQ Exporter, estimate", StringComparison.Ordinal)).ToArray();
        CollectionAssert.AreEqual((string[])["CallAsync(Recorder, setLabel, {\"text\":\"Radio Hauraki\"})", "InvokeActionAsync(Recorder, start)"], calls);

        Telemetry(rig, "recording", "true");
        Assert.IsTrue(r.IsRecording);
        rig.Complete(r.ToggleCommand.ExecuteAsync(null));
        Assert.AreEqual("InvokeActionAsync(Recorder, stop)", rig.CallsOf("InvokeActionAsync")[^1]);
    }

    /// <summary>A stop pressed while the start is still on its way (the status bar's stop) stops once the start went through.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void StopDuringStartInFlightStopsAfterIt()
    {
        using MainRig rig = Started(TestContext, out _);
        RecorderViewModel r = rig.Main.Recorder;
        var gate = new TaskCompletionSource();
        rig.Engine.CallGate = gate.Task;
        Task start = r.ToggleCommand.ExecuteAsync(null);
        Assert.IsTrue(r.ToggleCommand.CanExecute(null), "a second press is taken while the start is on its way");
        Task stop = r.ToggleCommand.ExecuteAsync(null);
        rig.Complete(stop);
        Assert.IsEmpty(rig.CallsOf("InvokeActionAsync"), "nothing sent yet");
        gate.SetResult();
        rig.Complete(start);
        CollectionAssert.AreEqual((string[])["InvokeActionAsync(Recorder, start)", "InvokeActionAsync(Recorder, stop)"], rig.CallsOf("InvokeActionAsync"));
    }

    /// <summary>Review I2: the Recorder owner going away clears the recording; coming back reads it again.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void OwnerRemovedAndReplacedResync()
    {
        using MainRig rig = Started(TestContext, out _);
        RecorderViewModel r = rig.Main.Recorder;
        Telemetry(rig, "recording", "true");
        Telemetry(rig, "elapsedSec", "65");
        Assert.IsTrue(r.IsRecording);
        string schema = rig.Complete(rig.Engine.GetSchemaJsonAsync("Recorder")).Value!;

        rig.Catalog.RemoveOwner("Recorder");
        Assert.IsFalse(r.IsRecording);
        Assert.IsFalse(r.IsAvailable);
        Assert.AreEqual("", r.StatusText);
        Assert.IsFalse(r.CanToggle);

        rig.Catalog.ReplaceOwner(Settings.SchemaParser.Parse(schema));
        Assert.IsTrue(r.IsAvailable);
        Assert.IsTrue(r.CanToggle);
        Telemetry(rig, "recording", "true");
        Assert.IsTrue(r.IsRecording);
        Assert.AreEqual("● Recording 0:00 · 0 KB", r.StatusText, "the old elapsed time was cleared");
    }

    /// <summary>Review M7: Play in ZeeSDR waits until the recording has stopped.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void PlayInZeeSdrDisabledWhileRecording()
    {
        using MainRig rig = Started(TestContext, out _);
        RecorderViewModel r = rig.Main.Recorder;
        var f = new RecordingFile(@"C:\x\baseband_1Hz.wav", "baseband_1Hz.wav", RecordingKind.Baseband, 1, DateTimeOffset.UnixEpoch, 100, null, true);
        Assert.IsTrue(r.PlayInZeeSdrCommand.CanExecute(f));
        Telemetry(rig, "recording", "true");
        Assert.IsFalse(r.PlayInZeeSdrCommand.CanExecute(f));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void RefusalShowsEngineSentence()
    {
        using MainRig rig = Started(TestContext, out _);
        const string sentence = "There's less than 200 MB free on the drive with “C:\\Rec”. Free up space or pick another folder.";
        rig.Engine.FailNext("InvokeActionAsync", EngineStatus.Rejected, sentence);
        rig.Complete(rig.Main.Recorder.ToggleCommand.ExecuteAsync(null));
        Assert.AreEqual(sentence, rig.Main.Status.Message);
        Assert.IsFalse(rig.Main.Recorder.IsRecording);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void CannotToggleWhileStopped()
    {
        using var rig = new MainRig(TestContext);
        rig.Init();
        RecorderViewModel r = rig.Main.Recorder;
        Assert.IsFalse(r.CanToggle);
        Assert.IsFalse(r.ToggleCommand.CanExecute(null));
        Assert.AreEqual("Press Start first: there's nothing to record while the radio is stopped.", r.ToggleTooltip);
        rig.Start();
        Assert.IsTrue(r.CanToggle);
        Assert.IsTrue(r.ToggleCommand.CanExecute(null));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void StatusTextFormats()
    {
        Assert.AreEqual("● Recording 0:05 · 1.2 MB", RecorderViewModel.FormatStatus(5.4, 1_200_000, Help.HelpPack.Embedded));
        Assert.AreEqual("● Recording 1:02:03 · 2.1 GB", RecorderViewModel.FormatStatus(3723, 2_100_000_000, Help.HelpPack.Embedded));
        Assert.AreEqual("● Recording 0:00 · 512 KB", RecorderViewModel.FormatStatus(0, 512_000, Help.HelpPack.Embedded));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void StatusFollowsTelemetry()
    {
        using MainRig rig = Started(TestContext, out _);
        RecorderViewModel r = rig.Main.Recorder;
        Assert.AreEqual("", r.StatusText);
        Telemetry(rig, "recording", "true");
        Telemetry(rig, "elapsedSec", "65");
        Telemetry(rig, "fileBytes", "18000000");
        Assert.AreEqual("● Recording 1:05 · 18 MB", r.StatusText);
        Telemetry(rig, "recording", "false");
        Assert.AreEqual("", r.StatusText);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void LastStopRaisesNotificationWithOpenFolder()
    {
        using MainRig rig = Started(TestContext, out _);
        var launcher = new FakeLauncher();
        RecorderViewModel r = rig.Main.Recorder;
        r.Launcher = launcher;
        const string why = "Recording stopped because the radio stopped. What was recorded is saved in C:\\Rec\\a.wav.";
        Telemetry(rig, "filePath", "\"C:\\\\Rec\\\\a.wav\"");
        Telemetry(rig, "lastStop", System.Text.Json.JsonSerializer.Serialize(why));
        ShellNotification n = rig.Main.Notifications.Visible.Single(x => x.Id == RecorderViewModel.StoppedNotificationId);
        Assert.AreEqual(why, n.Message);
        Assert.AreEqual(NotificationSeverity.Warning, n.Severity);
        rig.Complete(n.Actions.Single(a => a.Label == "Open folder").Execute());
        CollectionAssert.AreEqual((string[])["folder C:\\Rec"], launcher.Opened.ToArray(), "the folder of the stopped recording");

        Telemetry(rig, "lastStop", "\"\"");
        Assert.HasCount(1, rig.Main.Notifications.Visible.Where(x => x.Id == RecorderViewModel.StoppedNotificationId), "a user stop says nothing new");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void OneDriveWarnsOncePerSession()
    {
        using MainRig rig = Started(TestContext, out _);
        RecorderViewModel r = rig.Main.Recorder;
        r.Environment = name => name == "OneDrive" ? @"C:\Users\a\OneDrive" : null;
        Assert.IsTrue(rig.Complete(rig.Engine.SetValueAsync("Recorder", "folder", "\"C:\\\\Users\\\\a\\\\OneDrive\\\\Radio\"")).Ok);

        rig.Complete(r.ToggleCommand.ExecuteAsync(null)); // audio: small files, no warning
        Assert.IsFalse(rig.Main.Notifications.Visible.Any(x => x.Id == RecorderViewModel.OneDriveNotificationId));

        Assert.IsTrue(rig.Complete(rig.Engine.SetValueAsync("Recorder", "mode", "\"baseband\"")).Ok);
        rig.Complete(r.ToggleCommand.ExecuteAsync(null));
        ShellNotification n = rig.Main.Notifications.Visible.Single(x => x.Id == RecorderViewModel.OneDriveNotificationId);
        StringAssert.Contains(n.Message, "OneDrive");
        Assert.AreEqual("InvokeActionAsync(Recorder, start)", rig.CallsOf("InvokeActionAsync")[^1], "it warns, and still records");

        rig.Main.Notifications.Dismiss(RecorderViewModel.OneDriveNotificationId);
        rig.Complete(r.ToggleCommand.ExecuteAsync(null));
        Assert.IsFalse(rig.Main.Notifications.Visible.Any(x => x.Id == RecorderViewModel.OneDriveNotificationId), "once per session");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void LoadingSendsNothing()
    {
        using var rig = new MainRig(TestContext);
        rig.Init();
        rig.Engine.ClearCalls();
        _ = rig.Main.Recorder.StatusText;
        _ = rig.Main.Recorder.Folder;
        _ = rig.Main.Recorder.CanToggle;
        Assert.IsEmpty(rig.CallsOf("SetValueAsync", "SetValueCoalesced", "InvokeActionAsync", "CallAsync"));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void FolderShowsTheDefaultWhenUnset()
    {
        using var rig = new MainRig(TestContext);
        rig.Init();
        StringAssert.EndsWith(rig.Main.Recorder.Folder, "ZeeSDR Recordings");
        Assert.IsTrue(rig.Complete(rig.Engine.SetValueAsync("Recorder", "folder", "\"D:\\\\Radio\"")).Ok);
        Assert.AreEqual(@"D:\Radio", rig.Main.Recorder.Folder);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void EstimateForTheRawSignal()
    {
        using MainRig rig = Started(TestContext, out _);
        rig.Complete(rig.Main.Recorder.RefreshEstimateAsync());
        Assert.AreEqual("About 35 GB per hour at this sample rate.", rig.Main.Recorder.EstimateText, "9.6 MB/s");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void RecentListsTheFolderAndPlaysOnlyItsOwnFiles()
    {
        using MainRig rig = Started(TestContext, out _);
        string dir = TestPaths.NewTempDir("rec");
        File.WriteAllBytes(Path.Combine(dir, "audio_2026-11-20_10-00-00_100300000Hz.wav"), RecordingsCatalogTests.Wav(48_000, 2, 16, 4000));
        Assert.IsTrue(rig.Complete(rig.Engine.SetValueAsync("Recorder", "folder", System.Text.Json.JsonSerializer.Serialize(dir))).Ok);
        var launcher = new FakeLauncher();
        RecorderViewModel r = rig.Main.Recorder;
        r.Launcher = launcher;
        rig.Complete(r.RefreshRecentAsync());
        RecordingFile f = r.Recent.Single();
        r.PlayCommand.Execute(f);
        CollectionAssert.AreEqual((string[])["file " + f.Path], launcher.Opened.ToArray());

        r.PlayCommand.Execute(f with { Path = @"C:\Windows\notepad.exe" });
        Assert.HasCount(1, launcher.Opened, "never a file the list didn't read itself");

        launcher.Result = false;
        r.PlayCommand.Execute(f);
        StringAssert.Contains(rig.Main.Status.Message, "couldn't open");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void PlayInZeeSdrSetsTheFileSourceFromTheHeader()
    {
        using MainRig rig = Started(TestContext, out _);
        string dir = TestPaths.NewTempDir("rec");
        string path = Path.Combine(dir, "baseband_2026-11-20_10-05-00_99000000Hz.wav");
        File.WriteAllBytes(path, RecordingsCatalogTests.Wav(1_024_000, 2, 32, 4096, floating: true));
        Assert.IsTrue(rig.Complete(rig.Engine.SetValueAsync("Recorder", "folder", System.Text.Json.JsonSerializer.Serialize(dir))).Ok);
        RecorderViewModel r = rig.Main.Recorder;
        rig.Complete(r.RefreshRecentAsync());
        rig.Engine.ClearCalls();
        rig.Complete(r.PlayInZeeSdrCommand.ExecuteAsync(r.Recent.Single()));
        string[] sets = rig.CallsOf("SetValueAsync");
        CollectionAssert.AreEqual(
            (string[])["SetValueAsync(source.File, float32, true)", "SetValueAsync(source.File, path, " + System.Text.Json.JsonSerializer.Serialize(path) + ")"],
            sets, "ruling I4: the float flag from the header, then the file");
        Assert.AreEqual("File", rig.Main.SelectedSource);
        Assert.AreEqual(0, rig.Engine.CountCalls("StartAsync"), "it does not start by itself");
    }
}
