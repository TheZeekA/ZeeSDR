// SPDX-License-Identifier: GPL-3.0-or-later
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Input;
using FlaUI.Core.WindowsAPI;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.App.Tests;

/// <summary>The recorder in the real window (Phase 3a Task 12): Record, the status bar indicator and the Recordings list.</summary>
[TestClass]
public sealed class UiRecorderTests
{
    private static readonly TimeSpan FindTimeout = UiPaletteTests.FindTimeout;
    private static readonly TimeSpan ReactTimeout = UiPaletteTests.ReactTimeout;
    private const string StoppedSourceText = "Press Start first: there's nothing to record while the radio is stopped.";

    public TestContext TestContext { get; set; } = null!;

    /// <summary>Before Start, Record is disabled and its tooltip (its help text) says why, from the help pack.</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void RecordButtonDisabledUntilStart()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        (bool Enabled, string Help) state = default;
        s.WaitUntil(() => (state = RecordState(s)) is { Enabled: false, Help: StoppedSourceText }, ReactTimeout,
            $"Record disabled with the stopped-source sentence ({state})");

        s.Find(AutomationIds.StartButton, FindTimeout).Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => (state = RecordState(s)).Enabled, ReactTimeout, "Record enabled once the radio runs");
        StringAssert.Contains(state.Help, "Ctrl+R");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    /// <summary>Record 3 s of the File source into a folder typed in Advanced, stop: the indicator showed, the list has the file.</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void RecordsAndListsFile()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        string dir = Path.Combine(s.ConfigRoot, "rec");
        UiToolbar.SetTier(s, "Advanced");
        AutomationElement row = s.Find(AutomationIds.Setting("Recorder", "folder"), FindTimeout);
        AutomationElement box = row.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.SettingControl))
            ?? throw new AssertFailedException("the folder row has no box");
        s.Window.Focus();
        box.Focus();
        box.Patterns.Value.Pattern.SetValue(dir);
        Keyboard.Type(VirtualKeyShort.ENTER);
        s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.RecordingsList) is not null, FindTimeout, "the Recordings list");

        s.Find(AutomationIds.StartButton, FindTimeout).Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => RecordState(s).Enabled, ReactTimeout, "Record enabled once the radio runs");
        PressRecord(s);
        AutomationElement indicator = s.Find(AutomationIds.StatusRecording, FindTimeout);
        s.WaitUntil(() => indicator.Name.Contains("Recording", StringComparison.Ordinal), ReactTimeout, "the status bar to show the recording");
        Thread.Sleep(3000); // a 3 s recording
        indicator.Patterns.Invoke.Pattern.Invoke(); // the indicator stops it
        s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.StatusRecording) is null, ReactTimeout, "the indicator to go");

        AutomationElement list = s.FindAnywhere(AutomationIds.RecordingsList, FindTimeout);
        s.WaitUntil(() => list.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.RecordingPlay)) is not null, ReactTimeout, "a row in the Recordings list");
        Assert.IsNotEmpty(Directory.GetFiles(dir, "audio_*.wav"), "the file is in the typed folder");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    /// <summary>At 800 DIP Record is in the "More" menu (and works from there once the radio runs).</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void ToolbarNarrowKeepsRecordInMoreMenu()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        s.NarrowTo(800);
        s.WaitUntil(() => s.TryFindRaw(AutomationIds.RecordButton) is null, ReactTimeout, "Record to leave the toolbar");
        AutomationElement item = UiToolbar.OpenMenuItem(s, AutomationIds.OverflowRecord);
        Assert.IsFalse(item.IsEnabled, "disabled while the radio is stopped");
        Keyboard.Type(VirtualKeyShort.ESCAPE);
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    /// <summary>Record's enabled state and help text: the toolbar button, or the "More" menu item in a compact toolbar.</summary>
    private static (bool Enabled, string Help) RecordState(UiSession s)
    {
        if (s.TryFindRaw(AutomationIds.RecordButton) is { } b)
        {
            return (b.IsEnabled, b.HelpText ?? "");
        }

        AutomationElement item = UiToolbar.OpenMenuItem(s, AutomationIds.OverflowRecord);
        (bool, string) r = (item.IsEnabled, item.HelpText ?? "");
        Keyboard.Type(VirtualKeyShort.ESCAPE);
        return r;
    }

    private static void PressRecord(UiSession s)
    {
        AutomationElement e = s.TryFindRaw(AutomationIds.RecordButton) ?? UiToolbar.OpenMenuItem(s, AutomationIds.OverflowRecord);
        e.Patterns.Invoke.Pattern.Invoke();
    }
}