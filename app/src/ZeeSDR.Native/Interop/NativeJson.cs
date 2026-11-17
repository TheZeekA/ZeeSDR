// SPDX-License-Identifier: GPL-3.0-or-later
using System.Runtime.InteropServices;
using System.Text;

namespace ZeeSDR.Native.Interop;

/// <summary>A JSON-returning engine/renderer call: <c>(buf, cap, needed)</c>, returning the native status.</summary>
internal unsafe delegate int FetchFn(byte* buf, nuint cap, out nuint needed);

/// <summary>Helpers for the (buf, cap, needed) JSON calls and the thread-local last-error strings.</summary>
internal static unsafe class NativeJson
{
    private const int InitialCapacity = 4096;
    private const int MaxAttempts = 8;
    private const int BufferTooSmall = (int)ZseStatus.BufferTooSmall;

    /// <summary>
    /// Calls <paramref name="fn"/> with a 4096-byte buffer, regrowing to <c>needed + 64</c> while it reports
    /// BUFFER_TOO_SMALL (at most 8 attempts). Returns the last status; <paramref name="json"/> is the UTF-8 text up to
    /// the NUL on success and "" otherwise.
    /// </summary>
    public static int Fetch(FetchFn fn, out string json)
    {
        ArgumentNullException.ThrowIfNull(fn);
        byte[] buffer = new byte[InitialCapacity];
        int status = BufferTooSmall;
        for (int attempt = 0; attempt < MaxAttempts; attempt++)
        {
            nuint needed;
            fixed (byte* p = buffer)
            {
                status = fn(p, (nuint)buffer.Length, out needed);
            }

            if (status == 0)
            {
                int len = Array.IndexOf(buffer, (byte)0);
                json = Encoding.UTF8.GetString(buffer, 0, len < 0 ? buffer.Length : len);
                return status;
            }

            if (status != BufferTooSmall)
            {
                break;
            }

            // Cap a bogus 'needed' so one bad call cannot allocate gigabytes.
            long want = (long)Math.Min((ulong)needed, 64UL * 1024 * 1024) + 64;
            if (want > buffer.Length)
            {
                buffer = new byte[want];
            }
        }

        json = "";
        return status;
    }

    /// <summary>The engine's last error for the calling thread (copied; never freed).</summary>
    public static string LastZseError() => Marshal.PtrToStringUTF8(ZseApi.zse_last_error()) ?? "";

    /// <summary>The renderer's last error for the calling thread (copied; never freed).</summary>
    public static string LastZsrError() => Marshal.PtrToStringUTF8(ZsrApi.zsr_last_error()) ?? "";
}
