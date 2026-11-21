// SPDX-License-Identifier: GPL-3.0-or-later
using System.Runtime.InteropServices;
using ZeeSDR.Native.Interop;
using ZeeSDR.Shell.Devices;

namespace ZeeSDR.Native.Devices;

/// <summary>
/// Lists present USB device nodes with SetupAPI (plan P9): instance id, hardware ids, compatible ids, service, friendly
/// name (or description) and the Device Manager problem code. Read-only and unelevated; runs on the thread pool and
/// checks <c>ct</c> between devices.
/// </summary>
public sealed class UsbProbe : IUsbProbe
{
    private const int MaxInstanceId = 400;      // MAX_DEVICE_ID_LEN is 200; a larger buffer costs nothing
    private const int MaxPropertyBytes = 64 * 1024;

    public Task<IReadOnlyList<UsbDeviceRecord>> EnumerateAsync(CancellationToken ct) => Task.Run<IReadOnlyList<UsbDeviceRecord>>(() => Enumerate(ct), ct);

    private static unsafe List<UsbDeviceRecord> Enumerate(CancellationToken ct)
    {
        var records = new List<UsbDeviceRecord>();
        nint set = SetupApi.SetupDiGetClassDevs(0, "USB", 0, SetupApi.DigcfPresent | SetupApi.DigcfAllClasses);
        if (set == -1 || set == 0)
        {
            throw new InvalidOperationException($"SetupDiGetClassDevs failed ({Marshal.GetLastPInvokeError()})");
        }

        try
        {
            for (uint index = 0; ; index++)
            {
                ct.ThrowIfCancellationRequested();
                var data = new SpDevInfoData { CbSize = (uint)sizeof(SpDevInfoData) };
                if (!SetupApi.SetupDiEnumDeviceInfo(set, index, &data))
                {
                    int error = Marshal.GetLastPInvokeError();
                    if (error == SetupApi.ErrorNoMoreItems)
                    {
                        break;
                    }

                    throw new InvalidOperationException($"SetupDiEnumDeviceInfo({index}) failed ({error})");
                }

                string? instanceId = InstanceId(set, &data);
                if (string.IsNullOrEmpty(instanceId))
                {
                    continue;
                }

                uint status = 0, problem = 0;
                int problemCode = SetupApi.CM_Get_DevNode_Status(&status, &problem, data.DevInst, 0) == SetupApi.CrSuccess ? (int)problem : 0;
                string? friendly = Single(set, &data, SetupApi.SpdrpFriendlyName) ?? Single(set, &data, SetupApi.SpdrpDeviceDesc);
                records.Add(new UsbDeviceRecord(instanceId, Multi(set, &data, SetupApi.SpdrpHardwareId),
                    Multi(set, &data, SetupApi.SpdrpCompatibleIds), Single(set, &data, SetupApi.SpdrpService), problemCode, friendly));
            }
        }
        finally
        {
            SetupApi.SetupDiDestroyDeviceInfoList(set);
        }

        return records;
    }

    private static unsafe string? InstanceId(nint set, SpDevInfoData* data)
    {
        char* buffer = stackalloc char[MaxInstanceId];
        uint required = 0;
        if (!SetupApi.SetupDiGetDeviceInstanceId(set, data, buffer, MaxInstanceId, &required))
        {
            return null;
        }

        return new string(buffer);
    }

    /// <summary>A registry property's raw UTF-16 characters, or null when the device has none.</summary>
    private static unsafe char[]? Property(nint set, SpDevInfoData* data, uint property)
    {
        uint type = 0, required = 0;
        SetupApi.SetupDiGetDeviceRegistryProperty(set, data, property, &type, null, 0, &required);
        if (required == 0 || required > MaxPropertyBytes || Marshal.GetLastPInvokeError() != SetupApi.ErrorInsufficientBuffer)
        {
            return null;
        }

        byte[] bytes = new byte[required];
        fixed (byte* p = bytes)
        {
            if (!SetupApi.SetupDiGetDeviceRegistryProperty(set, data, property, &type, p, required, &required))
            {
                return null;
            }
        }

        return MemoryMarshal.Cast<byte, char>(bytes.AsSpan(0, (int)(required & ~1u))).ToArray();
    }

    private static unsafe IReadOnlyList<string> Multi(nint set, SpDevInfoData* data, uint property) =>
        Property(set, data, property) is { } chars ? SetupApi.ParseMultiSz(chars) : [];

    private static unsafe string? Single(nint set, SpDevInfoData* data, uint property)
    {
        if (Property(set, data, property) is not { } chars)
        {
            return null;
        }

        int end = Array.IndexOf(chars, '\0');
        string s = new(chars, 0, end < 0 ? chars.Length : end);
        return s.Length == 0 ? null : s;
    }
}
