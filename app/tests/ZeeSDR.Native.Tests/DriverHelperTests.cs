// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using ZeeSDR.Native.Devices;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Native.Tests;

/// <summary>
/// Runs the real helper, always with <c>--dry-run</c>, unelevated and without the shell (no UAC). The dry run only
/// reads the device; it never installs anything (Global Constraints "Elevation").
/// </summary>
[TestClass]
public class DriverHelperTests
{
    public TestContext TestContext { get; set; } = null!;

    private static string HelperPath()
    {
        string appDir = Path.GetDirectoryName(TestPaths.AppExe)!;
        string fromApp = Path.Combine(appDir, ElevatedDriverInstaller.HelperFileName);
        return File.Exists(fromApp) ? fromApp : Path.Combine(AppContext.BaseDirectory, ElevatedDriverInstaller.HelperFileName);
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void DryRunUnknownDeviceExits5()
    {
        string helper = HelperPath();
        Assert.IsTrue(File.Exists(helper), $"helper not found: {helper}");
        var psi = new ProcessStartInfo(helper)
        {
            UseShellExecute = false, // never the shell: no runas, no UAC
            CreateNoWindow = true,
        };
        psi.ArgumentList.Add("--dry-run");
        psi.ArgumentList.Add("--install-winusb");
        psi.ArgumentList.Add(@"USB\VID_0BDA&PID_2838&MI_00\ZEESDR-TEST-NOT-PRESENT");

        using Process p = Process.Start(psi)!;
        bool exited = Bounded.Run(() => p.WaitForExit(30000), TimeSpan.FromSeconds(35), "helper --dry-run", TestContext.CancellationToken);
        if (!exited)
        {
            p.Kill();
            Assert.Fail("the dry run didn't exit within 30 s");
        }

        Assert.AreEqual(5, p.ExitCode, "device not present");
    }
}
