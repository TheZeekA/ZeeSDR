// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using FlaUI.Core.AutomationElements;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.App.Tests;

/// <summary>
/// Crash-safe logging (5a Task 12, P13, ruling I7): an unhandled exception's line is on disk before the process ends, its
/// session marker stays, and the next start says the last session ended unexpectedly; an unobserved task is logged and
/// the app keeps running.
/// </summary>
[TestClass]
public sealed class AppLoggingTests
{
    private static readonly TimeSpan CrashTimeout = TimeSpan.FromSeconds(90);

    public TestContext TestContext { get; set; } = null!;

    private static string LogText(string root)
    {
        string logs = Path.Combine(root, "logs");
        return Directory.Exists(logs)
            ? string.Join("\n", Directory.GetFiles(logs, "zeesdr-*.log").Select(f =>
            {
                using var fs = new FileStream(f, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
                using var r = new StreamReader(fs);
                return r.ReadToEnd();
            }))
            : "";
    }

    [TestMethod]
    [Timeout(240000, CooperativeCancellation = true)]
    public void UnhandledThreadPoolExceptionLogged()
    {
        UiSession.RequireDesktop();
        CancellationToken ct = TestContext.CancellationToken;
        string root = TestPaths.NewTempDir("crash");
        var psi = new ProcessStartInfo(TestPaths.AppExe)
        {
            UseShellExecute = false,
            Environment = { [TestPaths.NoAudioVariable] = "1", [TestPaths.NoRtlSdrVariable] = "1" },
            WorkingDirectory = Path.GetDirectoryName(TestPaths.AppExe)!,
            Arguments = $"--config-root \"{root}\" --adapter warp --mute --skip-onboarding --iq-file \"{UiSession.WavPath}\" --test-crash threadpool",
        };

        using (Process p = Process.Start(psi) ?? throw new AssertFailedException("Process.Start returned null"))
        {
            try
            {
                Bounded.Wait(() => p.HasExited, CrashTimeout, "the test crash to end the process", ct);
                Assert.AreNotEqual(0, p.ExitCode, "an unhandled exception ends the process with a failure code");
            }
            finally
            {
                UiSession.Kill(p);
            }
        }

        string log = LogText(root);
        StringAssert.Contains(log, "unhandled exception", log.Length > 4000 ? log[^4000..] : log);
        StringAssert.Contains(log, "ZeeSDR test crash (threadpool)");
        Assert.IsTrue(File.Exists(Path.Combine(root, "logs", "session.running")), "the marker stays after a crash");

        // The next start says so, once.
        using UiSession s = UiSession.Start("", ct, configRoot: root);
        UiSettingsTests.WaitReady(s);
        AutomationElement area = s.Find(AutomationIds.NotificationArea, UiPaletteTests.FindTimeout);
        s.WaitUntil(() => area.FindFirstDescendant(cf => cf.ByName("ZeeSDR closed unexpectedly last time")) is not null,
            UiPaletteTests.FindTimeout, "the unclean-exit notice");
        Assert.IsNotNull(area.FindFirstDescendant(cf => cf.ByName("Open log folder")), "with Open log folder");
        StringAssert.Contains(LogText(root), "ended unexpectedly");
        Assert.AreEqual(0, s.Close(), "exit code");
        Assert.IsFalse(File.Exists(Path.Combine(root, "logs", "session.running")), "a clean exit removes the marker");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void UnobservedTaskLoggedNotFatal()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("--test-crash task", TestContext.CancellationToken);
        UiSettingsTests.WaitReady(s);
        s.WaitUntil(() => LogText(s.ConfigRoot).Contains("unobserved task exception", StringComparison.Ordinal), TimeSpan.FromSeconds(30),
            "the unobserved task in the log");
        StringAssert.Contains(LogText(s.ConfigRoot), "ZeeSDR test crash (task)");
        Assert.IsFalse(s.Process.HasExited, "the app keeps running");
        Assert.AreEqual(0, s.Close(), "exit code");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void StartupLineNamesVersionAndWindows()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiSettingsTests.WaitReady(s);
        StringAssert.Matches(LogText(s.ConfigRoot), new System.Text.RegularExpressions.Regex(@"\[INFO\] ZeeSDR \S+ starting on Windows \d+ \w+"));
        Assert.AreEqual(0, s.Close(), "exit code");
    }
}
