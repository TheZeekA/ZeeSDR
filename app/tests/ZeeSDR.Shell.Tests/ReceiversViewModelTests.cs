// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Tests.Shared;
using static ZeeSDR.Shell.Tests.MainViewModelTests;

namespace ZeeSDR.Shell.Tests;

/// <summary>3c receivers (3b plan Task 8): at most four radios; the Radio section follows the selected one.</summary>
[TestClass]
public class ReceiversViewModelTests
{
    public TestContext TestContext { get; set; } = null!;

    private sealed class RemoveDialogs(bool answer) : IDialogs
    {
        public List<(string Name, string UsedBy)> Asked { get; } = [];

        public Task<bool> ConfirmRemoveReceiverAsync(string name, string usedBy)
        {
            Asked.Add((name, usedBy));
            return Task.FromResult(answer);
        }

        public Task<bool?> ShowPagerNoticeAsync() => Task.FromResult<bool?>(false);
    }

    private static MainRig Rig(TestContext tc)
    {
        var rig = new MainRig(tc);
        rig.Init();
        rig.Engine.Emit(new EngineEvent(EngineEventType.SampleRateChanged, "core", "{\"sampleRate\":2048000}")); // ±1.024 MHz
        return rig;
    }

    private void Pump(MainRig rig, Func<bool> cond, string what) => Bounded.Wait(() =>
    {
        rig.Ui.RunAll();
        return cond();
    }, Bounded.Io, what, TestContext.CancellationToken);

    private void Add(MainRig rig, int expectCount)
    {
        Assert.IsTrue(rig.Complete(rig.Main.Receivers.AddAsync()), rig.Main.Receivers.Error);
        Pump(rig, () => rig.Main.Receivers.Items.Count == expectCount, $"{expectCount} receivers");
    }

    private static IEnumerable<SettingViewModel> RadioRows(MainRig rig) =>
        rig.Panel.Sections.Where(s => s.Id == SectionIds.Radio).SelectMany(s => s.Groups).SelectMany(g => g.Settings);

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void AddNamesAndPlaces()
    {
        using MainRig rig = Rig(TestContext);
        ReceiversViewModel r = rig.Main.Receivers;
        Assert.HasCount(1, r.Items);
        Assert.IsFalse(r.HasSeveral, "one receiver: the bar stays out of the way");
        Assert.AreEqual("Radio 2", r.NextName());
        double centre = rig.Main.CentreHz;
        double selectedHz = centre + rig.Main.SelectedVfo!.OffsetHz;
        rig.Engine.ClearCalls();

        Add(rig, 2);

        CollectionAssert.AreEqual((string[])["CreateInstanceAsync(radio, Radio 2)", $"TuneVfoAsync(Radio 2, {selectedHz + 100_000})"],
            rig.CallsOf("CreateInstanceAsync", "TuneVfoAsync"), "one channel step (the snap) above the selected receiver");
        CollectionAssert.AreEqual((string[])["Radio", "Radio 2"], r.Items.Select(i => i.Name).ToArray());
        CollectionAssert.AreEqual((int[])[0, 1], r.Items.Select(i => i.ColorIndex).ToArray());
        Assert.IsTrue(r.HasSeveral);
        Assert.AreEqual("Radio 3", r.NextName());
    }

