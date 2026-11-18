// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using System.Text;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.App.Tests;

/// <summary>
/// Runs <c>ZeeSDR.exe --self-test</c>: the in-process scenario runner (P18). It needs no interactive desktop, so it is
/// the UI gate on CI.
/// </summary>
[TestClass]
public sealed class SelfTestTests
{
    /// <summary>Above the longest self-test deadline used here (160 s), below the 180 s test timeout.</summary>
    private static readonly TimeSpan RunTimeout = TimeSpan.FromSeconds(170);

    public TestContext TestContext { get; set; } = null!;

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void PassesWithFileSource()
    {
        // The deadline covers the sum of the step bounds (158 s), so a slow step fails with its own message.
        (int code, string[] lines, string diag) = Run("--self-test 160");

        Assert.AreEqual(0, code, diag);
        Assert.AreEqual("self-test: PASS", lines[^1], diag);
        foreach (string step in new[]
        {
            "startup", "waterfall-attached", "sources", "start", "tune", "tier", "waterfall-frames", "waterfall-resize",
            "waterfall-minimise", "waterfall-snapshot", "settings-render", "settings-controls", "settings-reorder", "frequency-box", "shutdown",
        })
        {
            CollectionAssert.Contains(lines, "PASS " + step, diag);
        }
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void EngineFailureShowsErrorPage()
    {
        (int code, string[] lines, string diag) = Run("--simulate-engine-failure --self-test 30");

        Assert.AreEqual(0, code, diag);
        CollectionAssert.Contains(lines, "PASS startup-error-page", diag);
        Assert.AreEqual("self-test: PASS", lines[^1], diag);
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void BadArgumentsShowErrorPage()
    {
        (int code, string[] lines, string diag) = Run("--frobnicate --self-test 30");

        Assert.AreEqual(0, code, diag);
        CollectionAssert.Contains(lines, "PASS startup-error-page", diag);
        Assert.AreEqual("self-test: PASS", lines[^1], diag);
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void DeadlineCoversAHungStartup()
    {
        var sw = Stopwatch.StartNew();
        (int code, string[] lines, string diag) = Run("--test-startup-delay 100000 --self-test 5");

        Assert.AreEqual(2, code, diag);
        Assert.IsTrue(lines.Any(l => l.StartsWith("FAIL startup:", StringComparison.Ordinal)), diag);
        Assert.AreEqual("self-test: FAIL", lines[^1], diag);
        Assert.IsLessThan(60, sw.Elapsed.TotalSeconds, "the deadline ends the run, not the startup");
    }

    /// <summary>Runs the self-test and returns the exit code, the out file's lines and a diagnostic text (out file and log).</summary>
    private (int Code, string[] Lines, string Diagnostics) Run(string args)
    {
        CancellationToken ct = TestContext.CancellationToken;
        string root = TestPaths.NewTempDir("selftest");
        string outFile = Path.Combine(root, "self-test-out.txt");
        var psi = new ProcessStartInfo(TestPaths.AppExe)
        {
            UseShellExecute = false,
            WorkingDirectory = Path.GetDirectoryName(TestPaths.AppExe)!,
            Arguments = $"--config-root \"{root}\" --adapter warp --mute --iq-file \"{UiSession.WavPath}\" {args} --self-test-out \"{outFile}\"",
        };

        Process? p = null;
        try
        {
            p = Process.Start(psi);
            Assert.IsNotNull(p, "Process.Start returned null");
            Process proc = p;
            Bounded.Wait(() => proc.HasExited, RunTimeout, "the self-test to finish", ct);
            string[] lines = File.Exists(outFile) ? File.ReadAllLines(outFile) : [];
            string diag = Diagnostics(root, outFile);
            Assert.IsNotEmpty(lines, "no self-test output\n" + diag);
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

    private static string Diagnostics(string root, string outFile)
    {
        var sb = new StringBuilder();
        sb.AppendLine("--- self-test output ---");
        sb.AppendLine(File.Exists(outFile) ? File.ReadAllText(outFile) : "(none)");
        string logs = Path.Combine(root, "logs");
        if (Directory.Exists(logs))
        {
            foreach (string log in Directory.GetFiles(logs, "*.log"))
            {
                sb.AppendLine("--- " + Path.GetFileName(log) + " ---");
                string text = File.ReadAllText(log);
                sb.AppendLine(text.Length > 8000 ? text[^8000..] : text);
            }
        }

        return sb.ToString();
    }
}
