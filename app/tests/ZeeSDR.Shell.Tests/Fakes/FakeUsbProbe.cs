// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Devices;

namespace ZeeSDR.Shell.Tests.Fakes;

/// <summary>
/// A USB probe for tests: returns <see cref="Devices"/> at once, or, with <see cref="Hang"/>, a task that completes only
/// when its token is cancelled (a probe that never answers).
/// </summary>
internal sealed class FakeUsbProbe : IUsbProbe
{
    public List<UsbDeviceRecord> Devices { get; } = [];

    public bool Hang { get; set; }

    public int Calls { get; private set; }

    /// <summary>The managed thread id of each call, in order.</summary>
    public List<int> CallThreads { get; } = [];

    public Task<IReadOnlyList<UsbDeviceRecord>> EnumerateAsync(CancellationToken ct)
    {
        Calls++;
        lock (CallThreads)
        {
            CallThreads.Add(Environment.CurrentManagedThreadId);
        }

        if (Hang)
        {
            var never = new TaskCompletionSource<IReadOnlyList<UsbDeviceRecord>>();
            return never.Task;
        }

        return Task.FromResult<IReadOnlyList<UsbDeviceRecord>>([.. Devices]);
    }

    public const string Interface0 = @"USB\VID_0BDA&PID_2838&MI_00\6&1A2B3C4D&0&0000";

    /// <summary>An RTL-SDR interface 0 with <paramref name="service"/> (null: no driver).</summary>
    public static UsbDeviceRecord Dongle(string? service, int problem = 0, string? name = "Generic RTL2832U OEM") =>
        new(Interface0, [@"USB\VID_0BDA&PID_2838&REV_0100&MI_00", @"USB\VID_0BDA&PID_2838&MI_00"], [@"USB\Class_FF"], service, problem, name);

    /// <summary>The composite parent of the same stick.</summary>
    public static UsbDeviceRecord Parent(string? service = "usbccgp") =>
        new(@"USB\VID_0BDA&PID_2838\00000001", [@"USB\VID_0BDA&PID_2838&REV_0100", @"USB\VID_0BDA&PID_2838"], [@"USB\COMPOSITE"], service, 0, "USB Composite Device");
}
