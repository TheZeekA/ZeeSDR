// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;

namespace ZeeSDR.Shell.Devices;

/// <summary>
/// Finds RTL-SDR interface-0 instances among present USB devices and says what drives each (plan P9, R1). The accept
/// rule mirrors the driver helper's <c>acceptDevice</c> exactly; both are pinned by the shared case table
/// <c>tools/zeesdr-driver-helper/tests/id_cases.txt</c>. The composite parent (bare <c>USB\VID&amp;PID</c>, service
/// <c>usbccgp</c>, compatible id <c>USB\COMPOSITE</c>) and other interfaces are never returned.
/// </summary>
public static class DriverClassifier
{
    private const string Mi00 = "&MI_00";
    private const string MiPrefix = "&MI_";

    /// <summary>The kept RTL-SDR interface-0 instances, in input order.</summary>
    public static IReadOnlyList<RtlDongle> Classify(IEnumerable<UsbDeviceRecord> devices)
    {
        ArgumentNullException.ThrowIfNull(devices);
        var kept = new List<RtlDongle>();
        foreach (UsbDeviceRecord d in devices)
        {
            if (d is null || !Accepts(d.InstanceId, d.HardwareIds, d.CompatibleIds, d.Service))
            {
                continue;
            }

            kept.Add(new RtlDongle(d.InstanceId, NameOf(d), DriverOf(d), string.IsNullOrEmpty(d.Service) ? null : d.Service));
        }

        return kept;
    }

    /// <summary>
    /// The helper's accept rule (<c>helper_logic.cpp</c> <c>acceptDevice</c>): a safe instance id, an RTL-SDR
    /// interface-0 hardware id, no composite parent or other interface, and an instance id whose device part equals one
    /// of the hardware ids.
    /// </summary>
    public static bool Accepts(string? instanceId, IReadOnlyList<string> hardwareIds, IReadOnlyList<string> compatibleIds, string? service)
    {
        ArgumentNullException.ThrowIfNull(hardwareIds);
        ArgumentNullException.ThrowIfNull(compatibleIds);
        return DriverInstanceId.IsSafe(instanceId) && IsRtlInterface0(hardwareIds, compatibleIds, service ?? string.Empty) &&
               InstanceIdMatchesHardwareIds(instanceId!, hardwareIds);
    }

    private static bool IsRtlInterface0(IReadOnlyList<string> hardwareIds, IReadOnlyList<string> compatibleIds, string service)
    {
        bool interface0 = false;
        foreach (string hw in hardwareIds)
        {
            if (hw is null || DriverInstanceId.ParseVidPid(hw) is not { } vp)
            {
                continue;
            }

            ReadOnlySpan<char> rest = hw.AsSpan(DriverInstanceId.VidPidPrefixLength);
            if (rest.IsEmpty)
            {
                return false; // the bare USB\VID&PID id: the composite parent
            }

            if (DriverInstanceId.EqualsIgnoreCase(rest, Mi00))
            {
                if (RtlUsbIds.IsRtl(vp.Vid, vp.Pid))
                {
                    interface0 = true;
                }

                continue;
            }

            // Any other interface number anywhere in an id (e.g. &REV_0100&MI_01) means another interface.
            for (int at = 0; at + MiPrefix.Length <= rest.Length; at++)
            {
                if (DriverInstanceId.EqualsIgnoreCase(rest.Slice(at, MiPrefix.Length), MiPrefix) &&
                    !(at + Mi00.Length <= rest.Length && DriverInstanceId.EqualsIgnoreCase(rest.Slice(at, Mi00.Length), Mi00)))
                {
                    return false;
                }
            }
        }

        foreach (string compat in compatibleIds)
        {
            if (compat is not null && DriverInstanceId.EqualsIgnoreCase(compat, "USB\\COMPOSITE"))
            {
                return false;
            }
        }

        if (DriverInstanceId.EqualsIgnoreCase(service, "usbccgp"))
        {
            return false;
        }

        return interface0;
    }

    private static bool InstanceIdMatchesHardwareIds(string instanceId, IReadOnlyList<string> hardwareIds)
    {
        int slash = instanceId.LastIndexOf('\\');
        if (slash <= 0)
        {
            return false;
        }

        ReadOnlySpan<char> device = instanceId.AsSpan(0, slash);
        foreach (string hw in hardwareIds)
        {
            if (hw is not null && DriverInstanceId.EqualsIgnoreCase(device, hw))
            {
                return true;
            }
        }

        return false;
    }

    private static DongleDriver DriverOf(UsbDeviceRecord d)
    {
        if (d.ProblemCode is 28 or 1 || string.IsNullOrEmpty(d.Service))
        {
            return DongleDriver.NoDriver;
        }

        if (DriverInstanceId.EqualsIgnoreCase(d.Service, "WinUSB"))
        {
            return DongleDriver.WinUsb;
        }

        // Zadig's libusbK and libusb0 (libusb-win32) services: librtlsdr's libusb-1.0 backend opens both, so a dongle
        // a user already set up with Zadig counts as ready and is never offered a replacement driver.
        return DriverInstanceId.EqualsIgnoreCase(d.Service, "libusbK") || DriverInstanceId.EqualsIgnoreCase(d.Service, "libusb0")
            ? DongleDriver.LibUsb
            : DongleDriver.OtherDriver;
    }

    private static string NameOf(UsbDeviceRecord d)
    {
        if (!string.IsNullOrWhiteSpace(d.FriendlyName))
        {
            return d.FriendlyName.Trim();
        }

        (ushort vid, ushort pid) = DriverInstanceId.ParseVidPid(d.InstanceId) ?? default;
        return string.Create(CultureInfo.InvariantCulture, $"RTL-SDR ({vid:X4}:{pid:X4})");
    }
}
