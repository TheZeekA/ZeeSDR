// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Devices;

/// <summary>
/// One present USB device node as SetupAPI reports it (plan P9): its instance id, hardware ids, compatible ids, the
/// service (driver) bound to it, the Device Manager problem code (0 when none) and its friendly name or description.
/// </summary>
public sealed record UsbDeviceRecord(string InstanceId, IReadOnlyList<string> HardwareIds, IReadOnlyList<string> CompatibleIds,
    string? Service, int ProblemCode, string? FriendlyName);

/// <summary>What drives an RTL-SDR interface-0 instance (plan P9).</summary>
public enum DongleDriver
{
    /// <summary>Microsoft's WinUSB: radio programs can open it.</summary>
    WinUsb,

    /// <summary>Another driver, for example the DVB-T (BDA) TV driver: radio programs can't open it.</summary>
    OtherDriver,

    /// <summary>No driver at all (no service, or problem code 28 or 1).</summary>
    NoDriver,

    /// <summary>
    /// Zadig's libusbK or libusb0 (libusb-win32) driver: librtlsdr's libusb-1.0 opens these too, so the dongle is
    /// ready and the app never offers to replace it.
    /// </summary>
    LibUsb,
}

/// <summary>Helpers for <see cref="DongleDriver"/>.</summary>
public static class DongleDriverExtensions
{
    /// <summary>True when radio programs (librtlsdr) can open a dongle on this driver: WinUSB, libusbK or libusb0.</summary>
    public static bool IsReady(this DongleDriver driver) => driver is DongleDriver.WinUsb or DongleDriver.LibUsb;
}

/// <summary>An RTL-SDR interface-0 instance found by <see cref="DriverClassifier"/>.</summary>
public sealed record RtlDongle(string InstanceId, string Name, DongleDriver Driver, string? Service);
