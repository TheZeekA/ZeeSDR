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

    /// <summary>Closing mid-sweep and opening it again at once: the new dialog opens once the radio is back, and works (I5).</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void FindStationsReopensRightAfterClose()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        StartSweep(s);
        CloseDialog(s);
        OpenDialog(s);
        AutomationElement go = s.FindAnywhere(AutomationIds.FindStationsStart, FindTimeout);
        s.WaitUntil(() => go.IsEnabled, ReactTimeout, "Start to be ready in the new dialog");
        CloseDialog(s);
        Assert.IsFalse(LogText(s).Contains("could not be put back", StringComparison.Ordinal), "every setting went back");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    /// <summary>Closing the app mid-sweep puts the scanner and the radio back before the engine saves its settings (I5).</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void AppCloseMidSweepRestores()
    {
        UiSession.RequireDesktop();
        string root;
        using (UiSession s = UiSession.Start("", TestContext.CancellationToken))
        {
            root = s.ConfigRoot;
            StartSweep(s);
            Assert.AreEqual(0, s.Close(), "exit code after closing mid-sweep");
        }

        string engineDir = Path.Combine(root, "engine");
        string saved = Directory.Exists(engineDir)
            ? string.Join("\n", Directory.GetFiles(engineDir, "*", SearchOption.AllDirectories).Select(File.ReadAllText))
            : "";
        Assert.IsFalse(System.Text.RegularExpressions.Regex.IsMatch(saved, "\"lingerMs\"\\s*:\\s*7000"), "the scanner's linger is back: " + saved);
        Assert.IsFalse(saved.Contains("87500000", StringComparison.Ordinal), "the scanner's range is back: " + saved);
    }

    private static void StartSweep(UiSession s)
    {
        UiSettingsTests.WaitReady(s);
        s.Find(AutomationIds.StartButton, FindTimeout).Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => s.Find(AutomationIds.StartButton, FindTimeout).Name == "Stop", ReactTimeout, "the radio to run");
        OpenDialog(s);
        AutomationElement go = s.FindAnywhere(AutomationIds.FindStationsStart, FindTimeout);
        go.Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => !go.IsEnabled, ReactTimeout, "Start to be disabled while it runs");
        s.FindAnywhere(AutomationIds.FindStationsStop, FindTimeout);
    }

    private static void OpenDialog(UiSession s)
    {
        s.Find(AutomationIds.BookmarkMore, FindTimeout).Patterns.Invoke.Pattern.Invoke();
        s.FindAnywhere(AutomationIds.BookmarkFindStations, FindTimeout).Patterns.Invoke.Pattern.Invoke();
        s.FindAnywhere(AutomationIds.FindStationsDialog, FindTimeout);
    }

    private static void CloseDialog(UiSession s)
    {
        AutomationElement dialog = s.FindAnywhere(AutomationIds.FindStationsDialog, FindTimeout);
        AutomationElement close = dialog.FindFirstDescendant(cf => cf.ByName("Close").And(cf.ByControlType(ControlType.Button)))
            ?? throw new AssertFailedException("the dialog has no Close button");
        close.Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.FindStationsDialog) is null, ReactTimeout, "the dialog to close");
    }

    private static string LogText(UiSession s)
    {
        string dir = Path.Combine(s.ConfigRoot, "logs");
        return !Directory.Exists(dir) ? "" : string.Join("\n", Directory.GetFiles(dir).Select(f =>
        {
            using var fs = new FileStream(f, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            using var r = new StreamReader(fs);
            return r.ReadToEnd();
        }));
    }
}