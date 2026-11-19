// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Input;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Windows.Graphics;

namespace ZeeSDR.App.Services;

/// <summary>
/// The title bar's click-through areas (plan P12). The whole title-bar row is the window's caption
/// (<c>SetTitleBar(TitleBar)</c>), so the window drags by every empty pixel, the gaps and the brand included; each visible
/// interactive toolbar control is a <see cref="NonClientRegionKind.Passthrough"/> rect so it still takes clicks. While the
/// Ctrl+K palette is open the whole row (left of the caption buttons) passes through, so a title-bar click reaches the
/// palette's smoke layer and closes it. While the wizard overlay or a dialog is open the rects stay as they are, so an
/// exposed title-bar gap stays a drag area (accepted, R27). UI thread only.
/// </summary>
public sealed class TitleBarRegions
{
    private readonly AppWindow window;
    private readonly FrameworkElement titleBar;
    private readonly Func<IEnumerable<FrameworkElement>> interactive;
    private readonly Func<bool> paletteOpen;
    private RectInt32[] last = [];

    public TitleBarRegions(AppWindow w, FrameworkElement titleBar, Func<IEnumerable<FrameworkElement>> interactive, Func<bool> paletteOpen)
    {
        window = w ?? throw new ArgumentNullException(nameof(w));
        this.titleBar = titleBar ?? throw new ArgumentNullException(nameof(titleBar));
        this.interactive = interactive ?? throw new ArgumentNullException(nameof(interactive));
        this.paletteOpen = paletteOpen ?? throw new ArgumentNullException(nameof(paletteOpen));
    }

    /// <summary>The passthrough rects last set (or last refused), in physical client pixels (the self-test checks them).</summary>
    public IReadOnlyList<RectInt32> LastPassthrough => last;

    /// <summary>Where a failure to set the regions is reported.</summary>
    public Action<string>? Log { get; set; }

    /// <summary>
    /// Sets the passthrough rects for what is on screen now: each visible interactive control's bounds, or the whole row
    /// while the palette is open. Does nothing when nothing changed, before the title bar is laid out, or once the window
    /// has closed. A failure is logged once for each distinct set of rects, not retried on every layout pass.
    /// </summary>
    public void Update()
    {
        if (UiLifetime.IsClosed || titleBar.XamlRoot is not { } root || titleBar.ActualWidth <= 0 || root.Content is not UIElement content)
        {
            return;
        }

        double scale = root.RasterizationScale > 0 ? root.RasterizationScale : 1;
        RectInt32[] rects;
        if (paletteOpen())
        {
            Windows.Foundation.Rect row = titleBar.TransformToVisual(content).TransformBounds(new Windows.Foundation.Rect(0, 0, titleBar.ActualWidth, titleBar.ActualHeight));
            int right = Math.Max(0, window.ClientSize.Width - window.TitleBar.RightInset);
            RectInt32 r = ToPixels(row, scale);
            rects = [new RectInt32(r.X, r.Y, Math.Max(0, Math.Min(r.X + r.Width, right) - r.X), r.Height)];
        }
        else
        {
            var list = new List<RectInt32>();
            foreach (FrameworkElement e in interactive())
            {
                if (e.Visibility != Visibility.Visible || e.ActualWidth <= 0 || e.ActualHeight <= 0)
                {
                    continue;
                }

                Windows.Foundation.Rect b = e.TransformToVisual(content).TransformBounds(new Windows.Foundation.Rect(0, 0, e.ActualWidth, e.ActualHeight));
                list.Add(ToPixels(b, scale));
            }

            rects = [.. list];
        }

        if (rects.AsSpan().SequenceEqual(last))
        {
            return;
        }

        // Recorded first: if Windows refuses these rects, the same rects aren't tried (and logged) again on every layout
        // pass; the next different set is.
        last = rects;
        try
        {
            InputNonClientPointerSource.GetForWindowId(window.Id).SetRegionRects(NonClientRegionKind.Passthrough, rects);
        }
        catch (Exception e) when (e is ArgumentException or InvalidOperationException or System.Runtime.InteropServices.COMException)
        {
            Log?.Invoke("title bar: couldn't set the click-through areas: " + e.Message);
        }
    }

    /// <summary>A DIP rect as whole physical pixels, rounded outwards.</summary>
    private static RectInt32 ToPixels(Windows.Foundation.Rect r, double scale)
    {
        int left = (int)Math.Floor(r.X * scale);
        int top = (int)Math.Floor(r.Y * scale);
        int right = (int)Math.Ceiling((r.X + r.Width) * scale);
        int bottom = (int)Math.Ceiling((r.Y + r.Height) * scale);
        return new RectInt32(left, top, right - left, bottom - top);
    }
}
