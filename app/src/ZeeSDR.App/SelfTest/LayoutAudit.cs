// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;
using Windows.Foundation;

namespace ZeeSDR.App.SelfTest;

/// <summary>
/// The layout audit of 5a P8 (200% text and the pseudo-locale): walks what is on screen and lists the elements that lose
/// text. Text is lost when a TextBlock trims without a tooltip showing the whole of it, clips (no wrapping and no
/// trimming, wider than its room), or sits past the window's edge outside a scroll viewer. Pure reading: it changes nothing.
/// </summary>
public static class LayoutAudit
{
    /// <summary>One line per offender, empty when the layout holds.</summary>
    public static IReadOnlyList<string> Run(FrameworkElement root)
    {
        ArgumentNullException.ThrowIfNull(root);
        var found = new List<string>();
        Walk(root, root, found, insideScroll: false);
        return found;
    }

    private static void Walk(DependencyObject node, FrameworkElement root, List<string> found, bool insideScroll)
    {
        if (node is UIElement { Visibility: not Visibility.Visible })
        {
            return;
        }

        if (node is FrameworkElement { Opacity: 0 })
        {
            return;
        }

        bool scroll = insideScroll || node is ScrollViewer or ListViewBase;
        if (node is TextBlock t && t.ActualWidth > 0 && t.ActualHeight > 0 && !IsHiddenProbe(t))
        {
            Check(t, root, found, scroll);
        }

        int n = VisualTreeHelper.GetChildrenCount(node);
        for (int i = 0; i < n; i++)
        {
            Walk(VisualTreeHelper.GetChild(node, i), root, found, scroll);
        }
    }

    /// <summary>The 1x1 live-region and statistics text blocks are not layout, and nor is a glyph.</summary>
    private static bool IsHiddenProbe(TextBlock t) =>
        t.Name == "PlaceholderTextContentPresenter" || // the hint in an empty box; the box has its own name, and a typed value is not hint text

        (t.ActualWidth <= 1.5 && t.ActualHeight <= 1.5) || !(t.Text ?? "").Any(char.IsLetterOrDigit); // a glyph (a combo box's chevron) is not text

    private static void Check(TextBlock t, FrameworkElement root, List<string> found, bool insideScroll)
    {
        string who = Describe(t);
        if (t.TextTrimming != TextTrimming.None && t.IsTextTrimmed && !HasTip(t))
        {
            found.Add($"{who}: text is trimmed and nothing shows the whole of it");
        }

        if (t.TextWrapping == TextWrapping.NoWrap && t.TextTrimming == TextTrimming.None && !string.IsNullOrEmpty(t.Text)
            && t.DesiredSize.Width > t.ActualWidth + 1.5 && !HasTip(t))
        {
            found.Add($"{who}: text is cut off ({t.DesiredSize.Width:0.#} DIP wanted, {t.ActualWidth:0.#} shown)");
        }

        if (t.DesiredSize.Height > t.ActualHeight + 1.5 && t.MaxLines == 0 && !insideScroll)
        {
            found.Add($"{who}: text is cut off vertically ({t.DesiredSize.Height:0.#} DIP wanted, {t.ActualHeight:0.#} shown)");
        }

        if (t.Name != "PlaceholderTextContentPresenter" && NearestControl(t) is { } owner && owner.ActualWidth > 0 && owner.ActualHeight > 0 && !HasTip(t))
        {
            Rect inside = t.TransformToVisual(owner).TransformBounds(new Rect(0, 0, t.ActualWidth, t.ActualHeight));
            if (inside.Bottom > owner.ActualHeight + 1.5 || inside.Right > owner.ActualWidth + 1.5)
            {
                found.Add($"{who}: sticks out of its {owner.GetType().Name} (text {inside.Right:0.#} x {inside.Bottom:0.#} DIP, control {owner.ActualWidth:0.#} x {owner.ActualHeight:0.#})");
            }
        }

        if (NearestScroller(t) is { } sv && sv.ActualWidth > 0)
        {
            double room = sv.ViewportWidth > 0 ? sv.ViewportWidth : sv.ActualWidth;
            Rect inside = t.TransformToVisual(sv).TransformBounds(new Rect(0, 0, t.ActualWidth, t.ActualHeight));
            if (inside.Right > room + 1.5)
            {
                found.Add($"{who}: sticks out of its panel on the right (text ends at {inside.Right:0.#} DIP, the panel shows {room:0.#})");
            }
        }

        if (!insideScroll && root.ActualWidth > 0)
        {
            Rect b = t.TransformToVisual(root).TransformBounds(new Rect(0, 0, t.ActualWidth, t.ActualHeight));
            if (b.Right > root.ActualWidth + 1)
            {
                found.Add($"{who}: ends at {b.Right:0.#} DIP, past the window's {root.ActualWidth:0.#}");
            }
        }
    }

    /// <summary>The control the text sits in (a button, a combo box, a text box): the part that has a size of its own.</summary>
    private static Control? NearestControl(DependencyObject t)
    {
        for (DependencyObject? p = VisualTreeHelper.GetParent(t); p is not null; p = VisualTreeHelper.GetParent(p))
        {
            if (p is Control c and (ButtonBase or ComboBox or TextBox or ToggleSwitch or NumberBox))
            {
                return c;
            }
        }

        return null;
    }

    /// <summary>The scroll viewer that scrolls only down: text beyond its right edge is out of reach.</summary>
    private static ScrollViewer? NearestScroller(DependencyObject t)
    {
        for (DependencyObject? p = VisualTreeHelper.GetParent(t); p is not null; p = VisualTreeHelper.GetParent(p))
        {
            if (p is ScrollViewer s)
            {
                return s.HorizontalScrollMode == ScrollMode.Disabled || s.HorizontalScrollBarVisibility == ScrollBarVisibility.Disabled ? s : null;
            }
        }

        return null;
    }

    private static bool HasTip(DependencyObject t)
    {
        DependencyObject? p = t;
        for (int i = 0; i < 4 && p is not null; i++)
        {
            if (ToolTipService.GetToolTip(p) is not null)
            {
                return true;
            }

            p = VisualTreeHelper.GetParent(p);
        }

        return false;
    }

    private static string Describe(TextBlock t)
    {
        string text = t.Text ?? "";
        if (text.Length > 40)
        {
            text = text[..40] + "...";
        }

        string name = string.IsNullOrEmpty(t.Name) ? "" : t.Name + " ";
        return $"TextBlock {name}\"{text}\"";
    }
}
