// SPDX-License-Identifier: GPL-3.0-or-later
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Definitions;

namespace ZeeSDR.App.Tests;

/// <summary>The Find FM stations dialog in the real window (Phase 3a Task 14, dialog half), through UI Automation.</summary>
[TestClass]
public sealed class UiScannerTests
{
    private static readonly TimeSpan FindTimeout = UiPaletteTests.FindTimeout;
    private static readonly TimeSpan ReactTimeout = UiPaletteTests.ReactTimeout;

    public TestContext TestContext { get; set; } = null!;

    /// <summary>Bookmarks ⋯ → Find FM stations…: Start runs the sweep (the progress shows), Close cancels it, the app keeps going.</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void FindStationsDialogRunsAndCancels()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiSettingsTests.WaitReady(s);
        AutomationElement start = s.Find(AutomationIds.StartButton, FindTimeout);
        start.Patterns.Invoke.Pattern.Invoke(); // the sweep listens to the running radio
        s.WaitUntil(() => s.Find(AutomationIds.StartButton, FindTimeout).Name == "Stop", ReactTimeout, "the radio to run");

        s.Find(AutomationIds.BookmarkMore, FindTimeout).Patterns.Invoke.Pattern.Invoke();
        AutomationElement item = s.FindAnywhere(AutomationIds.BookmarkFindStations, FindTimeout);
        item.Patterns.Invoke.Pattern.Invoke();

        AutomationElement dialog = s.FindAnywhere(AutomationIds.FindStationsDialog, FindTimeout);
        AutomationElement go = s.FindAnywhere(AutomationIds.FindStationsStart, FindTimeout);
        go.Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => !go.IsEnabled, ReactTimeout, "Start to be disabled while it runs");
        s.FindAnywhere(AutomationIds.FindStationsProgress, FindTimeout);

        AutomationElement close = dialog.FindFirstDescendant(cf => cf.ByName("Close").And(cf.ByControlType(ControlType.Button)))
            ?? throw new AssertFailedException("the dialog has no Close button");
        close.Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.FindStationsDialog) is null, ReactTimeout, "the dialog to close");
        Assert.AreEqual("Stop", s.Find(AutomationIds.StartButton, FindTimeout).Name, "the radio keeps running");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }
}
