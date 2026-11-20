// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;

namespace ZeeSDR.App.Accessibility;

/// <summary>
/// F6 and Shift+F6 (5a P8): move the keyboard focus from one region of the window to the next (the toolbar, the settings
/// panel, the waterfall, the decoder output pane, the status bar) and wrap round. A region that isn't shown (the panel
/// when closed, the output pane while no decoder is on) is skipped. Each region remembers what had the focus in it and
/// gives it back; the first time it is the region's first focusable element. UI thread only.
/// </summary>
public sealed class RegionNavigator
{
    private readonly Region[] regions;
    private readonly Func<XamlRoot?> root;

    /// <summary><paramref name="regions"/> in F6 order, as (element, the element to focus first or null for its first focusable).</summary>
    public RegionNavigator(Func<XamlRoot?> root, IEnumerable<(FrameworkElement Element, Func<UIElement?>? First)> regions)
    {
        this.root = root ?? throw new ArgumentNullException(nameof(root));
        this.regions = [.. regions.Select(r => new Region(r.Element, r.First))];
        foreach (Region r in this.regions)
        {
            Region captured = r;
            r.Element.GotFocus += (_, e) => captured.Last = e.OriginalSource as UIElement;
        }
    }

    /// <summary>The regions that are on screen now, in order.</summary>
    public IReadOnlyList<FrameworkElement> Shown => [.. regions.Where(IsShown).Select(r => r.Element)];

    /// <summary>The element of the region the focus is in now, or null when it is in none.</summary>
    public FrameworkElement? Current => CurrentIndex(regions.Where(IsShown).ToArray()) is { } i ? regions.Where(IsShown).ElementAt(i).Element : null;

    /// <summary>Moves to the next region (or the previous when <paramref name="back"/>). False when there was none to go to.</summary>
    public bool Move(bool back)
    {
        Region[] shown = [.. regions.Where(IsShown)];
        if (shown.Length == 0)
        {
            return false;
        }

        int at = CurrentIndex(shown) ?? (back ? 0 : -1); // not in a region yet: the first (or the last, backwards)
        for (int step = 1; step <= shown.Length; step++)
        {
            int next = (((at + (back ? -step : step)) % shown.Length) + shown.Length) % shown.Length;
            if (Focus(shown[next]))
            {
                return true;
            }
        }

        return false;
    }

    private int? CurrentIndex(Region[] shown)
    {
        if (root() is not { } xr || FocusManager.GetFocusedElement(xr) is not DependencyObject focused)
        {
            return null;
        }

        for (DependencyObject? p = focused; p is not null; p = VisualTreeHelper.GetParent(p))
        {
            for (int i = 0; i < shown.Length; i++)
            {
                if (ReferenceEquals(shown[i].Element, p))
                {
                    return i;
                }
            }
        }

        return null;
    }

    private static bool IsShown(Region r)
    {
        for (DependencyObject? p = r.Element; p is not null; p = VisualTreeHelper.GetParent(p))
        {
            if (p is UIElement { Visibility: not Visibility.Visible })
            {
                return false;
            }
        }

        return r.Element.IsLoaded && r.Element.ActualWidth > 0 && r.Element.ActualHeight > 0;
    }

    private static bool Focus(Region r)
    {
        if (r.Last is { IsHitTestVisible: true } last && IsUsable(last, r.Element) && last.Focus(FocusState.Keyboard))
        {
            return true;
        }

        if (r.First?.Invoke() is { } first && first.Focus(FocusState.Keyboard))
        {
            return true;
        }

        return FocusManager.FindFirstFocusableElement(r.Element) is UIElement el && el.Focus(FocusState.Keyboard);
    }

    /// <summary>Still in the region, on screen and enabled.</summary>
    private static bool IsUsable(UIElement e, FrameworkElement region)
    {
        if (e is Control { IsEnabled: false } || e is FrameworkElement { IsLoaded: false })
        {
            return false;
        }

        for (DependencyObject? p = e; p is not null; p = VisualTreeHelper.GetParent(p))
        {
            if (p is UIElement { Visibility: not Visibility.Visible })
            {
                return false;
            }

            if (ReferenceEquals(p, region))
            {
                return true;
            }
        }

        return false; // detached from the region (a recycled row)
    }

    private sealed class Region(FrameworkElement element, Func<UIElement?>? first)
    {
        public FrameworkElement Element { get; } = element;

        public Func<UIElement?>? First { get; } = first;

        public UIElement? Last { get; set; }
    }
}
