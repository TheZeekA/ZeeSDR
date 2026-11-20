// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Input;
using FlaUI.Core.WindowsAPI;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.App.Tests;

/// <summary>
/// Accessibility II (5a P8): the high-contrast renderer mapping, 200% text, the pseudo-locale layout and focus visuals.
/// The self-test steps carry the checks (they read the renderer and the window from inside); the system's own high
/// contrast and Text size are for the owner's manual batch.
/// </summary>
[TestClass]
public sealed class UiHighContrastTests
{
    public TestContext TestContext { get; set; } = null!;

    [TestMethod]
    [Timeout(120000, CooperativeCancellation = true)]
    public void SelfTestStepPasses()
    {
        // Also proves the focus visuals: the step fails unless Application.FocusVisualKind is HighVisibility.
        (int code, string[] lines, string diag) = RunSteps("--self-test-steps high-contrast --high-contrast-test");
        Assert.AreEqual(0, code, diag);
        CollectionAssert.Contains(lines, "PASS high-contrast", diag);
        Assert.AreEqual("self-test: PASS", lines[^1], diag);
    }

    [TestMethod]
    [Timeout(120000, CooperativeCancellation = true)]
    public void HighContrastStepFailsWithoutTheSwitch()
    {
        (int code, string[] lines, string diag) = RunSteps("--self-test-steps high-contrast");
        Assert.AreEqual(1, code, diag);
        Assert.IsTrue(lines.Any(l => l.StartsWith("FAIL high-contrast", StringComparison.Ordinal)), diag);
    }

    [TestMethod]
    [Timeout(150000, CooperativeCancellation = true)]
    public void TextScale200LayoutAuditPasses()
    {
        (int code, string[] lines, string diag) = RunSteps("--self-test-steps layout-audit --text-scale 2");
        Assert.AreEqual(0, code, diag);
        CollectionAssert.Contains(lines, "PASS layout-audit", diag);
    }

    [TestMethod]
    [Timeout(150000, CooperativeCancellation = true)]
    public void PseudoLayoutAuditPasses()
    {
        (int code, string[] lines, string diag) = RunSteps("--self-test-steps layout-audit --ui-language qps-ploc");
        Assert.AreEqual(0, code, diag);
        CollectionAssert.Contains(lines, "PASS layout-audit", diag);
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void FocusVisualShownOnTab()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        AutomationElement start = s.Find(AutomationIds.StartButton, TimeSpan.FromSeconds(30));
        s.Window.Focus();
        for (int i = 0; i < 12 && !start.Properties.HasKeyboardFocus.ValueOrDefault; i++)
        {
            Keyboard.Type(VirtualKeyShort.TAB);
            Thread.Sleep(150);
        }

        s.WaitUntil(() => start.Properties.HasKeyboardFocus.ValueOrDefault, TimeSpan.FromSeconds(10), "Tab to reach the Start button");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    private (int Code, string[] Lines, string Diagnostics) RunSteps(string args)
    {
        CancellationToken ct = TestContext.CancellationToken;
        string root = TestPaths.NewTempDir("hc");
        string outFile = Path.Combine(root, "self-test-out.txt");
        var psi = new ProcessStartInfo(TestPaths.AppExe)
        {
            UseShellExecute = false,
            Environment = { [TestPaths.NoAudioVariable] = "1", [TestPaths.NoRtlSdrVariable] = "1" },
            WorkingDirectory = Path.GetDirectoryName(TestPaths.AppExe)!,
            Arguments = $"--config-root \"{root}\" --adapter warp --mute --iq-file \"{UiSession.WavPath}\" --self-test 100 {args} --self-test-out \"{outFile}\"",
        };

        Process? p = null;
        try
        {
            p = Process.Start(psi);
            Assert.IsNotNull(p, "Process.Start returned null");
            Process proc = p;
            Bounded.Wait(() => proc.HasExited, TimeSpan.FromSeconds(105), "the self-test to finish", ct);
            string[] lines = File.Exists(outFile) ? File.ReadAllLines(outFile) : [];
            string diag = "--- self-test output ---\n" + string.Join('\n', lines);
            Assert.IsNotEmpty(lines, "no self-test output");
            return (proc.ExitCode, lines, diag);
        }
        finally
        {
            if (p is not null)
            {
                UiSession.Kill(p);
                p.Dispose();
            }
        }
    }
}
