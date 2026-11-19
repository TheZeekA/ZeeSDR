// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Devices;

/// <summary>
/// Enumerates present USB devices (read-only, never elevated). The real one (<c>ZeeSDR.Native.Devices.UsbProbe</c>)
/// runs SetupAPI on the thread pool and honours <paramref name="ct"/> between devices.
/// </summary>
public interface IUsbProbe
{
    Task<IReadOnlyList<UsbDeviceRecord>> EnumerateAsync(CancellationToken ct);
}
