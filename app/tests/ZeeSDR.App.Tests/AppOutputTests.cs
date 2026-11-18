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
        @"modules\radio.dll",
        @"modules\file_source.dll",
        @"modules\rtl_sdr_source.dll",
        @"modules\audio_sink.dll",
        @"bandplans\general.json",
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
    public void LaunchesAndShowsWindow()
    {
        CancellationToken ct = TestContext.CancellationToken;
        string configRoot = TestPaths.NewTempDir("launch");
        var psi = new ProcessStartInfo(TestPaths.AppExe)
        {
            UseShellExecute = false,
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
