// SPDX-License-Identifier: GPL-3.0-or-later
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using ZeeSDR.Native.Interop;

namespace ZeeSDR.Native.Render;

/// <summary>A renderer request, copied out of the native <see cref="ZsrRequest"/>.</summary>
internal readonly record struct RendererRequest(int Kind, double A, double B, string Vfo);

/// <summary>
/// The renderer's request callback (<c>zsr_callback</c>). It is a static unmanaged-callable method, so there is no
/// delegate to keep alive; <c>user</c> is a <see cref="GCHandle"/> to the <see cref="RendererHost"/>, freed only after
/// <c>zsr_destroy</c> has returned (after which the callback is never called again).
/// </summary>
internal static unsafe class RendererCallbacks
{
    private const int VfoBytes = 128;

    /// <summary>The function pointer passed in <see cref="ZsrCreateDesc.Callback"/>.</summary>
    public static delegate* unmanaged[Cdecl]<ZsrRequest*, void*, void> OnRequestPointer => &OnRequest;

    /// <summary>
    /// Copies the request: the fields, and the VFO name with strnlen semantics (up to the first NUL, at most 128
    /// bytes), decoded as UTF-8.
    /// </summary>
    public static RendererRequest Copy(ZsrRequest* req)
    {
        int len = 0;
        while (len < VfoBytes && req->Vfo[len] != 0)
        {
            len++;
        }

        string vfo = len == 0 ? "" : Encoding.UTF8.GetString(req->Vfo, len);
        return new RendererRequest(req->Kind, req->A, req->B, vfo);
    }

    // The render thread (offscreen: the zsr_render_frame caller). The request is valid only during this call: copied
    // first. HandleRequest only posts (never blocks). Nothing may throw across the native boundary, so everything is
    // caught.
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void OnRequest(ZsrRequest* req, void* user)
    {
        try
        {
            if (req == null || user == null || GCHandle.FromIntPtr((nint)user).Target is not RendererHost host)
            {
                return;
            }

            host.HandleRequest(Copy(req));
        }
#pragma warning disable CA1031 // Never let an exception cross into native code.
        catch (Exception)
#pragma warning restore CA1031
        {
        }
    }
}
