// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Devices;
using ZeeSDR.Shell.Tests.Fakes;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class DriverClassifierTests
{
    private static RtlDongle Single(params UsbDeviceRecord[] records)
    {
        IReadOnlyList<RtlDongle> found = DriverClassifier.Classify(records);
        Assert.HasCount(1, found, string.Join(", ", found));
        return found[0];
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void WinUsbIsReady()
    {
        RtlDongle d = Single(FakeUsbProbe.Dongle("WinUSB"));
        Assert.AreEqual(DongleDriver.WinUsb, d.Driver);
        Assert.AreEqual(FakeUsbProbe.Interface0, d.InstanceId);
        Assert.AreEqual("Generic RTL2832U OEM", d.Name);
        Assert.AreEqual(DongleDriver.WinUsb, Single(FakeUsbProbe.Dongle("winusb")).Driver, "service names are case-insensitive");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NoServiceIsNoDriver()
    {
        Assert.AreEqual(DongleDriver.NoDriver, Single(FakeUsbProbe.Dongle(null)).Driver);
        Assert.AreEqual(DongleDriver.NoDriver, Single(FakeUsbProbe.Dongle("")).Driver);
        Assert.AreEqual(DongleDriver.NoDriver, Single(FakeUsbProbe.Dongle("WinUSB", problem: 28)).Driver, "problem code 28: drivers not installed");
        Assert.AreEqual(DongleDriver.NoDriver, Single(FakeUsbProbe.Dongle("WinUSB", problem: 1)).Driver);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void BdaDriverIsOtherDriver()
    {
        RtlDongle d = Single(FakeUsbProbe.Dongle("RTL2832UBDA"));
        Assert.AreEqual(DongleDriver.OtherDriver, d.Driver);
        Assert.AreEqual("RTL2832UBDA", d.Service);
    }

    /// <summary>A dongle Zadig already put on libusbK or libusb0 works with librtlsdr: ready, never "needs a driver".</summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ZadigLibUsbDriversAreReady()
    {
        foreach (string service in new[] { "libusbK", "LIBUSBK", "libusb0" })
        {
            RtlDongle d = Single(FakeUsbProbe.Dongle(service));
            Assert.AreEqual(DongleDriver.LibUsb, d.Driver, service);
            Assert.IsTrue(d.Driver.IsReady(), service);
        }

        Assert.IsTrue(DongleDriver.WinUsb.IsReady());
        Assert.IsFalse(DongleDriver.OtherDriver.IsReady());
        Assert.IsFalse(DongleDriver.NoDriver.IsReady());
        Assert.AreEqual(DongleDriver.OtherDriver, Single(FakeUsbProbe.Dongle("libusb")).Driver, "only the exact service names");
        Assert.AreEqual(DongleDriver.NoDriver, Single(FakeUsbProbe.Dongle("libusbK", problem: 28)).Driver);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NameFallsBackToVidPid() =>
        Assert.AreEqual("RTL-SDR (0BDA:2838)", Single(FakeUsbProbe.Dongle("WinUSB", name: null)).Name);

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CompositeParentAndInterface1Ignored()
    {
        var mi01 = new UsbDeviceRecord(@"USB\VID_0BDA&PID_2838&MI_01\6&1A2B3C4D&0&0001",
            [@"USB\VID_0BDA&PID_2838&REV_0100&MI_01", @"USB\VID_0BDA&PID_2838&MI_01"], [@"USB\Class_FF"], "WinUSB", 0, "IR");
        var bareParent = new UsbDeviceRecord(@"USB\VID_0BDA&PID_2838\00000001", [@"USB\VID_0BDA&PID_2838"], [], "", 0, null);

        IReadOnlyList<RtlDongle> found = DriverClassifier.Classify(
            [FakeUsbProbe.Parent(), FakeUsbProbe.Parent(service: null), bareParent, mi01, FakeUsbProbe.Dongle(null)]);

        Assert.HasCount(1, found, "only interface 0 is kept");
        Assert.AreEqual(FakeUsbProbe.Interface0, found[0].InstanceId);
        Assert.IsEmpty(DriverClassifier.Classify([FakeUsbProbe.Parent(), bareParent, mi01]), "the parent is never returned");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void UnknownVidPidIgnored()
    {
        var logitech = new UsbDeviceRecord(@"USB\VID_046D&PID_C52B&MI_00\7&1234&0&0000",
            [@"USB\VID_046D&PID_C52B&REV_1211&MI_00", @"USB\VID_046D&PID_C52B&MI_00"], [@"USB\Class_03"], "HidUsb", 0, "Receiver");
        Assert.IsEmpty(DriverClassifier.Classify([logitech]));
        Assert.IsTrue(RtlUsbIds.IsRtl(0x0bda, 0x2838));
        Assert.IsFalse(RtlUsbIds.IsRtl(0x046d, 0xc52b));
        Assert.HasCount(42, RtlUsbIds.All);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SharedCaseTable()
    {
        string path = Path.Combine(AppContext.BaseDirectory, "Fixtures", "id_cases.txt");
        int accepts = 0, rejects = 0;
        var failures = new List<string>();
        foreach (string raw in File.ReadLines(path))
        {
            string line = raw.Trim();
            if (line.Length == 0 || line.StartsWith('#'))
            {
                continue;
            }

            string[] f = line.Split('|');
            Assert.HasCount(5, f, $"five fields: {line}");
            string expected = f[0].Trim();
            Assert.IsTrue(expected is "accept" or "reject", line);
            string[] hw = List(f[2]);
            string[] compat = List(f[3]);
            string service = f[4].Trim();
            bool accepted = DriverClassifier.Accepts(f[1].Trim(), hw, compat, service);
            if (accepted != (expected == "accept"))
            {
                failures.Add($"{expected} but {(accepted ? "accepted" : "rejected")}: {line}");
            }

            // Classify keeps exactly the accepted records.
            int kept = DriverClassifier.Classify([new UsbDeviceRecord(f[1].Trim(), hw, compat, service.Length == 0 ? null : service, 0, null)]).Count;
            if (kept != (accepted ? 1 : 0))
            {
                failures.Add($"Classify disagrees with Accepts: {line}");
            }

            _ = expected == "accept" ? accepts++ : rejects++;
        }

        // As the helper's HelperIds.SharedCaseTable: enough of each kind that the table means something.
        Assert.IsGreaterThanOrEqualTo(5, accepts, "accept cases");
        Assert.IsGreaterThanOrEqualTo(10, rejects, "reject cases");
        Assert.IsEmpty(failures, string.Join("\n", failures));

        static string[] List(string field) =>
            field.Split(';', StringSplitOptions.TrimEntries | StringSplitOptions.RemoveEmptyEntries);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void IsSafeTable()
    {
        // The same cases as the helper's HelperIds.InstanceIdSyntax.
        string[] safe =
        [
            @"USB\VID_0BDA&PID_2838&MI_00\6&1A2B3C4D&0&0000",
            @"usb\vid_0bda&pid_2838&mi_00\6&1a2b3c4d&0&0000",
            @"USB\VID_0BDA&PID_2838&MI_00\FAKE",
            @"USB\VID_0BDA&PID_2838&MI_00\a-b_c.d#{e}",
            @"USB\VID_0BDA&PID_2838&MI_00\" + new string('A', 160),
        ];
        string?[] unsafeIds =
        [
            null,
            "x",
            "",
            "\"" + @"USB\VID_0BDA&PID_2838&MI_00\6&1A2B3C4D&0&0000" + "\"",
            @"USB\VID_0BDA&PID_2838&MI_00\6&1A2B 3C4D",
            @"USB\VID_0BDA&PID_2838&MI_00\..\x",
            @"USB\VID_0BDA&PID_2838&MI_00\a..b",
            @"USB\VID_0BDA&PID_2838&MI_00\" + new string('A', 161),
            @"USB\VID_0BDA&PID_2838&MI_00\" + new string('A', 372),
            @"USB\VID_0BDA&PID_2838\6&1A2B3C4D&0&0000", // the composite parent: no &MI_00
            @"USB\VID_0BDA&PID_2838\00000001",
            @"USB\VID_0BDA&PID_2838&MI_00",
            @"USB\VID_0BDA&PID_2838&MI_00\",
            @"USB\VID_0BDA&PID_2838&MI_00\a\b",
            @"USB\VID_0BDA&PID_2838&MI_00\a/b",
            @"USB\VID_0BDA&PID_2838&MI_00\a" + "é",
            @"USB\VID_0BDA&PID_2838&MI_00\a" + "K", // the Kelvin sign: ASCII-only folding
            @"USB\VID_0BDA&PID_2838&MI_00\6&1" + "\n",
            @"HID\VID_0BDA&PID_2838&MI_00\6&1",
            @"USB\VID_0BDG&PID_2838&MI_00\6&1",
            @"USB\VID_0BDA&PID_2838&MI_00\6&1" + "\0x",
        ];

        foreach (string id in safe)
        {
            Assert.IsTrue(DriverInstanceId.IsSafe(id), id);
        }

        foreach (string? id in unsafeIds)
        {
            Assert.IsFalse(DriverInstanceId.IsSafe(id), id ?? "(null)");
        }
    }
}
