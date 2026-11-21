// SPDX-License-Identifier: GPL-3.0-or-later
using System.Runtime.InteropServices;

namespace ZeeSDR.Native.Interop;

/// <summary>Mirror of <c>zsr_request</c> (152 bytes). Valid only during the renderer callback: copy it.</summary>
[StructLayout(LayoutKind.Sequential)]
public unsafe struct ZsrRequest
{
    public uint StructSize;
    public int Kind;
    public double A;
    public double B;
    public fixed byte Vfo[128];
}

/// <summary>Mirror of <c>zsr_create_desc</c> (56 bytes).</summary>
[StructLayout(LayoutKind.Sequential)]
public unsafe struct ZsrCreateDesc
{
    public uint StructSize;
    public int TargetKind;
    public void* Target;
    public int WidthPx;
    public int HeightPx;
    public float DpiScale;
    public int Adapter;
    public uint Flags;
    public delegate* unmanaged[Cdecl]<ZsrRequest*, void*, void> Callback;
    public void* User;
}

/// <summary>Mirror of <c>zsr_display_settings</c> (52 bytes).</summary>
[StructLayout(LayoutKind.Sequential)]
public struct ZsrDisplaySettings
{
    public uint StructSize;
    public int Palette;
    public int AutoLevels;
    public float MinDb;
    public float MaxDb;
    public float Contrast;
    public int Reduction;
    public float Split;
    public uint Features;
    public float SpectrumAveraging;
    public float PeakHoldDecayDbS;
    public int MaxFps;
    public int Theme;
}

/// <summary>Mirror of <c>zsr_pointer_event</c> (48 bytes).</summary>
[StructLayout(LayoutKind.Sequential)]
public struct ZsrPointerEvent
{
    public uint StructSize;
    public int Kind;
    public int Device;
    public uint PointerId;
    public float X;
    public float Y;
    public int Button;
    public uint Modifiers;
    public float WheelDelta;
    public long TimeUs;
}

/// <summary>Mirror of <c>zsr_cursor_readout</c> (24 bytes).</summary>
[StructLayout(LayoutKind.Sequential)]
public struct ZsrCursorReadout
{
    public uint StructSize;
    public int Region;
    public double Hz;
    public float Db;
    public float SecondsAgo;
}

/// <summary>Mirror of <c>zsr_stats</c> (88 bytes).</summary>
[StructLayout(LayoutKind.Sequential)]
public struct ZsrStats
{
    public uint StructSize;
    public int AdapterIsWarp;
    public ulong FramesRendered;
    public ulong FftFramesIngested;
    public ulong FftFramesDropped;
    public float GpuMsLast;
    public float GpuMsP50;
    public float GpuMsP95;
    public float GpuMsP99;
    public float FrameIntervalMsP50;
    public float FrameIntervalMsP99;
    public float RenderThreadCpuPct;
    public float RefreshHz;
    public long PresentCountDelta;
    public long PresentRefreshCountDelta;
    public uint HistoryWidth;
    public uint HistoryRows;
}

/// <summary>The <c>ZSR_*</c> constants and small enums from zeesdr_render.h.</summary>
public static class ZsrConst
{
    // zsr_target_kind
    public const int TargetHwnd = 1;
    public const int TargetSwapchainPanel = 2;
    public const int TargetOffscreen = 3;

    public const int AdapterDefault = -1;
    public const int AdapterWarp = -2;
    public const uint CreateDebugLayer = 0x1u;

    // zsr_request_kind
    public const int ReqView = 1;
    public const int ReqTune = 2;
    public const int ReqVfoOffset = 3;
    public const int ReqVfoBandwidth = 4;
    public const int ReqSplit = 5;
    public const int ReqCursor = 6;
    public const int ReqDeviceLost = 7;
    public const int ReqSelectVfo = 8;  // renderer ABI v3: a click on a VFO that is not the selected one (zse_select_vfo)
    public const int ReqTuneStep = 9;   // renderer ABI v3: the wheel, A = signed notches (the shell applies its tuning step)

    // zsr_set_wheel_mode (renderer ABI v3)
    public const int WheelTune = 0;
    public const int WheelZoom = 1;

    // zsr_cursor
    public const int CursorArrow = 0;
    public const int CursorCross = 1;
    public const int CursorSizeWe = 2;
    public const int CursorSizeNs = 3;
    public const int CursorHand = 4;
    public const int CursorGrab = 5;

    public const int ReducePeak = 0;
    public const int ReduceAverage = 1;
    public const int ThemeDark = 0;
    public const int ThemeLight = 1;

    public const uint FeatGlow = 0x001u;
    public const uint FeatFill = 0x002u;
    public const uint FeatPeakHold = 0x004u;
    public const uint FeatPersistence = 0x008u;
    public const uint FeatBloom = 0x010u;
    public const uint FeatTimeTicks = 0x020u;
    public const uint FeatVignette = 0x040u;
    public const uint FeatBandStrip = 0x080u;
    public const uint FeatBookmarks = 0x100u;
    public const uint FeatCrosshair = 0x200u;

    // zsr_pointer_kind
    public const int PtrDown = 1;
    public const int PtrMove = 2;
    public const int PtrUp = 3;
    public const int PtrLeave = 4;
    public const int PtrWheel = 5;
    public const int PtrHWheel = 6;
    public const int PtrCancel = 7;

    // zsr_device
    public const int DevMouse = 0;
    public const int DevTouch = 1;
    public const int DevPen = 2;
    public const int DevTouchpad = 3;

    public const uint ModShift = 0x1u;
    public const uint ModCtrl = 0x2u;
    public const uint ModAlt = 0x4u;

    /// <summary>WHEEL_DELTA units for one mouse-wheel notch.</summary>
    public const float WheelDelta = 120f;
}

/// <summary>Mirror of <c>zsr_cursor</c>: the pointer shape a CURSOR request asks for.</summary>
public enum ZsrCursor
{
    Arrow = 0,
    Cross,
    SizeWe,
    SizeNs,
    Hand,
    Grab,
}
