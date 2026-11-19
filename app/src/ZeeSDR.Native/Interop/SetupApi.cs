// SPDX-License-Identifier: GPL-3.0-or-later
using System.Runtime.InteropServices;

namespace ZeeSDR.Native.Interop;

/// <summary><c>SP_DEVINFO_DATA</c> (setupapi.h). 32 bytes on x64 (pinned by <c>InteropLayoutTests</c>).</summary>
[StructLayout(LayoutKind.Sequential)]
internal struct SpDevInfoData
{
    public uint CbSize;
    public Guid ClassGuid;
    public uint DevInst;
    public nuint Reserved;
}

/// <summary>
/// The read-only SetupAPI and CfgMgr32 calls the USB probe needs (plan P9). Nothing here changes a device or needs
/// elevation.
/// </summary>
internal static unsafe partial class SetupApi
{
    public const uint DigcfPresent = 0x2;
    public const uint DigcfAllClasses = 0x4;
    public const uint SpdrpDeviceDesc = 0x0;
    public const uint SpdrpHardwareId = 0x1;
    public const uint SpdrpCompatibleIds = 0x2;
    public const uint SpdrpService = 0x4;
    public const uint SpdrpFriendlyName = 0xC;
    public const int ErrorNoMoreItems = 259;
    public const int ErrorInsufficientBuffer = 122;
    public const uint CrSuccess = 0;

    private const string SetupLib = "setupapi.dll";
    private const string CfgLib = "cfgmgr32.dll";

    [LibraryImport(SetupLib, EntryPoint = "SetupDiGetClassDevsW", SetLastError = true, StringMarshalling = StringMarshalling.Utf16)]
    public static partial nint SetupDiGetClassDevs(nint classGuid, string? enumerator, nint hwndParent, uint flags);

    [LibraryImport(SetupLib, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    public static partial bool SetupDiEnumDeviceInfo(nint deviceInfoSet, uint memberIndex, SpDevInfoData* deviceInfoData);

    [LibraryImport(SetupLib, EntryPoint = "SetupDiGetDeviceInstanceIdW", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    public static partial bool SetupDiGetDeviceInstanceId(nint deviceInfoSet, SpDevInfoData* deviceInfoData, char* deviceInstanceId,
        uint deviceInstanceIdSize, uint* requiredSize);

    [LibraryImport(SetupLib, EntryPoint = "SetupDiGetDeviceRegistryPropertyW", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    public static partial bool SetupDiGetDeviceRegistryProperty(nint deviceInfoSet, SpDevInfoData* deviceInfoData, uint property,
        uint* propertyRegDataType, byte* propertyBuffer, uint propertyBufferSize, uint* requiredSize);

    [LibraryImport(SetupLib, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    public static partial bool SetupDiDestroyDeviceInfoList(nint deviceInfoSet);

    [LibraryImport(CfgLib)]
    public static partial uint CM_Get_DevNode_Status(uint* status, uint* problemNumber, uint devInst, uint flags);

    /// <summary>
    /// Splits a <c>REG_MULTI_SZ</c> buffer: strings separated by NUL, ended by an empty string. An unterminated buffer
    /// gives what was read (helper <c>splitMultiSz</c>, R25).
    /// </summary>
    internal static IReadOnlyList<string> ParseMultiSz(ReadOnlySpan<char> buffer)
    {
        var list = new List<string>();
        int start = 0;
        while (start < buffer.Length)
        {
            int end = start;
            while (end < buffer.Length && buffer[end] != '\0')
            {
                end++;
            }

            if (end == start)
            {
                break; // an empty string ends the list
            }

            list.Add(new string(buffer[start..end]));
            start = end + 1;
        }

        return list;
    }
}
