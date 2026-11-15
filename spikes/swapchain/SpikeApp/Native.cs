// THROWAWAY spike (Task 14). P/Invoke surface of spike_render.dll + a few Win32 helpers.
using System;
using System.Runtime.InteropServices;

namespace SpikeApp;

[StructLayout(LayoutKind.Sequential)]
public unsafe struct SrStats
{
    public double wallSec;
    public int frames;
    public double p50Ms, p95Ms, p99Ms, maxMs, meanMs;
    public double refreshMs;
    public int lateFrames;
    public double cpuPct, busyPct;
    public int bbW, bbH;
    public float scale;
    public int resizes, deviceRemoved, presentErrors, frameStatsOk;
    public uint presentCountDelta, presentRefreshCountDelta, syncRefreshCountDelta;
    public long fftRows, frameIndex;
    public int paletteId, waitTimeouts;
    public double waitPct, presentPct;
    public int bufferCount, maxLatency;
    public int presentSync;
    public unsafe fixed char adapterRaw[128];
    public unsafe string adapter { get { fixed (char* p = adapterRaw) return new string(p); } }
    public double cpuCyclesPct;
    public int selfCapHz;
}

[StructLayout(LayoutKind.Sequential)]
public struct SrReadbackInfo
{
    public long frameIndex, paletteAppliedFrame;
    public int paletteId, w, h;
    public float scale;
    public long requestFrame;
}

public static partial class Native
{
    const string Dll = "spike_render";

    // WinUI 3 ISwapChainPanelNative (microsoft.ui.xaml.media.dxinterop.h, WindowsAppSDK 1.8).
    // Not the UWP Windows.UI.Xaml one (f92f19d2-...).
    public static readonly Guid IID_ISwapChainPanelNative = new("63aad0b8-7c24-40ff-85a8-640d944cc325");

    [LibraryImport(Dll)] public static partial int sr_attach(IntPtr swapChainPanelNative, int w, int h, float dpiScale);
    [LibraryImport(Dll)] public static partial void sr_resize(int w, int h, float dpiScale);
    [LibraryImport(Dll)] public static partial void sr_detach();

    [LibraryImport(Dll)] public static partial void sr_set_palette(int id);
    [LibraryImport(Dll)] public static partial void sr_set_fft_rate(float hz);
    [LibraryImport(Dll)] public static partial void sr_set_self_cap(int hz);
    [LibraryImport(Dll)] public static partial void sr_set_sync_resize(int on);
    [LibraryImport(Dll)] public static partial void sr_reset_stats();
    [LibraryImport(Dll)] public static partial int sr_get_stats(out SrStats s);
    [LibraryImport(Dll)] public static partial int sr_hwnd_test(int w, int h, int seconds, out SrStats s);
    [LibraryImport(Dll)] public static unsafe partial int sr_readback(byte* dst, int cap, out SrReadbackInfo info);
    [LibraryImport(Dll)] public static unsafe partial int sr_set_palette_readback(int id, byte* dst, int cap, out SrReadbackInfo info);
    [LibraryImport(Dll)] public static unsafe partial int sr_window_grab(IntPtr hwnd, byte* dst, int cap, out int w, out int h);
    [LibraryImport(Dll)] public static unsafe partial int sr_screen_grab(int x, int y, int w, int h, byte* dst);
    [LibraryImport(Dll, StringMarshalling = StringMarshalling.Utf16)]
    public static unsafe partial int sr_write_png(string path, byte* bgra, int w, int h, int strideBytes);
    [LibraryImport(Dll)] public static unsafe partial void sr_get_lut(int id, byte* rgba256);

    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [LibraryImport("user32.dll")] [return: MarshalAs(UnmanagedType.Bool)]
    public static partial bool ClientToScreen(IntPtr hwnd, ref POINT pt);
    [LibraryImport("user32.dll")] public static partial uint GetDpiForWindow(IntPtr hwnd);

    public static SrStats Stats() { sr_get_stats(out var s); return s; }

    public static unsafe void WritePng(string path, byte[] bgra, int stridePx, int x, int y, int w, int h)
    {
        fixed (byte* p = bgra) sr_write_png(path, p + ((long)y * stridePx + x) * 4, w, h, stridePx * 4);
    }
}
