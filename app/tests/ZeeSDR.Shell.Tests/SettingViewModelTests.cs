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
    private static readonly TimeSpan Wait = TimeSpan.FromSeconds(5);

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

        public SettingViewModel Make(string owner, string key)
        {
            var id = new SettingId(owner, key);
            Assert.IsTrue(Catalog.TryGet(id, out SettingDescriptor d), $"{id} is in the fixture");
            return new SettingViewModel(d, Catalog.ValueOf(id), Backend, Picker, Ui, Time);
        }

        public void Dispose() => Sync.Dispose();
    }

    internal sealed class FakePicker : IFilePicker
    {
        public string? NextFile { get; set; }

        public List<IReadOnlyList<string>> FileRequests { get; } = [];

        public Task<string?> PickFileAsync(IReadOnlyList<string> extensions)
        {
            FileRequests.Add(extensions);
            return Task.FromResult(NextFile);
        }

        public Task<string?> PickFolderAsync() => Task.FromResult<string?>(null);
    }

    private static JsonElement Json(string text)
    {
        using var doc = JsonDocument.Parse(text);
        return doc.RootElement.Clone();
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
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

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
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

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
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

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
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

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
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

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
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

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EmptyEnumShowsRefreshHint()
    {
        using var rig = new Rig(TestContext);
        using var panel = SettingsPanelViewModelTests.NewPanel(rig.Engine, rig.Catalog, rig.Sync, rig.Ui, rig.Time, out _);
        panel.SelectedSource = "RTL-SDR";
        SettingViewModel? device = panel.Find(new SettingId("source.RTL-SDR", "device"));
        Assert.IsNotNull(device);
        Assert.IsEmpty(device.Options);
        Assert.AreEqual(ControlKind.Choice, device.Kind);
        StringAssert.Contains(device.EmptyStateText, "Refresh");

        // An owner without a refresh action has nothing to press.
        SettingDescriptor d = device.Descriptor with { Id = new SettingId("Recorder", "device") };
        using var lone = new SettingViewModel(d, Json("\"\""), rig.Backend, rig.Picker, rig.Ui, rig.Time);
        Assert.AreEqual("Nothing available", lone.EmptyStateText);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public async Task FileBrowseSetsPathFromPicker()
    {
        using var rig = new Rig(TestContext);
        using SettingViewModel vm = rig.Make("source.File", "path");
        Assert.AreEqual(ControlKind.File, vm.Kind);
        rig.Picker.NextFile = @"C:\Zoë\a.wav";

        await Bounded.RunAsync(async () => { await vm.BrowseCommand.ExecuteAsync(null).ConfigureAwait(false); return 0; }, Wait, "browse", TestContext.CancellationToken);

        CollectionAssert.Contains(rig.Engine.Calls.ToArray(), "SetValueCoalesced(source.File, path, \"C:\\\\Zoë\\\\a.wav\")");
        Assert.AreEqual(@"C:\Zoë\a.wav", vm.TextValue);
        Assert.HasCount(1, rig.Picker.FileRequests);

        // Cancelling the picker sends nothing.
        rig.Picker.NextFile = null;
        await Bounded.RunAsync(async () => { await vm.BrowseCommand.ExecuteAsync(null).ConfigureAwait(false); return 0; }, Wait, "browse cancelled", TestContext.CancellationToken);
        Assert.AreEqual(1, rig.Engine.CountCalls("SetValueCoalesced"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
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

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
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

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void StepFallsBackToHundredthOfRange()
    {
        using var rig = new Rig(TestContext);
        using SettingViewModel squelch = rig.Make("Radio", "squelchLevel");
        Assert.AreEqual(1, squelch.Step, 1e-12, "step 0 → (max − min) / 100");
        using SettingViewModel gain = rig.Make("source.RTL-SDR", "gain");
        Assert.AreEqual(0.1, gain.Step, 1e-12);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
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
}
