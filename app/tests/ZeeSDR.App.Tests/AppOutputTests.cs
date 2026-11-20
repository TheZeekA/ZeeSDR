// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.App.Tests;

/// <summary>Checks the built app folder (payload) and that the exe launches and shows its window.</summary>
[TestClass]
public sealed class AppOutputTests
{
    private static readonly string[] RequiredFiles =
    [
        "ZeeSDR.exe",
        "zeesdr_core.dll",
        "zeesdr_render.dll",
        "zeesdr-driver-helper.exe",
        @"modules\radio.dll",
        @"modules\file_source.dll",
        @"modules\rtl_sdr_source.dll",
        @"modules\audio_sink.dll",
        @"bandplans\general.json",
        @"presets\fm-broadcast.json",
        @"stationlists\marine-vhf.json", // Phase 3a P4: starter lists and ZeeSDR's own band plan
        @"stationlists\uhf-cb-nz-au.json",
        @"stationlists\aviation-emergency.json",
        @"bandplans\new-zealand.json",
    ];

    public TestContext TestContext { get; set; } = null!;

    private static string AppDir => Path.GetDirectoryName(TestPaths.AppExe)!;

    [TestMethod]
    [Timeout(30000, CooperativeCancellation = true)]
    public void ExeAndNativeBinariesPresent()
    {
        string[] missing = [.. RequiredFiles.Where(f => !File.Exists(Path.Combine(AppDir, f)))];
        Assert.IsEmpty(missing, $"missing from {AppDir}: {string.Join(", ", missing)}");
    }

    [TestMethod]
    [Timeout(30000, CooperativeCancellation = true)]
    public void NoAiPayload()
    {
        Assert.IsTrue(File.Exists(TestPaths.AppExe), $"app not built: {TestPaths.AppExe}");
        var files = new DirectoryInfo(AppDir).GetFiles("*", SearchOption.AllDirectories);
        string[] ai =
        [
            .. files.Where(f =>
                    f.Name.StartsWith("DirectML", StringComparison.OrdinalIgnoreCase)
                    || f.Name.StartsWith("onnxruntime", StringComparison.OrdinalIgnoreCase)
                    || f.Name.StartsWith("Microsoft.Windows.AI", StringComparison.OrdinalIgnoreCase))
                .Select(f => Path.GetRelativePath(AppDir, f.FullName)),
        ];
        double mb = files.Sum(f => f.Length) / (1024.0 * 1024.0);
        TestContext.WriteLine($"app folder: {files.Length} files, {mb:0.0} MB ({AppDir})");
        Assert.IsEmpty(ai, $"AI/ML payload present: {string.Join(", ", ai)}");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void CloseDuringStartupExitsCleanly()
    {
        CancellationToken ct = TestContext.CancellationToken;
        string configRoot = TestPaths.NewTempDir("close-early");
        var psi = new ProcessStartInfo(TestPaths.AppExe)
        {
            UseShellExecute = false,
            Environment = { [TestPaths.NoAudioVariable] = "1", [TestPaths.NoRtlSdrVariable] = "1" },
            WorkingDirectory = AppDir,
            Arguments = $"--config-root \"{configRoot}\" --adapter warp --mute",
        };

        Process? p = null;
        try
        {
            p = Process.Start(psi);
            Assert.IsNotNull(p, "Process.Start returned null");
            Process proc = p;
            Bounded.Wait(() =>
            {
                proc.Refresh();
                return proc.HasExited || proc.MainWindowHandle != IntPtr.Zero;
            }, TimeSpan.FromSeconds(60), "ZeeSDR main window to appear", ct);
            Assert.IsFalse(proc.HasExited, "ZeeSDR exited early");

            // Closed as soon as the window shows: the engine is still starting (its init takes far longer than this).
            Assert.IsTrue(proc.CloseMainWindow(), "CloseMainWindow failed");
            Bounded.Wait(() => proc.HasExited, TimeSpan.FromSeconds(60), "ZeeSDR to exit after an early close", ct);

            string log = string.Join("\n", Directory.GetFiles(Path.Combine(configRoot, "logs"), "*.log").Select(File.ReadAllText));
            Assert.AreEqual(0, proc.ExitCode, log);
            StringAssert.Contains(log, "shutdown complete", "the shutdown ran to the end");
            Assert.DoesNotContain("window startup failed", log, "the window was not touched after it closed");
            Assert.DoesNotContain("[ERROR]", log, log);
        }
        finally
        {
            if (p is not null)
            {
                UiSession.Kill(p, ct);
                p.Dispose();
            }
        }
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void LaunchesAndShowsWindow()
    {
        CancellationToken ct = TestContext.CancellationToken;
        string configRoot = TestPaths.NewTempDir("launch");
        var psi = new ProcessStartInfo(TestPaths.AppExe)
        {
            UseShellExecute = false,
            Environment = { [TestPaths.NoAudioVariable] = "1", [TestPaths.NoRtlSdrVariable] = "1" },
            WorkingDirectory = AppDir,
        };
        psi.ArgumentList.Add("--config-root");
        psi.ArgumentList.Add(configRoot);
        psi.ArgumentList.Add("--adapter");
        psi.ArgumentList.Add("warp");
        psi.ArgumentList.Add("--mute");

        Process? p = null;
        try
        {
            p = Process.Start(psi);
            Assert.IsNotNull(p, "Process.Start returned null");
            Process proc = p;

            Bounded.Wait(() =>
            {
                proc.Refresh();
                return proc.HasExited || proc.MainWindowHandle != IntPtr.Zero;
            }, TimeSpan.FromSeconds(60), "ZeeSDR main window to appear", ct);
            Assert.IsFalse(proc.HasExited, $"ZeeSDR exited early with code {(proc.HasExited ? proc.ExitCode : 0)}");

            proc.Refresh();
            Assert.Contains("ZeeSDR", proc.MainWindowTitle, $"window title was '{proc.MainWindowTitle}'");

            Assert.IsTrue(proc.CloseMainWindow(), "CloseMainWindow failed");
            Bounded.Wait(() => proc.HasExited, TimeSpan.FromSeconds(30), "ZeeSDR to exit after closing its window", ct);
            Assert.AreEqual(0, proc.ExitCode, "exit code");
        }
        finally
        {
            if (p is not null)
            {
                try
                {
                    if (!p.HasExited)
                    {
                        p.Kill(entireProcessTree: true);
                        p.WaitForExit(10000);
                    }
                }
                catch (InvalidOperationException)
                {
                    // Already exited.
                }
                catch (System.ComponentModel.Win32Exception)
                {
                    // Could not be killed (for example, access denied while it is exiting).
                }
                catch (NotSupportedException)
                {
                }

                p.Dispose();
            }
        }
    }
}
