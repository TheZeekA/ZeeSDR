// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Native.Interop;

/// <summary>
/// The ABI versions of the loaded engine and renderer DLLs, for the app's startup check. Both calls are allowed on any
/// thread. They throw <see cref="DllNotFoundException"/> when a DLL is missing and <see cref="EntryPointNotFoundException"/>
/// when it is not a ZeeSDR DLL.
/// </summary>
public static class NativeVersions
{
    /// <summary><c>zse_abi_version</c> (3 for this app).</summary>
    public static uint EngineAbi() => ZseApi.zse_abi_version();

    /// <summary><c>zsr_abi_version</c> (1 for this app).</summary>
    public static uint RendererAbi() => ZsrApi.zsr_abi_version();
}
