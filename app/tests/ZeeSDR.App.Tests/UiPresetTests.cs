// SPDX-License-Identifier: GPL-3.0-or-later
using FlaUI.Core.AutomationElements;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.App.Tests;

/// <summary>The "What are you listening to?" preset picker in the real window (Task 14).</summary>
[TestClass]
public sealed class UiPresetTests
{
    private static readonly TimeSpan FindTimeout = TimeSpan.FromSeconds(30);

    public TestContext TestContext { get; set; } = null!;

    /// <summary>
    /// Airband on the test recording (its centre is fixed at 100 MHz): the mode becomes AM, the status says the recording
    /// can't be tuned, and the picker still reads Airband (LastPreset is saved on AppliedNotTuned, R9).
    /// </summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void PickerAppliesAirband()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        AutomationElement mode = s.Find(AutomationIds.ModePicker, FindTimeout);

        UiToolbar.ChoosePreset(s, "Airband (AM)");

        s.WaitUntil(() => UiToolbar.Selected(mode) == "AM", Bounded.Io, $"the mode picker to show AM (shows '{UiToolbar.Selected(mode)}')");
        string status = "";
        s.WaitUntil(() => (status = s.Find(AutomationIds.StatusMessage, FindTimeout).Name ?? "").Contains("recording can't be tuned", StringComparison.Ordinal),
            Bounded.Io, $"the status message to say the recording can't be tuned (says '{status}')");
        string shown = "";
        s.WaitUntil(() => (shown = UiToolbar.PresetShown(s)) == "Airband (AM)", Bounded.Io, $"the picker to read Airband (AM) (reads '{shown}')");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    /// <summary>
    /// Owner bug (0.2.0-beta.2): Airport beacons did nothing visible (AM refused its 25 kHz and the preset stopped). Now the
    /// mode becomes AM, the status says what happened, and a notification offers the decoder with a button.
    /// </summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void AirportBeaconsSetsUpAndOffersTheDecoder()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        AutomationElement mode = s.Find(AutomationIds.ModePicker, FindTimeout);

        UiToolbar.ChoosePreset(s, "Airport beacons (VOR)");

        s.WaitUntil(() => UiToolbar.Selected(mode) == "AM", Bounded.Io, $"the mode picker to show AM (shows '{UiToolbar.Selected(mode)}')");
        string status = "";
        s.WaitUntil(() => (status = s.Find(AutomationIds.StatusMessage, FindTimeout).Name ?? "").StartsWith("Set up for Airport beacons", StringComparison.Ordinal),
            Bounded.Io, $"the status message (says '{status}')");
        Assert.IsFalse(status.Contains("couldn't set", StringComparison.Ordinal), status);
        AutomationElement area = s.Find(AutomationIds.NotificationArea, FindTimeout);
        AutomationElement? button = null;
        s.WaitUntil(() => (button = area.FindFirstDescendant(cf => cf.ByName("Turn on the airport beacon direction").And(cf.ByControlType(FlaUI.Core.Definitions.ControlType.Button)))) is not null,
            Bounded.Io, "the decoder offer's button");
        Assert.IsNotNull(area.FindFirstDescendant(cf => cf.ByName("Turn on the airport beacon direction?")), "the offer asks");
        button!.Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.DecoderMeter("VOR Receiver", "bearing")) is not null, Bounded.Io, "the compass");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    /// <summary>
    /// Owner bug (0.2.0-beta.5): "when I select a new preset from the dropdown it doesn't switch to it". Quick picks while
    /// the previous one is still applying are never dropped: the list keeps the latest, and the radio ends set up for it.
    /// </summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void QuickPicksEndOnTheLatest()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        AutomationElement mode = s.Find(AutomationIds.ModePicker, FindTimeout);
        foreach (string label in new[] { "Marine VHF", "Airband (AM)", "FM broadcast", "Shortwave broadcast", "Marine VHF" })
        {
            UiToolbar.ChoosePreset(s, label); // no wait between picks
        }

        string shown = "";
        s.WaitUntil(() => (shown = UiToolbar.PresetShown(s)) == "Marine VHF", Bounded.Io, $"the picker to end on Marine VHF (reads '{shown}')");
        s.WaitUntil(() => UiToolbar.Selected(mode) == "NFM", Bounded.Io, $"the radio set up for Marine VHF (mode '{UiToolbar.Selected(mode)}')");
        Thread.Sleep(1500); // nothing later takes it back
        Assert.AreEqual("Marine VHF", UiToolbar.PresetShown(s));
        Assert.AreEqual("NFM", UiToolbar.Selected(mode));

        UiToolbar.ChoosePreset(s, "Airband (AM)");
        s.WaitUntil(() => UiToolbar.Selected(mode) == "AM", Bounded.Io, "a later single pick still switches");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    /// <summary>R9: after a preset, a different mode picked by the user makes the picker read Custom.</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void CustomShownAfterModeChange()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);

        UiToolbar.ChoosePreset(s, "FM broadcast");
        string shown = "";
        s.WaitUntil(() => (shown = UiToolbar.PresetShown(s)) == "FM broadcast", Bounded.Io, $"the picker to read FM broadcast (reads '{shown}')");

        AutomationElement mode = s.Find(AutomationIds.ModePicker, FindTimeout);
        UiToolbar.ChooseInList(s, mode, "AM", "the mode picker");
        s.WaitUntil(() => UiToolbar.Selected(mode) == "AM", Bounded.Io, "the mode picker to show AM");
        s.WaitUntil(() => (shown = UiToolbar.PresetShown(s)) == "Custom", Bounded.Io, $"the picker to read Custom (reads '{shown}')");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }
}
