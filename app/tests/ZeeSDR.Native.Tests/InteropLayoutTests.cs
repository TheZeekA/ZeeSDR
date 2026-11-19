// SPDX-License-Identifier: GPL-3.0-or-later
using System.Runtime.InteropServices;
using ZeeSDR.Native.Interop;

namespace ZeeSDR.Native.Tests;

[TestClass]
public class InteropLayoutTests
{
    private static void Off<T>(int expected, string field) =>
        Assert.AreEqual(expected, (int)Marshal.OffsetOf<T>(field), $"{typeof(T).Name}.{field}");

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void StructSizesMatchHeader()
    {
        Assert.AreEqual(152, Marshal.SizeOf<ZsrRequest>());
        Assert.AreEqual(56, Marshal.SizeOf<ZsrCreateDesc>());
        Assert.AreEqual(52, Marshal.SizeOf<ZsrDisplaySettings>());
        Assert.AreEqual(48, Marshal.SizeOf<ZsrPointerEvent>());
        Assert.AreEqual(24, Marshal.SizeOf<ZsrCursorReadout>());
        Assert.AreEqual(88, Marshal.SizeOf<ZsrStats>());
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void StructOffsetsMatchHeader()
    {
        Off<ZsrRequest>(0, "StructSize"); Off<ZsrRequest>(4, "Kind"); Off<ZsrRequest>(8, "A");
        Off<ZsrRequest>(16, "B"); Off<ZsrRequest>(24, "Vfo");

        Off<ZsrCreateDesc>(0, "StructSize"); Off<ZsrCreateDesc>(4, "TargetKind"); Off<ZsrCreateDesc>(8, "Target");
        Off<ZsrCreateDesc>(16, "WidthPx"); Off<ZsrCreateDesc>(20, "HeightPx"); Off<ZsrCreateDesc>(24, "DpiScale");
        Off<ZsrCreateDesc>(28, "Adapter"); Off<ZsrCreateDesc>(32, "Flags"); Off<ZsrCreateDesc>(40, "Callback");
        Off<ZsrCreateDesc>(48, "User");

        Off<ZsrDisplaySettings>(0, "StructSize"); Off<ZsrDisplaySettings>(4, "Palette");
        Off<ZsrDisplaySettings>(8, "AutoLevels"); Off<ZsrDisplaySettings>(12, "MinDb");
        Off<ZsrDisplaySettings>(16, "MaxDb"); Off<ZsrDisplaySettings>(20, "Contrast");
        Off<ZsrDisplaySettings>(24, "Reduction"); Off<ZsrDisplaySettings>(28, "Split");
        Off<ZsrDisplaySettings>(32, "Features"); Off<ZsrDisplaySettings>(36, "SpectrumAveraging");
        Off<ZsrDisplaySettings>(40, "PeakHoldDecayDbS"); Off<ZsrDisplaySettings>(44, "MaxFps");
        Off<ZsrDisplaySettings>(48, "Theme");

        Off<ZsrPointerEvent>(0, "StructSize"); Off<ZsrPointerEvent>(4, "Kind"); Off<ZsrPointerEvent>(8, "Device");
        Off<ZsrPointerEvent>(12, "PointerId"); Off<ZsrPointerEvent>(16, "X"); Off<ZsrPointerEvent>(20, "Y");
        Off<ZsrPointerEvent>(24, "Button"); Off<ZsrPointerEvent>(28, "Modifiers");
        Off<ZsrPointerEvent>(32, "WheelDelta"); Off<ZsrPointerEvent>(40, "TimeUs");

        Off<ZsrCursorReadout>(0, "StructSize"); Off<ZsrCursorReadout>(4, "Region"); Off<ZsrCursorReadout>(8, "Hz");
        Off<ZsrCursorReadout>(16, "Db"); Off<ZsrCursorReadout>(20, "SecondsAgo");

        Off<ZsrStats>(0, "StructSize"); Off<ZsrStats>(4, "AdapterIsWarp"); Off<ZsrStats>(8, "FramesRendered");
        Off<ZsrStats>(16, "FftFramesIngested"); Off<ZsrStats>(24, "FftFramesDropped");
        Off<ZsrStats>(32, "GpuMsLast"); Off<ZsrStats>(36, "GpuMsP50"); Off<ZsrStats>(40, "GpuMsP95");
        Off<ZsrStats>(44, "GpuMsP99"); Off<ZsrStats>(48, "FrameIntervalMsP50"); Off<ZsrStats>(52, "FrameIntervalMsP99");
        Off<ZsrStats>(56, "RenderThreadCpuPct"); Off<ZsrStats>(60, "RefreshHz");
        Off<ZsrStats>(64, "PresentCountDelta"); Off<ZsrStats>(72, "PresentRefreshCountDelta");
        Off<ZsrStats>(80, "HistoryWidth"); Off<ZsrStats>(84, "HistoryRows");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ConstantsMatchHeader()
    {
        Assert.AreEqual(-1, ZsrConst.AdapterDefault);
        Assert.AreEqual(-2, ZsrConst.AdapterWarp);
        Assert.AreEqual(0x001u, ZsrConst.FeatGlow);
        Assert.AreEqual(0x200u, ZsrConst.FeatCrosshair);
        Assert.AreEqual(2, ZsrConst.TargetSwapchainPanel);
        Assert.AreEqual(120f, ZsrConst.WheelDelta);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ShellExecuteInfoSize()
    {
        // SHELLEXECUTEINFOW on x64 (shellapi.h).
        Assert.AreEqual(112, Marshal.SizeOf<ShellExecuteInfo>());
        Off<ShellExecuteInfo>(0, "CbSize"); Off<ShellExecuteInfo>(4, "FMask"); Off<ShellExecuteInfo>(8, "Hwnd");
        Off<ShellExecuteInfo>(16, "LpVerb"); Off<ShellExecuteInfo>(24, "LpFile"); Off<ShellExecuteInfo>(32, "LpParameters");
        Off<ShellExecuteInfo>(40, "LpDirectory"); Off<ShellExecuteInfo>(48, "NShow"); Off<ShellExecuteInfo>(56, "HInstApp");
        Off<ShellExecuteInfo>(88, "DwHotKey"); Off<ShellExecuteInfo>(96, "HIconOrMonitor"); Off<ShellExecuteInfo>(104, "HProcess");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SpDevInfoDataSize()
    {
        // SP_DEVINFO_DATA on x64 (setupapi.h).
        Assert.AreEqual(32, Marshal.SizeOf<SpDevInfoData>());
        Off<SpDevInfoData>(4, "ClassGuid"); Off<SpDevInfoData>(20, "DevInst"); Off<SpDevInfoData>(24, "Reserved");
    }
}
