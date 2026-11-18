// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Input;
using Microsoft.UI.Xaml.Controls;
using ZeeSDR.Native.Interop;

namespace ZeeSDR.App.Controls;

/// <summary>The SwapChainPanel the renderer presents into; it shows the pointer shape the renderer asks for.</summary>
public sealed partial class WaterfallPanel : SwapChainPanel
{
    private int shown = -1;

    /// <summary>Shows the renderer's <c>zsr_cursor</c> (an unknown value shows the arrow).</summary>
    public void SetCursor(int zsrCursor)
    {
        if (zsrCursor == shown)
        {
            return;
        }

        shown = zsrCursor;
        InputSystemCursorShape shape = zsrCursor switch
        {
            ZsrConst.CursorCross => InputSystemCursorShape.Cross,
            ZsrConst.CursorSizeWe => InputSystemCursorShape.SizeWestEast,
            ZsrConst.CursorSizeNs => InputSystemCursorShape.SizeNorthSouth,
            ZsrConst.CursorHand => InputSystemCursorShape.Hand,
            ZsrConst.CursorGrab => InputSystemCursorShape.SizeAll,
            _ => InputSystemCursorShape.Arrow,
        };
        ProtectedCursor = InputSystemCursor.Create(shape);
    }
}
