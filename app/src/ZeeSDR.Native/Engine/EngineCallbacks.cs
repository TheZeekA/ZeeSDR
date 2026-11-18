// SPDX-License-Identifier: GPL-3.0-or-later
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using ZeeSDR.Shell.Engine;

namespace ZeeSDR.Native.Engine;

/// <summary>
/// The engine's event callback (<c>zse_event_cb</c>). It is a static unmanaged-callable method, so there is no
/// delegate to keep alive; <c>user</c> is a <see cref="GCHandle"/> to the <see cref="EngineHost"/>, freed only after
/// <c>zse_set_event_callback(NULL, NULL)</c> has returned.
/// </summary>
internal static unsafe class EngineCallbacks
{
    /// <summary>The function pointer passed to <c>zse_set_event_callback</c>.</summary>
    public static delegate* unmanaged[Cdecl]<int, byte*, byte*, void*, void> OnEventPointer => &OnEvent;

    // Engine dispatcher thread. The strings are valid only during this call: copied first. Nothing may throw across
    // the native boundary (that would terminate the process), so everything is caught.
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void OnEvent(int type, byte* owner, byte* payload, void* user)
    {
        try
        {
            if (user == null || GCHandle.FromIntPtr((nint)user).Target is not EngineHost host)
            {
                return;
            }

            string ownerText = Marshal.PtrToStringUTF8((nint)owner) ?? "";
            string payloadText = Marshal.PtrToStringUTF8((nint)payload) ?? "{}";
            host.OnEngineEvent(new EngineEvent((EngineEventType)type, ownerText, payloadText));
        }
#pragma warning disable CA1031 // Never let an exception cross into native code.
        catch (Exception)
#pragma warning restore CA1031
        {
        }
    }
}
