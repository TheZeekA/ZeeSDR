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
