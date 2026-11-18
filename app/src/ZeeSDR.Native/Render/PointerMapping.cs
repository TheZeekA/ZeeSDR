// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Native.Interop;

namespace ZeeSDR.Native.Render;

/// <summary>What a pointer did, as the waterfall view reports it.</summary>
public enum PointerKind
{
    Down = 1,
    Move,
    Up,
    Leave,
    Wheel,
    Cancel,
}

/// <summary>The kind of device behind a pointer (<c>Touchpad</c> is a precision touchpad).</summary>
public enum PointerDeviceKind
{
    Mouse = 0,
    Touch,
    Pen,
    Touchpad,
}

/// <summary>
/// Builds the renderer's pointer events (<c>zsr_pointer_event</c>) from what the WinUI view reads off a pointer. Pure:
/// the view only translates a <c>PointerPoint</c> into these arguments.
/// </summary>
public static class PointerMapping
{
    /// <summary>
    /// <paramref name="xDip"/>/<paramref name="yDip"/> are DIPs relative to the panel; <paramref name="scale"/> is the
    /// panel's composition scale, so the event carries physical pixels. A wheel turns into a horizontal wheel when
    /// <paramref name="horizontal"/>. <paramref name="button"/>: 0 left, 1 right, 2 middle.
    /// </summary>
    public static unsafe ZsrPointerEvent ToNative(PointerKind kind, PointerDeviceKind device, uint id, double xDip, double yDip,
        double scale, int button, bool shift, bool ctrl, bool alt, int wheelDelta, bool horizontal, ulong timestampUs)
    {
        int k = kind switch
        {
            PointerKind.Down => ZsrConst.PtrDown,
            PointerKind.Move => ZsrConst.PtrMove,
            PointerKind.Up => ZsrConst.PtrUp,
            PointerKind.Leave => ZsrConst.PtrLeave,
            PointerKind.Wheel => horizontal ? ZsrConst.PtrHWheel : ZsrConst.PtrWheel,
            PointerKind.Cancel => ZsrConst.PtrCancel,
            _ => throw new ArgumentOutOfRangeException(nameof(kind), kind, "unknown pointer kind"),
        };
        int d = device switch
        {
            PointerDeviceKind.Mouse => ZsrConst.DevMouse,
            PointerDeviceKind.Touch => ZsrConst.DevTouch,
            PointerDeviceKind.Pen => ZsrConst.DevPen,
            PointerDeviceKind.Touchpad => ZsrConst.DevTouchpad,
            _ => throw new ArgumentOutOfRangeException(nameof(device), device, "unknown pointer device"),
        };
        uint mods = (shift ? ZsrConst.ModShift : 0) | (ctrl ? ZsrConst.ModCtrl : 0) | (alt ? ZsrConst.ModAlt : 0);
        return new ZsrPointerEvent
        {
            StructSize = (uint)sizeof(ZsrPointerEvent),
            Kind = k,
            Device = d,
            PointerId = id,
            X = (float)(xDip * scale),
            Y = (float)(yDip * scale),
            Button = button,
            Modifiers = mods,
            WheelDelta = wheelDelta,
            TimeUs = (long)Math.Min(timestampUs, long.MaxValue),
        };
    }
}
