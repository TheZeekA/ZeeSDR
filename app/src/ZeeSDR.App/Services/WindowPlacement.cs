// SPDX-License-Identifier: GPL-3.0-or-later
using System.Runtime.InteropServices;
using Microsoft.UI.Windowing;
using Windows.Graphics;
using ZeeSDR.Shell.Storage;

namespace ZeeSDR.App.Services;

/// <summary>
/// Restores and records the main window's position and size (<see cref="AppSettings.Window"/>, in device-independent
/// pixels). A restored rectangle is fitted to the work area of the display it overlaps most (the primary one when it
/// overlaps none), so a window saved on a monitor that is gone comes back visible. The minimum size is 800 x 500 DIP.
/// UI thread only.
/// </summary>
public sealed class WindowPlacement
{
    public const double MinWidthDip = 800;
    public const double MinHeightDip = 500;
    private const double DefaultWidthDip = 1280;
    private const double DefaultHeightDip = 800;

    private readonly AppWindow window;
    private readonly nint hwnd;
    private RectInt32 lastNormal;
    private bool haveNormal;

    public WindowPlacement(AppWindow window, nint hwnd)
    {
        this.window = window ?? throw new ArgumentNullException(nameof(window));
        this.hwnd = hwnd;
        window.Changed += OnChanged;
    }

    /// <summary>Pixels per DIP of the window's monitor.</summary>
    public double Scale
    {
        get
        {
            uint dpi = GetDpiForWindow(hwnd);
            return dpi == 0 ? 1.0 : dpi / 96.0;
        }
    }

    /// <summary>Sets the minimum size, then the saved placement (or a centred default), then maximises if it was.</summary>
    public void Restore(WindowPlacementData? saved)
    {
        double scale = Scale;
        if (window.Presenter is OverlappedPresenter op)
        {
            op.PreferredMinimumWidth = (int)Math.Ceiling(MinWidthDip * scale);
            op.PreferredMinimumHeight = (int)Math.Ceiling(MinHeightDip * scale);
        }

        RectInt32 wanted;
        if (saved is null)
        {
            RectInt32 work = DisplayArea.Primary.WorkArea;
            int w = Math.Min(Px(DefaultWidthDip, scale), work.Width);
            int h = Math.Min(Px(DefaultHeightDip, scale), work.Height);
            wanted = new RectInt32(work.X + ((work.Width - w) / 2), work.Y + ((work.Height - h) / 2), w, h);
        }
        else
        {
            wanted = new RectInt32(Px(saved.X, scale), Px(saved.Y, scale), Px(saved.Width, scale), Px(saved.Height, scale));
        }

        RectInt32 fitted = Fit(wanted, WorkAreas(), DisplayArea.Primary.WorkArea, Px(MinWidthDip, scale), Px(MinHeightDip, scale));
        window.MoveAndResize(fitted);
        lastNormal = fitted;
        haveNormal = true;
        if (saved?.Maximized == true && window.Presenter is OverlappedPresenter p)
        {
            p.Maximize();
        }
    }

    /// <summary>The placement to save: the last normal (not minimised or maximised) bounds, in DIP, and whether it is maximised.</summary>
    public WindowPlacementData Capture()
    {
        bool maximized = window.Presenter is OverlappedPresenter { State: OverlappedPresenterState.Maximized };
        RectInt32 r = haveNormal ? lastNormal : new RectInt32(window.Position.X, window.Position.Y, window.Size.Width, window.Size.Height);
        double scale = Scale;
        return new WindowPlacementData(r.X / scale, r.Y / scale, r.Width / scale, r.Height / scale, maximized);
    }

    /// <summary>
    /// Fits <paramref name="wanted"/> inside the work area it overlaps most (or <paramref name="fallback"/>): no larger than
    /// that area, no smaller than the minimum (unless the area itself is smaller), and moved inside it.
    /// </summary>
    internal static RectInt32 Fit(RectInt32 wanted, IReadOnlyList<RectInt32> areas, RectInt32 fallback, int minW, int minH)
    {
        RectInt32 area = fallback;
        long best = 0;
        for (int i = 0; i < areas.Count; i++)
        {
            long overlap = Overlap(wanted, areas[i]);
            if (overlap > best)
            {
                best = overlap;
                area = areas[i];
            }
        }

        int w = Math.Min(Math.Max(wanted.Width, minW), area.Width);
        int h = Math.Min(Math.Max(wanted.Height, minH), area.Height);
        int x = Math.Clamp(wanted.X, area.X, area.X + area.Width - w);
        int y = Math.Clamp(wanted.Y, area.Y, area.Y + area.Height - h);
        return new RectInt32(x, y, w, h);
    }

    private static long Overlap(RectInt32 a, RectInt32 b)
    {
        long w = Math.Min((long)a.X + a.Width, (long)b.X + b.Width) - Math.Max(a.X, b.X);
        long h = Math.Min((long)a.Y + a.Height, (long)b.Y + b.Height) - Math.Max(a.Y, b.Y);
        return w > 0 && h > 0 ? w * h : 0;
    }

    private static int Px(double dip, double scale) =>
        double.IsFinite(dip) ? (int)Math.Round(Math.Clamp(dip * scale, -1e7, 1e7)) : 0;

    /// <summary>Every display's work area. Indexed with Count/[i]: enumerating the WinRT list fails (spike pitfall 4).</summary>
    private static List<RectInt32> WorkAreas()
    {
        var list = new List<RectInt32>();
        IReadOnlyList<DisplayArea> all = DisplayArea.FindAll();
        for (int i = 0; i < all.Count; i++)
        {
            list.Add(all[i].WorkArea);
        }

        return list;
    }

    private void OnChanged(AppWindow sender, AppWindowChangedEventArgs args)
    {
        if ((args.DidPositionChange || args.DidSizeChange || args.DidPresenterChange)
            && sender.Presenter is OverlappedPresenter { State: OverlappedPresenterState.Restored } && sender.IsVisible)
        {
            lastNormal = new RectInt32(sender.Position.X, sender.Position.Y, sender.Size.Width, sender.Size.Height);
            haveNormal = true;
        }
    }

    [DllImport("user32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static extern uint GetDpiForWindow(nint hwnd);
}