    [TestMethod]
    public void PlaceStaysInsideTheBand()
    {
        using MainRig rig = Rig(TestContext);
        rig.Engine.Emit(new EngineEvent(EngineEventType.VfoChanged, "Radio", // near the top edge of the ±1.024 MHz band
            "{\"name\":\"Radio\",\"offsetHz\":980000.0,\"bandwidthHz\":12500.0,\"minBw\":1000.0,\"maxBw\":250000.0,\"snapInterval\":100000.0,\"reference\":1,\"bandwidthLocked\":false,\"selected\":true}"));
        rig.Ui.RunAll();
        Assert.AreEqual(980000, rig.Main.SelectedVfo!.OffsetHz);
        double sel = rig.Main.CentreHz + rig.Main.SelectedVfo!.OffsetHz;
        Assert.AreEqual(sel - 100_000, rig.Main.Receivers.PlaceFor(), "above leaves the band, so below");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void AddDisabledAtFour()
    {
        using MainRig rig = Rig(TestContext);
        ReceiversViewModel r = rig.Main.Receivers;
        Assert.IsTrue(r.CanAdd);
        StringAssert.StartsWith(r.AddTooltip, "Add a receiver");
        Add(rig, 2);
        Add(rig, 3);
        Add(rig, 4);

        Assert.IsFalse(r.CanAdd);
        Assert.AreEqual("Up to 4 receivers at once. Remove one first.", r.AddTooltip, "the engine's own words");
        rig.Engine.ClearCalls();
        Assert.IsFalse(rig.Complete(r.AddAsync()));
        Assert.AreEqual(0, rig.Engine.CountCalls("CreateInstanceAsync"));
        Assert.AreEqual("Up to 4 receivers at once. Remove one first.", r.Error);
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void EngineRefusalShownInItsWords()
    {
        using MainRig rig = Rig(TestContext);
        rig.Engine.FailNext("CreateInstanceAsync", EngineStatus.Rejected, "Up to 4 receivers at once. Remove one first.");
        Assert.IsFalse(rig.Complete(rig.Main.Receivers.AddAsync()));
        Assert.AreEqual("Up to 4 receivers at once. Remove one first.", rig.Main.Receivers.Error);
        Assert.AreEqual(0, rig.Engine.CountCalls("TuneVfoAsync"), "nothing to tune");
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void LastCannotBeRemoved()
    {
        using MainRig rig = Rig(TestContext);
        ReceiversViewModel r = rig.Main.Receivers;
        Assert.IsFalse(rig.Complete(r.RemoveAsync("Radio")));
        Assert.AreEqual("The last receiver can't be removed.", r.Error);
        Assert.AreEqual(0, rig.Engine.CountCalls("DeleteInstanceAsync"));

        Add(rig, 2);
        Assert.IsTrue(rig.Complete(r.RemoveAsync("Radio 2")));
        Pump(rig, () => r.Items.Count == 1, "back to one");
        Assert.IsNull(r.Error);
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void RemoveConfirmationNamesRecorder()
    {
        using MainRig rig = Rig(TestContext);
        ReceiversViewModel r = rig.Main.Receivers;
        Add(rig, 2);
        rig.Engine.Emit(new EngineEvent(EngineEventType.SettingChanged, "Recorder", "{\"key\":\"audioStream\",\"value\":\"Radio 2\"}"));
        rig.Engine.Emit(new EngineEvent(EngineEventType.Telemetry, "Recorder", "{\"key\":\"recording\",\"value\":true}"));
        Assert.AreEqual("the recording", r.UsedBy("Radio 2"));
        Assert.IsNull(r.UsedBy("Radio"), "the recorder isn't on that one");

        var no = new RemoveDialogs(false);
        r.Dialogs = no;
        rig.Engine.ClearCalls();
        Assert.IsFalse(rig.Complete(r.RemoveAsync("Radio 2")));
        CollectionAssert.AreEqual(new[] { ("Radio 2", "the recording") }, no.Asked);
        Assert.AreEqual(0, rig.Engine.CountCalls("DeleteInstanceAsync"), "kept");

        r.Dialogs = new RemoveDialogs(true);
        Assert.IsTrue(rig.Complete(r.RemoveAsync("Radio 2")));
        Assert.AreEqual(1, rig.Engine.CountCalls("DeleteInstanceAsync"));
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void RemoveInUseWithoutDialogsRefused()
    {
        using MainRig rig = Rig(TestContext);
        ReceiversViewModel r = rig.Main.Receivers;
        Add(rig, 2);
        rig.Engine.Emit(new EngineEvent(EngineEventType.SettingChanged, "Recorder", "{\"key\":\"audioStream\",\"value\":\"Radio 2\"}"));
        rig.Engine.Emit(new EngineEvent(EngineEventType.Telemetry, "Recorder", "{\"key\":\"recording\",\"value\":true}"));
        Assert.IsFalse(rig.Complete(r.RemoveAsync("Radio 2")));
        Assert.AreEqual(0, rig.Engine.CountCalls("DeleteInstanceAsync"));
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void SelectCallsEngineAndRadioSectionFollows()
    {
        using MainRig rig = Rig(TestContext);
        ReceiversViewModel r = rig.Main.Receivers;
        Add(rig, 2);
        Pump(rig, () => RadioRows(rig).Any(), "the Radio section");
        Assert.IsTrue(RadioRows(rig).All(s => s.Id.Owner == "Radio"), "only the selected receiver's settings");
        rig.Engine.ClearCalls();

        Assert.IsTrue(rig.Complete(r.SelectAsync("Radio 2")).Ok);
        Pump(rig, () => rig.Main.SelectedVfo?.Name == "Radio 2", "Radio 2 selected");

        CollectionAssert.AreEqual((string[])["SelectVfoAsync(Radio 2)"], rig.CallsOf("SelectVfoAsync"));
        Assert.AreEqual("Radio 2", rig.Panel.SelectedRadio);
        Pump(rig, () => RadioRows(rig).Any(s => s.Id.Owner == "Radio 2"), "Radio 2's rows");
        Assert.IsTrue(RadioRows(rig).All(s => s.Id.Owner == "Radio 2"), string.Join(", ", RadioRows(rig).Select(s => s.Id)));
        CollectionAssert.AreEqual((bool[])[false, true], r.Items.Select(i => i.Selected).ToArray());
        Assert.AreEqual(0, rig.CallsOf("SetValueAsync").Length, "rebuilding the section sends no settings: " + string.Join(" | ", rig.Engine.Calls));
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void MuteTogglesStream()
    {
        using MainRig rig = Rig(TestContext);
        rig.Engine.ClearCalls();
        rig.Complete(rig.Main.Receivers.ToggleMuteAsync("Radio"));
        CollectionAssert.AreEqual((string[])["SetValueAsync(core, stream.Radio.muted, true)"], rig.CallsOf("SetValueAsync"));
        Pump(rig, () => rig.Main.Receivers.Items[0].Muted, "shown muted");

        rig.Engine.ClearCalls();
        rig.Complete(rig.Main.Receivers.ToggleMuteAsync("Radio"));
        CollectionAssert.AreEqual((string[])["SetValueAsync(core, stream.Radio.muted, false)"], rig.CallsOf("SetValueAsync"));
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void DecoderAndToolVfosAreNotReceivers()
    {
        using MainRig rig = Rig(TestContext);
        rig.Engine.Emit(new EngineEvent(EngineEventType.VfoChanged, "Pager Decoder",
            "{\"name\":\"Pager Decoder\",\"offsetHz\":0,\"bandwidthHz\":12500,\"minBw\":12500,\"maxBw\":12500,\"snapInterval\":0,\"reference\":1,\"bandwidthLocked\":true,\"selected\":false,\"selectable\":false}"));
        rig.Engine.Emit(new EngineEvent(EngineEventType.VfoChanged, "Scanner Probe",
            "{\"name\":\"Scanner Probe\",\"offsetHz\":0,\"bandwidthHz\":12500,\"minBw\":12500,\"maxBw\":12500,\"snapInterval\":0,\"reference\":1,\"bandwidthLocked\":false,\"selected\":false}"));
        rig.Ui.RunAll();

        CollectionAssert.AreEqual((string[])["Radio"], rig.Main.Receivers.Items.Select(i => i.Name).ToArray());
        Assert.AreEqual("Radio 2", rig.Main.Receivers.NextName());
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void VfoBeforeTheModuleListStillShows()
    {
        // The real engine: the new VFO's VFO_CHANGED can be handled before the resync after MODULES_CHANGED has read the
        // module list (it reads the owners first), so the VFO isn't a radio instance yet when it arrives.
        using MainRig rig = Rig(TestContext);
        var resync = new TaskCompletionSource();
        rig.Engine.ListOwnersGate = resync.Task;
        Assert.IsTrue(rig.Complete(rig.Main.Receivers.AddAsync()));
        rig.Ui.RunAll();
        Assert.HasCount(1, rig.Main.Receivers.Items, "not known as a radio instance yet");

        rig.Engine.ListOwnersGate = null;
        resync.SetResult();
        Pump(rig, () => rig.Main.Receivers.Items.Count == 2, "Radio 2 once the module list has it");
    }

    [TestMethod]
    [DataRow("Radio", 0)]
    [DataRow("Radio 2", 1)]
    [DataRow("Radio 4", 3)]
    [DataRow("Radio 5", 0)]
    [DataRow("Radio x", 0)]
    public void ColourKeptByName(string name, int expected) => Assert.AreEqual(expected, ReceiversViewModel.ColorOf(name));
}
