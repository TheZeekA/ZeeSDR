// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.RegularExpressions;
using ZeeSDR.Native.Devices;
using ZeeSDR.Native.Interop;
using ZeeSDR.Shell.Devices;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Native.Tests;

[TestClass]
public class UsbProbeTests
{
    public TestContext TestContext { get; set; } = null!;

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void EnumeratesWithoutThrowing()
    {
        // Read-only SetupAPI enumeration of the runner's USB devices. On a VM with none it only proves nothing throws.
        var probe = new UsbProbe();
        IReadOnlyList<UsbDeviceRecord> records = Bounded.RunAsync(() => probe.EnumerateAsync(TestContext.CancellationToken), Bounded.Io,
            "USB probe", TestContext.CancellationToken).GetAwaiter().GetResult();

        TestContext.WriteLine($"USB device nodes: {records.Count}; RTL-SDR interface-0 instances: {DriverClassifier.Classify(records).Count}");
        foreach (UsbDeviceRecord r in records)
        {
            Assert.IsFalse(string.IsNullOrEmpty(r.InstanceId), "every record has an instance id");
            Assert.IsNotNull(r.HardwareIds);
            Assert.IsNotNull(r.CompatibleIds);
        }
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void HonoursCancellation()
    {
        using var cts = new CancellationTokenSource();
        cts.Cancel();
        Task<IReadOnlyList<UsbDeviceRecord>> t = new UsbProbe().EnumerateAsync(cts.Token);
        Bounded.Wait(() => t.IsCompleted, Bounded.Io, "cancelled probe", TestContext.CancellationToken);
        Assert.IsTrue(t.IsCanceled);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ParsesMultiSz()
    {
        Assert.AreEqual("a|b", Join(SetupApi.ParseMultiSz("a\0b\0\0")));
        Assert.AreEqual("a|bc", Join(SetupApi.ParseMultiSz("a\0bc\0\0")));
        Assert.IsEmpty(SetupApi.ParseMultiSz("\0"));
        Assert.IsEmpty(SetupApi.ParseMultiSz(ReadOnlySpan<char>.Empty));
        Assert.AreEqual("xy", Join(SetupApi.ParseMultiSz("xy")), "an unterminated buffer gives what was read");
        Assert.AreEqual("a", Join(SetupApi.ParseMultiSz("a\0\0b\0")), "an empty string ends the list");

        static string Join(IReadOnlyList<string> parts) => string.Join("|", parts);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RtlUsbIdsMatchHelperHeader()
    {
        string header = Path.Combine(TestPaths.RepoRoot, "tools", "zeesdr-driver-helper", "src", "rtl_ids.h");
        var pairs = new HashSet<(ushort, ushort)>();
        foreach (Match m in Regex.Matches(File.ReadAllText(header), @"\{\s*0x([0-9a-fA-F]{4})\s*,\s*0x([0-9a-fA-F]{4})\s*\}"))
        {
            pairs.Add((Convert.ToUInt16(m.Groups[1].Value, 16), Convert.ToUInt16(m.Groups[2].Value, 16)));
        }

        Assert.HasCount(42, pairs, "rtl_ids.h pairs");
        Assert.IsTrue(pairs.SetEquals(RtlUsbIds.All), "RtlUsbIds.All must equal rtl_ids.h");
        Assert.HasCount(42, RtlUsbIds.All, "no duplicates in RtlUsbIds.All");
    }
}
