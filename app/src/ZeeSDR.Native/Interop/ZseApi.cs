// SPDX-License-Identifier: GPL-3.0-or-later
using System.Runtime.InteropServices;

namespace ZeeSDR.Native.Interop;

/// <summary>Mirror of <c>zse_status</c>, same order.</summary>
public enum ZseStatus
{
    Ok = 0,
    NotInitialized,
    AlreadyInitialized,
    NotFound,
    InvalidArg,
    TypeMismatch,
    OutOfRange,
    Rejected,
    BufferTooSmall,
    Device,
    Internal,
}

/// <summary>Mirror of <c>zse_event_type</c>.</summary>
public enum ZseEventType
{
    SettingChanged = 1,
    SchemaChanged = 2,
    SourceStarted = 3,
    SourceStopped = 4,
    DeviceLost = 5,
    Overload = 6,
    SampleRateChanged = 7,
    VfoChanged = 8,
    FftRingChanged = 9,
    Log = 10,
    EventsDropped = 11,
    Telemetry = 12,
    VisibilityChanged = 13,
    FrequencyChanged = 14,
    ViewChanged = 15,
    ModulesChanged = 16,
}

/// <summary>
/// zeesdr_engine.h. Every call runs on the one EngineWorker thread, except zse_abi_version,
/// zse_set_event_callback and zse_fft_attach. Strings are UTF-8. JSON calls take (buf, cap, needed).
/// </summary>
internal static unsafe partial class ZseApi
{
    private const string Lib = "zeesdr_core";

    /// <summary>Quick, any thread: the ABI version (2).</summary>
    [LibraryImport(Lib)]
    public static partial uint zse_abi_version();

    /// <summary>Quick: worker only.</summary>
    [LibraryImport(Lib, StringMarshalling = StringMarshalling.Utf8)]
    public static partial ZseStatus zse_create_instance(string module, string instance);

    /// <summary>Quick: worker only.</summary>
    [LibraryImport(Lib, StringMarshalling = StringMarshalling.Utf8)]
    public static partial ZseStatus zse_delete_instance(string instance);

    /// <summary>Quick: worker only (radio instances only).</summary>
    [LibraryImport(Lib, StringMarshalling = StringMarshalling.Utf8)]
    public static partial ZseStatus zse_enable_instance(string instance, int enabled);

    /// <summary>No API lock: allowed in the dispatcher-thread tap.</summary>
    [LibraryImport(Lib)]
    public static partial ZseStatus zse_fft_attach(out nint ring);

    /// <summary>Quick: worker only.</summary>
    [LibraryImport(Lib)]
    public static partial ZseStatus zse_get_center_frequency(out double hz, out int locked);

    /// <summary>Quick: worker only.</summary>
    [LibraryImport(Lib, StringMarshalling = StringMarshalling.Utf8)]
    public static partial ZseStatus zse_get_schema(string owner, byte* buf, nuint cap, out nuint needed);

    /// <summary>Quick: worker only.</summary>
    [LibraryImport(Lib)]
    public static partial ZseStatus zse_get_selected_source(byte* buf, nuint cap, out nuint needed);

    /// <summary>Quick: worker only.</summary>
    [LibraryImport(Lib, StringMarshalling = StringMarshalling.Utf8)]
    public static partial ZseStatus zse_get_telemetry(string owner, byte* buf, nuint cap, out nuint needed);

    /// <summary>Quick: worker only.</summary>
    [LibraryImport(Lib, StringMarshalling = StringMarshalling.Utf8)]
    public static partial ZseStatus zse_get_value(string owner, string key, byte* buf, nuint cap, out nuint needed);

    /// <summary>Quick: worker only.</summary>
    [LibraryImport(Lib)]
    public static partial ZseStatus zse_get_view(out double offsetHz, out double spanHz);

    /// <summary>Blocks up to seconds: worker only.</summary>
    [LibraryImport(Lib, StringMarshalling = StringMarshalling.Utf8)]
    public static partial ZseStatus zse_init(string configDir, string modulesDir);

    /// <summary>Quick: worker only.</summary>
    [LibraryImport(Lib, StringMarshalling = StringMarshalling.Utf8)]
    public static partial ZseStatus zse_invoke_action(string owner, string key);

    /// <summary>Quick: worker only.</summary>
    [LibraryImport(Lib)]
    public static partial ZseStatus zse_is_running(out int running);

    /// <summary>Engine-owned thread-local string: read with Marshal.PtrToStringUTF8, never free.</summary>
    [LibraryImport(Lib)]
    public static partial nint zse_last_error();

    /// <summary>Quick: worker only.</summary>
    [LibraryImport(Lib)]
    public static partial ZseStatus zse_list_modules(byte* buf, nuint cap, out nuint needed);

    /// <summary>Quick: worker only.</summary>
    [LibraryImport(Lib)]
    public static partial ZseStatus zse_list_owners(byte* buf, nuint cap, out nuint needed);

    /// <summary>Quick: worker only.</summary>
    [LibraryImport(Lib)]
    public static partial ZseStatus zse_list_sources(byte* buf, nuint cap, out nuint needed);

    /// <summary>Quick: worker only.</summary>
    [LibraryImport(Lib)]
    public static partial ZseStatus zse_list_vfos(byte* buf, nuint cap, out nuint needed);

    /// <summary>May block up to seconds (the source's select handler touches the device): worker only.</summary>
    [LibraryImport(Lib, StringMarshalling = StringMarshalling.Utf8)]
    public static partial ZseStatus zse_select_source(string name);

    /// <summary>Any thread, outside the API mutex. Waits for an in-flight callback.</summary>
    [LibraryImport(Lib)]
    public static partial ZseStatus zse_set_event_callback(
        delegate* unmanaged[Cdecl]<int, byte*, byte*, void*, void> cb, void* user);

    /// <summary>May block up to seconds (a source's device/refresh settings): worker only.</summary>
    [LibraryImport(Lib, StringMarshalling = StringMarshalling.Utf8)]
    public static partial ZseStatus zse_set_value(string owner, string key, string jsonValue);

    /// <summary>Quick: worker only.</summary>
    [LibraryImport(Lib)]
    public static partial ZseStatus zse_set_view(double offsetHz, double spanHz);

    /// <summary>Blocks up to seconds: worker only.</summary>
    [LibraryImport(Lib)]
    public static partial ZseStatus zse_shutdown();

    /// <summary>Blocks up to seconds (opens the device): worker only.</summary>
    [LibraryImport(Lib)]
    public static partial ZseStatus zse_start();

    /// <summary>Blocks up to seconds (waits for the source's worker): worker only.</summary>
    [LibraryImport(Lib)]
    public static partial ZseStatus zse_stop();

    /// <summary>Quick: worker only.</summary>
    [LibraryImport(Lib)]
    public static partial ZseStatus zse_tune(double hz);

    /// <summary>Quick: worker only. A null or empty <paramref name="vfo"/> retunes the centre.</summary>
    [LibraryImport(Lib, StringMarshalling = StringMarshalling.Utf8)]
    public static partial ZseStatus zse_tune_vfo(string? vfo, double hz);

    /// <summary>Quick: worker only.</summary>
    [LibraryImport(Lib, StringMarshalling = StringMarshalling.Utf8)]
    public static partial ZseStatus zse_vfo_set_bandwidth(string vfo, double hz);

    /// <summary>Quick: worker only.</summary>
    [LibraryImport(Lib, StringMarshalling = StringMarshalling.Utf8)]
    public static partial ZseStatus zse_vfo_set_offset(string vfo, double hz);
}
