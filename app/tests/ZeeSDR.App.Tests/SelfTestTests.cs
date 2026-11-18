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
        // The deadline is far above a normal run (a few seconds locally), so a slow step fails with its own message.
        (int code, string[] lines, string diag) = Run($"--self-test 160 --self-test-import \"{CopyFixture()}\"");

        Assert.AreEqual(0, code, diag);
        Assert.AreEqual("self-test: PASS", lines[^1], diag);
        foreach (string step in new[]
        {
            "startup", "waterfall-attached", "sources", "start", "tune", "palette", "palette-search", "tier", "waterfall-frames",
            "waterfall-resize", "waterfall-minimise", "waterfall-snapshot", "settings-render", "settings-controls", "settings-reorder",
            "frequency-box", "bookmark", "import", "palette-persist", "shutdown",
        })
        {
            CollectionAssert.Contains(lines, "PASS " + step, diag);
        }
    }

    /// <summary>
    /// The palette an SDR++ import added (and selected) is still there after a restart: a second run with the same config
    /// root and no import lists it and has it selected (the renderer accepted the saved file at attach).
    /// </summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void ImportedPaletteSurvivesRestart()
    {
        string root = TestPaths.NewTempDir("selftest-restart");
        (int code, string[] lines, string diag) = Run($"--self-test 80 --self-test-import \"{CopyFixture()}\"", root, TimeSpan.FromSeconds(85));
        Assert.AreEqual(0, code, diag);
        CollectionAssert.Contains(lines, "PASS palette-persist", diag);

        (code, lines, diag) = Run("--self-test 80", root, TimeSpan.FromSeconds(85));
        Assert.AreEqual(0, code, $"second run exit 0x{code:X8}\n{diag}");
        Assert.AreEqual("self-test: PASS", lines[^1], diag);
        CollectionAssert.DoesNotContain(lines, "PASS import", "no import on the second run\n" + diag);
        CollectionAssert.Contains(lines, "INFO display palette=MyColors listed=yes", diag);
    }

    /// <summary>
    /// Regression (exit crash 0xC000027B): a restart on the same config root, which now has a saved section order (the
    /// first run's settings-reorder step saves one), exits with code 0 both times. The crash came from UI work still
    /// queued when the window closed (a frequency box's pending-edit timer) touching the torn-down window.
    /// </summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void RestartWithSavedSectionOrderExitsCleanly()
    {
        string root = TestPaths.NewTempDir("selftest-twice");
        (int code, string[] lines, string diag) = Run("--self-test 80", root, TimeSpan.FromSeconds(85));
        Assert.AreEqual(0, code, $"first run exit 0x{code:X8}\n{diag}");
        Assert.AreEqual("self-test: PASS", lines[^1], diag);
        string shell = File.ReadAllText(Path.Combine(root, "shell.json"));
        Assert.Contains("\"sectionOrder\"", shell, "the first run saves a section order\n" + shell);

        (code, lines, diag) = Run("--self-test 80", root, TimeSpan.FromSeconds(85));
        Assert.AreEqual(0, code, $"second run exit 0x{code:X8}\n{diag}");
        Assert.AreEqual("self-test: PASS", lines[^1], diag);
    }

    /// <summary>A fresh copy of the SDR++ test folder (<c>sdrpp-basic</c>) in a temporary directory with a non-ASCII name.</summary>
    internal static string CopyFixture()
    {
        string from = Path.Combine(TestPaths.RepoRoot, "app", "tests", "ZeeSDR.Shell.Tests", "Fixtures", "sdrpp-basic");
        string to = Path.Combine(TestPaths.NewTempDir("sdrpp"), "SDR++ Zoë");
        Directory.CreateDirectory(to);
        foreach (string dir in Directory.GetDirectories(from, "*", SearchOption.AllDirectories))
        {
            Directory.CreateDirectory(Path.Combine(to, Path.GetRelativePath(from, dir)));
        }

        foreach (string file in Directory.GetFiles(from, "*", SearchOption.AllDirectories))
        {
            File.Copy(file, Path.Combine(to, Path.GetRelativePath(from, file)));
        }

        return to;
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
    private (int Code, string[] Lines, string Diagnostics) Run(string args, string? configRoot = null, TimeSpan? timeout = null)
    {
        CancellationToken ct = TestContext.CancellationToken;
        string root = configRoot ?? TestPaths.NewTempDir("selftest");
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
            Bounded.Wait(() => proc.HasExited, timeout ?? RunTimeout, "the self-test to finish", ct);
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
