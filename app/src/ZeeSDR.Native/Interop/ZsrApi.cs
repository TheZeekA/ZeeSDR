// SPDX-License-Identifier: GPL-3.0-or-later
using System.Runtime.InteropServices;

namespace ZeeSDR.Native.Interop;

/// <summary>Mirror of <c>zsr_status</c>, same order.</summary>
public enum ZsrStatus
{
    Ok = 0,
    InvalidArg,
    State,
    Device,
    DeviceLost,
    Parse,
    Io,
    BufferTooSmall,
    NotFound,
    Internal,
}

/// <summary>
/// zeesdr_render.h. zsr_create, zsr_destroy and zsr_recover run on the UI thread; zsr_snapshot_png runs off it.
/// Strings are UTF-8. Declarations are alphabetical.
/// </summary>
internal static unsafe partial class ZsrApi
{
    private const string Lib = "zeesdr_render";

    /// <summary>Quick: renderer thread-safe.</summary>
    [LibraryImport(Lib)]
    public static partial uint zsr_abi_version();

    /// <summary>Quick.</summary>
    [LibraryImport(Lib, StringMarshalling = StringMarshalling.Utf8)]
    public static partial ZsrStatus zsr_apply_vfo_event_json(nint r, string json);

    /// <summary>Quick.</summary>
    [LibraryImport(Lib)]
    public static partial ZsrStatus zsr_attach_ring(nint r, nint ring);

    /// <summary>Quick: UI thread (panel targets); may block while the render thread starts.</summary>
    [LibraryImport(Lib)]
    public static partial ZsrStatus zsr_create(in ZsrCreateDesc desc, out nint renderer);

    /// <summary>Quick. <c>ref</c>, not <c>out</c>: the caller sets StructSize first (out would zero it).</summary>
    [LibraryImport(Lib)]
    public static partial ZsrStatus zsr_display_defaults(ref ZsrDisplaySettings settings);

    /// <summary>Waits for an in-flight callback (up to 10 s if the callback blocks): UI thread.</summary>
    [LibraryImport(Lib)]
    public static partial void zsr_destroy(nint r);

    /// <summary>Quick. <c>ref</c>, not <c>out</c>: the caller sets StructSize first (out would zero it).</summary>
    [LibraryImport(Lib)]
    public static partial ZsrStatus zsr_get_cursor_readout(nint r, ref ZsrCursorReadout readout);

    /// <summary>Quick. <c>ref</c>, not <c>out</c>: the caller sets StructSize first (out would zero it).</summary>
    [LibraryImport(Lib)]
    public static partial ZsrStatus zsr_get_stats(nint r, ref ZsrStats stats);

    /// <summary>Quick.</summary>
    [LibraryImport(Lib, StringMarshalling = StringMarshalling.Utf8)]
    public static partial ZsrStatus zsr_import_palette_json(nint r, string json, out int index);

    /// <summary>Quick.</summary>
    [LibraryImport(Lib)]
    public static partial ZsrStatus zsr_key(nint r, int virtualKey, int down, uint modifiers);

    /// <summary>Renderer-owned thread-local string: read with Marshal.PtrToStringUTF8, never free.</summary>
    [LibraryImport(Lib)]
    public static partial nint zsr_last_error();

    /// <summary>Quick.</summary>
    [LibraryImport(Lib)]
    public static partial ZsrStatus zsr_manipulation(nint r, float scale, float translateXPx, float centerXPx, float centerYPx);

    /// <summary>Quick.</summary>
    [LibraryImport(Lib)]
    public static partial ZsrStatus zsr_palette_count(nint r, out int count);

    /// <summary>Quick.</summary>
    [LibraryImport(Lib)]
    public static partial ZsrStatus zsr_palette_name(nint r, int index, byte* buf, nuint cap, out nuint needed);

    /// <summary>Quick.</summary>
    [LibraryImport(Lib)]
    public static partial ZsrStatus zsr_pointer(nint r, in ZsrPointerEvent e);

    /// <summary>Quick: offscreen/diagnostic only.</summary>
    [LibraryImport(Lib)]
    public static partial ZsrStatus zsr_read_pixels(nint r, byte* bgra, nuint cap, out nuint needed, out int width, out int height);

    /// <summary>May block while the device is rebuilt: UI thread.</summary>
    [LibraryImport(Lib)]
    public static partial ZsrStatus zsr_recover(nint r);

    /// <summary>Quick: offscreen/diagnostic only.</summary>
    [LibraryImport(Lib)]
    public static partial ZsrStatus zsr_render_frame(nint r, long nowNs);

    /// <summary>Quick.</summary>
    [LibraryImport(Lib)]
    public static partial ZsrStatus zsr_resize(nint r, int widthPx, int heightPx, float dpiScale);

    /// <summary>Quick.</summary>
    [LibraryImport(Lib, StringMarshalling = StringMarshalling.Utf8)]
    public static partial ZsrStatus zsr_set_band_plan_json(nint r, string json);

    /// <summary>Quick.</summary>
    [LibraryImport(Lib, StringMarshalling = StringMarshalling.Utf8)]
    public static partial ZsrStatus zsr_set_bookmarks_json(nint r, string json);

    /// <summary>Quick.</summary>
    [LibraryImport(Lib)]
    public static partial ZsrStatus zsr_set_center_frequency(nint r, double hz, int locked);

    /// <summary>Quick.</summary>
    [LibraryImport(Lib)]
    public static partial ZsrStatus zsr_set_display(nint r, in ZsrDisplaySettings settings);

    /// <summary>Quick.</summary>
    [LibraryImport(Lib)]
    public static partial ZsrStatus zsr_set_sample_rate(nint r, double effectiveHz);

    /// <summary>Quick.</summary>
    [LibraryImport(Lib)]
    public static partial ZsrStatus zsr_set_view(nint r, double offsetHz, double spanHz, int animate);

    /// <summary>Quick.</summary>
    [LibraryImport(Lib, StringMarshalling = StringMarshalling.Utf8)]
    public static partial ZsrStatus zsr_set_vfo_label(nint r, string vfo, string label);

    /// <summary>Quick. Renderer ABI v3: <see cref="ZsrConst.WheelTune"/> (the plain wheel sends TUNE_STEP, Ctrl+wheel
    /// zooms) or <see cref="ZsrConst.WheelZoom"/> (swapped).</summary>
    [LibraryImport(Lib)]
    public static partial ZsrStatus zsr_set_wheel_mode(nint r, int mode);

    /// <summary>Quick. Renderer ABI v3 (additive, beta.6): the wheel step in Hz for the selected VFO, 0 = off. TUNE_STEP is
    /// sent as before; with a step the renderer draws the VFO at once at (round(current / step) + notches) x step.</summary>
    [LibraryImport(Lib)]
    public static partial ZsrStatus zsr_set_wheel_step(nint r, double stepHz);

    /// <summary>Quick.</summary>
    [LibraryImport(Lib, StringMarshalling = StringMarshalling.Utf8)]
    public static partial ZsrStatus zsr_set_vfos_json(nint r, string json);

    /// <summary>Quick.</summary>
    [LibraryImport(Lib)]
    public static partial ZsrStatus zsr_set_visible(nint r, int visible);

    /// <summary>Blocks until the file is written (up to seconds): call off the UI thread.</summary>
    [LibraryImport(Lib, StringMarshalling = StringMarshalling.Utf8)]
    public static partial ZsrStatus zsr_snapshot_png(nint r, string pathUtf8);

}
