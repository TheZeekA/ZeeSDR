// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using Microsoft.Extensions.Time.Testing;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class SettingViewModelTests
{
    private static readonly TimeSpan Wait = Bounded.Io;

    public TestContext TestContext { get; set; } = null!;

    /// <summary>A loaded catalog over the fixture, a fake clock and a queued UI dispatcher.</summary>
    private sealed class Rig : IDisposable
    {
        public Rig(TestContext tc)
        {
            Engine = new FakeEngine(Time);
            Sync = new SettingsSync(Engine, Catalog);
            Bounded.RunAsync(async () => { await Sync.LoadAllAsync().ConfigureAwait(false); return 0; }, Wait, "load", tc.CancellationToken)
                .GetAwaiter().GetResult();
            Engine.ClearCalls();
            Backend = new EngineSettingBackend(Engine);
        }

        public FakeTimeProvider Time { get; } = new(new DateTimeOffset(2026, 11, 17, 8, 0, 0, TimeSpan.Zero));

        public QueueDispatcher Ui { get; } = new();

        public FakeEngine Engine { get; }

        public SettingsCatalog Catalog { get; } = new();

        public SettingsSync Sync { get; }

        public ISettingBackend Backend { get; }

        public FakePicker Picker { get; } = new();

        public SettingViewModel Make(string owner, string key, ISettingBackend? backend = null)
        {
            var id = new SettingId(owner, key);
            Assert.IsTrue(Catalog.TryGet(id, out SettingDescriptor d), $"{id} is in the fixture");
            return new SettingViewModel(d, Catalog.ValueOf(id), backend ?? Backend, Picker, Ui, Time);
        }

        public void Dispose() => Sync.Dispose();
    }

    internal sealed class FakePicker : IFilePicker
    {
        public string? NextFile { get; set; }

        public string? NextFolder { get; set; }

        /// <summary>When set, <see cref="PickFileAsync"/> fails with it (a WinUI picker without a window, for example).</summary>
        public Exception? Throw { get; set; }

        public List<IReadOnlyList<string>> FileRequests { get; } = [];

        public Task<string?> PickFileAsync(IReadOnlyList<string> extensions)
        {
            FileRequests.Add(extensions);
            return Throw is { } e ? Task.FromException<string?>(e) : Task.FromResult(NextFile);
        }

        public Task<string?> PickFolderAsync() => Task.FromResult(NextFolder);
    }

    /// <summary>
    /// A backend whose <c>done</c> runs only when the test releases it, as in production where the worker posts it to
    /// the UI later. <see cref="Release"/> completes the oldest pending set.
    /// </summary>
    internal sealed class DeferredBackend : ISettingBackend
    {
        private readonly Queue<Action<EngineResult>> pending = new();

        public List<string> Sent { get; } = [];

        public int Pending => pending.Count;

        /// <summary>When set, <see cref="InvokeAsync"/> throws it synchronously.</summary>
        public Exception? InvokeThrows { get; set; }

        public void Set(SettingId id, string json, Action<EngineResult> done)
        {
            Sent.Add(json);
            pending.Enqueue(done);
        }

        public void Release(EngineResult r) => pending.Dequeue()(r);

        public Task<EngineResult> InvokeAsync(SettingId id) =>
            InvokeThrows is { } e ? throw e : Task.FromResult(EngineResult.Success);
    }

    private static JsonElement Json(string text)
    {
        using var doc = JsonDocument.Parse(text);
        return doc.RootElement.Clone();
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ToggleSendsJsonTrue()
    {
        using var rig = new Rig(TestContext);
        using SettingViewModel vm = rig.Make("Radio", "stereo");
        Assert.AreEqual(ControlKind.Toggle, vm.Kind);
        Assert.IsFalse(vm.BoolValue);

        vm.BoolValue = true;

        CollectionAssert.Contains(rig.Engine.Calls.ToArray(), "SetValueCoalesced(Radio, stereo, true)");
        Assert.AreEqual(1, rig.Engine.CountCalls("SetValueCoalesced"));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void EchoTimerPostsToUiThread()
    {
        using var rig = new Rig(TestContext);
        using SettingViewModel vm = rig.Make("source.RTL-SDR", "gain");
        vm.NumberValue = 20;
        vm.OnEngineValue(Json("33.5"));
        Assert.AreEqual(20, vm.NumberValue, "an echo inside the edit window does not move the control");

        rig.Time.Advance(TimeSpan.FromMilliseconds(400));
        Assert.AreEqual(20, vm.NumberValue, "the timer only posts; it never touches the view-model itself");
        Assert.IsGreaterThan(0, rig.Ui.PendingCount);

        rig.Ui.RunAll();
        Assert.AreEqual(33.5, vm.NumberValue);
        Assert.AreEqual("33.5 dB", vm.ValueText);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void FailedSetRevertsAndShowsError()
    {
        using var rig = new Rig(TestContext);
        using SettingViewModel vm = rig.Make("source.RTL-SDR", "gain");
        Assert.AreEqual(29.7, vm.NumberValue);
        rig.Engine.FailNext("SetValueCoalesced", EngineStatus.OutOfRange, "too high");

        vm.NumberValue = 60;

        Assert.AreEqual(29.7, vm.NumberValue, "the display reverts to the engine value");
        Assert.AreEqual("too high", vm.Error);

        // The edit window was cleared: an echo now shows at once.
        vm.OnEngineValue(Json("30"));
        Assert.AreEqual(30, vm.NumberValue);

        // The next successful change clears the error.
        vm.NumberValue = 31;
        Assert.IsNull(vm.Error);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void EchoesDuringDragDoNotMoveTheSlider()
    {
        foreach (string last in new[] { "12", "11.9" })
        {
            using var rig = new Rig(TestContext);
            using SettingViewModel vm = rig.Make("source.RTL-SDR", "gain");

            vm.NumberValue = 10;                               // 0 ms
            rig.Time.Advance(TimeSpan.FromMilliseconds(20));
            vm.NumberValue = 11;                               // 20 ms
            rig.Time.Advance(TimeSpan.FromMilliseconds(20));
            vm.NumberValue = 12;                               // 40 ms
            rig.Time.Advance(TimeSpan.FromMilliseconds(10));
            vm.OnEngineValue(Json("10"));                      // 50 ms
            rig.Ui.RunAll();
            Assert.AreEqual(12, vm.NumberValue);
            rig.Time.Advance(TimeSpan.FromMilliseconds(10));
            vm.OnEngineValue(Json("11"));                      // 60 ms
            rig.Ui.RunAll();
            Assert.AreEqual(12, vm.NumberValue);
            rig.Time.Advance(TimeSpan.FromMilliseconds(10));
            vm.OnEngineValue(Json(last));                      // 70 ms
            rig.Ui.RunAll();
            Assert.AreEqual(12, vm.NumberValue, "still inside the edit window");

            rig.Time.Advance(TimeSpan.FromMilliseconds(300));
            rig.Ui.RunAll();
            Assert.AreEqual(double.Parse(last, System.Globalization.CultureInfo.InvariantCulture), vm.NumberValue, $"last echo {last}");
            Assert.AreEqual(3, rig.Engine.CountCalls("SetValueCoalesced"), "echoes never send");
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void PercentMapsZeroToOne()
    {
        using var rig = new Rig(TestContext);
        rig.Catalog.SetValue(new SettingId("Radio", "volume"), Json("0.75"));
        using SettingViewModel vm = rig.Make("Radio", "volume");
        Assert.AreEqual(ControlKind.Percent, vm.Kind);
        Assert.AreEqual(75, vm.NumberValue);
        Assert.AreEqual(0, vm.Minimum);
        Assert.AreEqual(100, vm.Maximum);

        vm.NumberValue = 40;

        CollectionAssert.Contains(rig.Engine.Calls.ToArray(), "SetValueCoalesced(Radio, volume, 0.4)");
        Assert.AreEqual("40 %", vm.ValueText);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void EnumSelectsOptionByValue()
    {
        using var rig = new Rig(TestContext);
        using SettingViewModel vm = rig.Make("source.RTL-SDR", "directSampling");
        Assert.IsNotNull(vm.SelectedOption);
        Assert.AreEqual("off", vm.SelectedOption.Value);
        Assert.AreSame(vm.Options.Single(o => o.Value == "off"), vm.SelectedOption);

        OptionViewModel other = vm.Options.First(o => o.Value != "off");
        vm.OnEngineValue(Json(JsonSerializer.Serialize(other.Value)));
        Assert.AreSame(other, vm.SelectedOption, "an engine value selects the option with that value");

        OptionViewModel third = vm.Options[^1];
        vm.SelectedOption = third;
        CollectionAssert.Contains(rig.Engine.Calls.ToArray(), $"SetValueCoalesced(source.RTL-SDR, directSampling, \"{third.Value}\")");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void EmptyEnumShowsRefreshHint()
    {
        using var rig = new Rig(TestContext);
        using var panel = SettingsPanelViewModelTests.NewPanel(rig.Engine, rig.Catalog, rig.Sync, rig.Ui, rig.Time, out _);
        panel.SelectedSource = "RTL-SDR";
        SettingViewModel? device = panel.Find(new SettingId("source.RTL-SDR", "device"));
        Assert.IsNotNull(device);
        Assert.AreEqual(ControlKind.Choice, device.Kind);
        Assert.IsTrue(device.OwnerHasRefresh, "the panel sees the owner's refresh action");
        // Since the ABI 3 dump the engine lists one placeholder choice that explains itself ("No RTL-SDR found…").
        Assert.AreEqual("", device.Options.Single().Value);

        // A choice the owner sends with no options at all gets the shell's own hint.
        using var none = new SettingViewModel(device.Descriptor with { Options = [] }, Json("\"\""), rig.Backend, rig.Picker, rig.Ui, rig.Time)
        {
            OwnerHasRefresh = true,
        };
        StringAssert.Contains(none.EmptyStateText, "Refresh");

        // An owner without a refresh action has nothing to press.
        SettingDescriptor d = device.Descriptor with { Id = new SettingId("Recorder", "device"), Options = [] };
        using var lone = new SettingViewModel(d, Json("\"\""), rig.Backend, rig.Picker, rig.Ui, rig.Time);
        Assert.AreEqual("Nothing available", lone.EmptyStateText);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public async Task FileBrowseSetsPathFromPicker()
    {
        using var rig = new Rig(TestContext);
        using SettingViewModel vm = rig.Make("source.File", "path");
        Assert.AreEqual(ControlKind.File, vm.Kind);
        vm.FileExists = _ => true;
        rig.Picker.NextFile = @"C:\Zoë\a.wav";

        await Bounded.RunAsync(async () => { await vm.BrowseCommand.ExecuteAsync(null).ConfigureAwait(false); return 0; }, Wait, "browse", TestContext.CancellationToken);
        Assert.AreEqual(0, rig.Engine.CountCalls("SetValueCoalesced"), "sent only once the file is known to exist");
        RunFileCheck(rig);

        CollectionAssert.Contains(rig.Engine.Calls.ToArray(), "SetValueCoalesced(source.File, path, \"C:\\\\Zoë\\\\a.wav\")");
        Assert.AreEqual(@"C:\Zoë\a.wav", vm.TextValue);
        Assert.HasCount(1, rig.Picker.FileRequests);

        // Cancelling the picker sends nothing.
        rig.Picker.NextFile = null;
        await Bounded.RunAsync(async () => { await vm.BrowseCommand.ExecuteAsync(null).ConfigureAwait(false); return 0; }, Wait, "browse cancelled", TestContext.CancellationToken);
        Assert.AreEqual(1, rig.Engine.CountCalls("SetValueCoalesced"));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ReadoutShowsTelemetry()
    {
        using var rig = new Rig(TestContext);
        using SettingViewModel vm = rig.Make("Radio", "snrDb");
        Assert.AreEqual(ControlKind.Readout, vm.Kind);
        Assert.AreEqual("—", vm.ValueText);

        vm.OnTelemetry(Json("31.0"));
        Assert.AreEqual("31.0 dB", vm.ValueText);

        vm.OnTelemetry(Json("null"));
        Assert.AreEqual("—", vm.ValueText);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public async Task ActionInvokesAndReportsFailure()
    {
        using var rig = new Rig(TestContext);
        using SettingViewModel vm = rig.Make("source.RTL-SDR", "refresh");
        Assert.AreEqual(ControlKind.Action, vm.Kind);
        rig.Engine.FailNext("InvokeActionAsync", EngineStatus.Device, "no dongle");

        await Bounded.RunAsync(async () => { await vm.InvokeCommand.ExecuteAsync(null).ConfigureAwait(false); return 0; }, Wait, "invoke", TestContext.CancellationToken);
        Assert.AreEqual("no dongle", vm.Error);
        Assert.IsFalse(vm.IsBusy);

        await Bounded.RunAsync(async () => { await vm.InvokeCommand.ExecuteAsync(null).ConfigureAwait(false); return 0; }, Wait, "invoke again", TestContext.CancellationToken);
        Assert.IsNull(vm.Error);
        Assert.AreEqual(2, rig.Engine.CountCalls("InvokeActionAsync(source.RTL-SDR, refresh)"));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void StepFallsBackToHundredthOfRange()
    {
        using var rig = new Rig(TestContext);
        using SettingViewModel squelch = rig.Make("Radio", "squelchLevel");
        Assert.AreEqual(1, squelch.Step, 1e-12, "step 0 → (max − min) / 100");
        using SettingViewModel gain = rig.Make("source.RTL-SDR", "gain");
        Assert.AreEqual(0.1, gain.Step, 1e-12);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void TogglePinRaisesOnlyWhenPinnable()
    {
        using var rig = new Rig(TestContext);
        using SettingViewModel stereo = rig.Make("Radio", "stereo");
        using SettingViewModel volume = rig.Make("Radio", "volume");
        Assert.IsTrue(stereo.CanPin);
        Assert.IsFalse(volume.CanPin, "a simple-tier setting can't be pinned");
        var raised = new List<(SettingViewModel, bool)>();
        stereo.PinToggled += (v, p) => raised.Add((v, p));
        volume.PinToggled += (v, p) => raised.Add((v, p));

        stereo.TogglePinCommand.Execute(null);
        volume.TogglePinCommand.Execute(null);

        Assert.HasCount(1, raised);
        Assert.AreSame(stereo, raised[0].Item1);
        Assert.IsTrue(raised[0].Item2);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void EchoWhileSetInFlightWaitsForDone()
    {
        using var rig = new Rig(TestContext);
        var backend = new DeferredBackend();
        using SettingViewModel vm = rig.Make("source.RTL-SDR", "gain", backend);

        vm.NumberValue = 20;
        rig.Time.Advance(TimeSpan.FromMilliseconds(400));
        rig.Ui.RunAll();
        Assert.AreEqual(1, backend.Pending, "the set is still in flight after the edit window");
        vm.OnEngineValue(Json("25"));
        Assert.AreEqual(20, vm.NumberValue, "an owner value is not shown while a set is in flight");

        backend.Release(EngineResult.Success);
        Assert.AreEqual(25, vm.NumberValue, "the done shows the value that arrived meanwhile");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SlowSetDoneBeforeEchoNeverShowsPreEditValue()
    {
        using var rig = new Rig(TestContext);
        var backend = new DeferredBackend();
        using SettingViewModel vm = rig.Make("source.RTL-SDR", "gain", backend);
        Assert.AreEqual(29.7, vm.NumberValue);
        var shown = new List<double>();
        vm.PropertyChanged += (_, e) => { if (e.PropertyName == nameof(SettingViewModel.NumberValue)) { shown.Add(vm.NumberValue); } };

        vm.NumberValue = 20;
        rig.Time.Advance(TimeSpan.FromSeconds(3)); // a slow engine (an RTL-SDR start ahead in the queue)
        rig.Ui.RunAll();
        backend.Release(EngineResult.Success); // done reaches the UI before the SETTING_CHANGED echo
        Assert.AreEqual(20, vm.NumberValue);

        vm.OnEngineValue(Json("19.9")); // the echo (the engine snapped the value)
        Assert.AreEqual(19.9, vm.NumberValue);
        CollectionAssert.DoesNotContain(shown, 29.7, "the control never jumps back to the pre-edit value");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void WindowEndWithoutEchoKeepsLocalValue()
    {
        using var rig = new Rig(TestContext);
        var backend = new DeferredBackend();
        using SettingViewModel vm = rig.Make("source.RTL-SDR", "gain", backend);

        vm.NumberValue = 20;
        rig.Time.Advance(TimeSpan.FromMilliseconds(100));
        backend.Release(EngineResult.Success);
        rig.Time.Advance(TimeSpan.FromMilliseconds(300));
        rig.Ui.RunAll();
        Assert.AreEqual(20, vm.NumberValue, "no echo yet: the stale pre-edit value is not shown");

        vm.OnEngineValue(Json("20.1"));
        Assert.AreEqual(20.1, vm.NumberValue, "the late echo shows at once");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SupersededDonesReturnToIdle()
    {
        // Pins existing behaviour: the worker's "superseded" dones count down like any other.
        using var rig = new Rig(TestContext);
        var backend = new DeferredBackend();
        using SettingViewModel vm = rig.Make("source.RTL-SDR", "gain", backend);
        vm.NumberValue = 10;
        vm.NumberValue = 11;
        vm.NumberValue = 12;
        var superseded = new EngineResult(EngineStatus.Ok, "superseded");
        backend.Release(superseded);
        backend.Release(superseded);
        rig.Time.Advance(TimeSpan.FromMilliseconds(400));
        rig.Ui.RunAll();
        vm.OnEngineValue(Json("5"));
        Assert.AreEqual(12, vm.NumberValue, "the last set is still in flight");

        backend.Release(EngineResult.Success);
        vm.OnEngineValue(Json("12"));
        Assert.AreEqual(12, vm.NumberValue);
        vm.OnEngineValue(Json("13"));
        Assert.AreEqual(13, vm.NumberValue, "nothing is in flight any more: owner values show at once");
        Assert.IsNull(vm.Error);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ClearedNumberBoxReshowsEngineValue()
    {
        using var rig = new Rig(TestContext);
        using SettingViewModel gain = rig.Make("source.RTL-SDR", "gain");
        gain.NumberValue = double.NaN; // a NumberBox the user emptied
        Assert.AreEqual(29.7, gain.NumberValue);

        using SettingViewModel bw = rig.Make("Radio", "bandwidth");
        Assert.AreEqual(ControlKind.Frequency, bw.Kind);
        bw.FrequencyHz = double.NaN;
        Assert.AreEqual(150000, bw.FrequencyHz);
        bw.NumberValue = double.NaN;
        Assert.AreEqual(150000, bw.NumberValue);
        Assert.AreEqual(0, rig.Engine.CountCalls("SetValueCoalesced"), "nothing is sent");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public async Task ThrowingPickerSetsErrorAndSendsNothing()
    {
        using var rig = new Rig(TestContext);
        using SettingViewModel vm = rig.Make("source.File", "path");
        rig.Picker.Throw = new InvalidOperationException("no window handle");

        await Bounded.RunAsync(async () => { await vm.BrowseCommand.ExecuteAsync(null).ConfigureAwait(false); return 0; }, Wait, "browse", TestContext.CancellationToken);

        Assert.IsFalse(string.IsNullOrEmpty(vm.Error));
        Assert.IsFalse(vm.IsBusy);
        Assert.AreEqual(0, rig.Engine.CountCalls("SetValueCoalesced"));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public async Task ThrowingInvokeSetsError()
    {
        using var rig = new Rig(TestContext);
        var backend = new DeferredBackend { InvokeThrows = new InvalidOperationException("boom") };
        using SettingViewModel vm = rig.Make("source.RTL-SDR", "refresh", backend);

        await Bounded.RunAsync(async () => { await vm.InvokeCommand.ExecuteAsync(null).ConfigureAwait(false); return 0; }, Wait, "invoke", TestContext.CancellationToken);

        Assert.IsFalse(string.IsNullOrEmpty(vm.Error));
        Assert.IsFalse(vm.IsBusy);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void OptionToStringIsItsLabel()
    {
        // A list without an item template (and a screen reader) shows the item's text: the label, not the record dump.
        Assert.AreEqual("Wide FM", new OptionViewModel("WFM", "Wide FM", "help").ToString());
    }
    /// <summary>Waits (bounded) for the file check to post its result to the UI queue, then runs the queue.</summary>
    private void RunFileCheck(Rig rig)
    {
        Bounded.Wait(() => rig.Ui.PendingCount > 0, Wait, "the file check's result", TestContext.CancellationToken);
        rig.Ui.RunAll();
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void TypedFilePathIsUnquotedCheckedOffTheUiThreadThenSent()
    {
        using var rig = new Rig(TestContext);
        using SettingViewModel vm = rig.Make("source.File", "path");
        int uiThread = Environment.CurrentManagedThreadId;
        int checkedOn = uiThread;
        string? checkedPath = null;
        vm.FileExists = p =>
        {
            checkedOn = Environment.CurrentManagedThreadId;
            checkedPath = p;
            return true;
        };

        vm.TextValue = "  \"C:\\Zoë\\rec.wav\" ";
        Assert.AreEqual(0, rig.Engine.CountCalls("SetValueCoalesced"), "nothing is sent before the check");
        RunFileCheck(rig);

        Assert.AreEqual(@"C:\Zoë\rec.wav", checkedPath);
        Assert.AreNotEqual(uiThread, checkedOn, "the check runs off the UI thread");
        CollectionAssert.Contains(rig.Engine.Calls.ToArray(), "SetValueCoalesced(source.File, path, \"C:\\\\Zoë\\\\rec.wav\")");
        Assert.AreEqual(@"C:\Zoë\rec.wav", vm.TextValue);
        Assert.IsNull(vm.Error);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NetworkOrRelativeFilePathIsRefusedInline()
    {
        using var rig = new Rig(TestContext);
        using SettingViewModel vm = rig.Make("source.File", "path");
        string before = vm.TextValue;
        bool checkedAny = false;
        vm.FileExists = _ => checkedAny = true;

        vm.TextValue = @"\\nas\radio\x.wav";
        Assert.AreEqual(LocalFilePath.NetworkPath, vm.Error);
        Assert.AreEqual(before, vm.TextValue, "the box shows the owner's path again");

        vm.TextValue = "rec.wav";
        Assert.AreEqual(LocalFilePath.NotFullPath, vm.Error);

        Assert.IsFalse(checkedAny, "a refused path is never touched on disk");
        Assert.AreEqual(0, rig.Engine.CountCalls("SetValueCoalesced"));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void MissingFileIsRefusedInline()
    {
        using var rig = new Rig(TestContext);
        using SettingViewModel vm = rig.Make("source.File", "path");
        vm.FileExists = _ => false;

        vm.TextValue = @"C:\nothing\here.wav";
        RunFileCheck(rig);

        Assert.AreEqual(LocalFilePath.Missing, vm.Error);
        Assert.AreEqual(0, rig.Engine.CountCalls("SetValueCoalesced"));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void StuckFileCheckTimesOut()
    {
        using var rig = new Rig(TestContext);
        using SettingViewModel vm = rig.Make("source.File", "path");
        using var gate = new ManualResetEventSlim(false);
        using var started = new ManualResetEventSlim(false);
        vm.FileExists = _ =>
        {
            started.Set();
            gate.Wait(TimeSpan.FromSeconds(20));
            return true;
        };

        try
        {
            vm.TextValue = @"C:\slow\x.wav";
            Assert.IsTrue(started.Wait(Wait, TestContext.CancellationToken), "the check started");
            rig.Time.Advance(SettingViewModel.FileCheckTimeout);
            RunFileCheck(rig);

            Assert.AreEqual(LocalFilePath.Slow, vm.Error);
            Assert.AreEqual(0, rig.Engine.CountCalls("SetValueCoalesced"));
        }
        finally
        {
            gate.Set();
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void OnlyTheLatestTypedFileIsSent()
    {
        using var rig = new Rig(TestContext);
        using SettingViewModel vm = rig.Make("source.File", "path");
        vm.FileExists = _ => true;

        vm.TextValue = @"C:\a.wav";
        vm.TextValue = @"C:\b.wav";
        Bounded.Wait(() => rig.Ui.PendingCount >= 2, Wait, "both checks", TestContext.CancellationToken);
        rig.Ui.RunAll();

        Assert.AreEqual(1, rig.Engine.CountCalls("SetValueCoalesced"));
        CollectionAssert.Contains(rig.Engine.Calls.ToArray(), "SetValueCoalesced(source.File, path, \"C:\\\\b.wav\")");
    }

    /// <summary>
    /// A control that moves its own value while the view-model announces a new range or option list (a slider clamping
    /// into its new minimum, a list clearing its selection) writes that value back during the notification. It is not
    /// the user's edit: nothing is sent, and the owner's value is shown again.
    /// </summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ControlWritesDuringDescriptorUpdateAreNotSent()
    {
        using var rig = new Rig(TestContext);
        using SettingViewModel vm = rig.Make("source.RTL-SDR", "gain");
        double owner = vm.NumberValue;
        SettingDescriptor d = vm.Descriptor;
        double newMin = owner + 1; // above the owner's value: a slider clamps up to it
        vm.PropertyChanged += (_, e) =>
        {
            if (e.PropertyName == nameof(SettingViewModel.Minimum))
            {
                vm.NumberValue = vm.Minimum; // as a bound slider's ValueChanged handler would
            }
        };

        vm.UpdateDescriptor(d with { Min = newMin, Max = Math.Max(d.Max, newMin + 10) });
        rig.Ui.RunAll();

        Assert.AreEqual(0, rig.Engine.CountCalls("SetValueCoalesced"), string.Join("\n", rig.Engine.Calls));
        Assert.AreEqual(owner, vm.NumberValue, "the owner's value is shown");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ObservedBackendReportsThenForwards()
    {
        using var rig = new Rig(TestContext);
        var seen = new List<string>();
        var observed = new ObservedSettingBackend(rig.Backend, id => seen.Add($"{id.Owner}/{id.Key} sent={rig.Engine.CountCalls("SetValueCoalesced")}"));
        using SettingViewModel vm = rig.Make("Radio", "stereo", observed);

        vm.OnEngineValue(Json("true")); // an owner value is never a send
        Assert.IsEmpty(seen);

        vm.BoolValue = false;

        Assert.HasCount(1, seen);
        Assert.AreEqual("Radio/stereo sent=0", seen[0], "reported before it is forwarded");
        Assert.AreEqual(1, rig.Engine.CountCalls("SetValueCoalesced"));
    }
}
