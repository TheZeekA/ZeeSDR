// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Native.Interop;
using ZeeSDR.Native.Render;

namespace ZeeSDR.Native.Tests;

/// <summary>The pure WinUI-pointer to <c>zsr_pointer_event</c> mapping the waterfall view uses.</summary>
[TestClass]
public class PointerMappingTests
{
    private static ZsrPointerEvent Map(PointerKind kind = PointerKind.Move, PointerDeviceKind device = PointerDeviceKind.Mouse,
        double x = 0, double y = 0, double scale = 1, bool shift = false, bool ctrl = false, bool alt = false,
        int wheel = 0, bool horizontal = false) =>
        PointerMapping.ToNative(kind, device, 7, x, y, scale, 0, shift, ctrl, alt, wheel, horizontal, 123_456);

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ScalesToPhysicalPixels()
    {
        ZsrPointerEvent e = Map(x: 100, y: 40, scale: 1.5);
        Assert.AreEqual(150f, e.X);
        Assert.AreEqual(60f, e.Y);
        Assert.AreEqual(ZsrConst.PtrMove, e.Kind);
        Assert.AreEqual(7u, e.PointerId);
        Assert.AreEqual(123_456L, e.TimeUs);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void HorizontalWheel()
    {
        Assert.AreEqual(6, Map(PointerKind.Wheel, wheel: 120, horizontal: true).Kind);
        Assert.AreEqual(ZsrConst.PtrWheel, Map(PointerKind.Wheel, wheel: -120).Kind);
        Assert.AreEqual(-120f, Map(PointerKind.Wheel, wheel: -120).WheelDelta);

        // Only a wheel turns horizontal.
        Assert.AreEqual(ZsrConst.PtrMove, Map(PointerKind.Move, horizontal: true).Kind);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ModifiersBits()
    {
        Assert.AreEqual(5u, Map(shift: true, alt: true).Modifiers);
        Assert.AreEqual(2u, Map(ctrl: true).Modifiers);
        Assert.AreEqual(0u, Map().Modifiers);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void StructSize48() => Assert.AreEqual(48u, Map().StructSize);

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void KindsAndDevicesMapToTheHeaderValues()
    {
        Assert.AreEqual(ZsrConst.PtrDown, Map(PointerKind.Down).Kind);
        Assert.AreEqual(ZsrConst.PtrUp, Map(PointerKind.Up).Kind);
        Assert.AreEqual(ZsrConst.PtrLeave, Map(PointerKind.Leave).Kind);
        Assert.AreEqual(ZsrConst.PtrCancel, Map(PointerKind.Cancel).Kind);
        Assert.AreEqual(ZsrConst.DevMouse, Map(device: PointerDeviceKind.Mouse).Device);
        Assert.AreEqual(ZsrConst.DevTouch, Map(device: PointerDeviceKind.Touch).Device);
        Assert.AreEqual(ZsrConst.DevPen, Map(device: PointerDeviceKind.Pen).Device);
        Assert.AreEqual(ZsrConst.DevTouchpad, Map(device: PointerDeviceKind.Touchpad).Device);
    }
}
