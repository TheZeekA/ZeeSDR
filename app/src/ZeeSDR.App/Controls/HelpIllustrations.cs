// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Animation;
using Microsoft.UI.Xaml.Shapes;
using ZeeSDR.App.Services;
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.App.Controls;

/// <summary>
/// The small pictures a help card shows (plan P3, §6.2). 1d has one: <c>Radio/bandwidth</c>, a passband narrowing over
/// three signals on a mini waterfall. Others are Phase 5 polish.
/// </summary>
public static class HelpIllustrations
{
    /// <summary>The width the passband animates between (DIP).</summary>
    public const double WideDip = 140, NarrowDip = 48;

    /// <summary>One full narrow-and-widen cycle.</summary>
    public static readonly TimeSpan Cycle = TimeSpan.FromSeconds(3);

    // Three signal humps on a 240×56 strip: the middle one inside the narrow passband, its neighbours only inside the wide one.
    private const string Humps =
        "M 0,52 L 50,52 C 60,52 62,30 70,30 C 78,30 80,52 90,52 L 100,52 C 110,52 112,10 120,10 C 128,10 130,52 140,52 " +
        "L 150,52 C 160,52 162,30 170,30 C 178,30 180,52 190,52 L 240,52";

    /// <summary>The illustration for <paramref name="id"/>, or null when it has none.</summary>
    public static UIElement? For(SettingId id) =>
        id.Owner == "Radio" && id.Key == "bandwidth" ? Bandwidth() : null;

    /// <summary>
    /// A 240×56 DIP strip on Night with three static humps and a Signal-cyan 30 % passband whose width goes 140 → 48 → 140
    /// DIP over 3 s, for ever; static (wide) when Windows' animations are off. The storyboard stops when the strip unloads.
    /// </summary>
    private static Grid Bandwidth()
    {
        var cyan = (Windows.UI.Color)Application.Current.Resources["ZsCyan"];
        var night = (Windows.UI.Color)Application.Current.Resources["ZsNight"];
        var root = new Grid
        {
            Width = 240,
            Height = 56,
            HorizontalAlignment = HorizontalAlignment.Left,
            Background = new SolidColorBrush(night),
            CornerRadius = new CornerRadius(4),
        };
        AutomationProperties.SetAccessibilityView(root, Microsoft.UI.Xaml.Automation.Peers.AccessibilityView.Raw);

        var canvas = new Canvas { Width = 240, Height = 56 };
        var humps = new Microsoft.UI.Xaml.Shapes.Path
        {
            Data = (Geometry)Microsoft.UI.Xaml.Markup.XamlBindingHelper.ConvertValue(typeof(Geometry), Humps),
            Stroke = new SolidColorBrush(Windows.UI.Color.FromArgb(0xFF, 0xFF, 0xF7, 0xED)),
            StrokeThickness = 1.5,
        };
        canvas.Children.Add(humps);
        root.Children.Add(canvas);

        var band = new Rectangle
        {
            Width = WideDip,
            Height = 56,
            HorizontalAlignment = HorizontalAlignment.Center,
            Fill = new SolidColorBrush(Windows.UI.Color.FromArgb(0x4D, cyan.R, cyan.G, cyan.B)),
        };
        root.Children.Add(band);

        if (!new Windows.UI.ViewManagement.UISettings().AnimationsEnabled)
        {
            return root; // static: the wide passband
        }

        var half = TimeSpan.FromTicks(Cycle.Ticks / 2);
        var anim = new DoubleAnimationUsingKeyFrames { EnableDependentAnimation = true };
        anim.KeyFrames.Add(new LinearDoubleKeyFrame { KeyTime = KeyTime.FromTimeSpan(TimeSpan.Zero), Value = WideDip });
        anim.KeyFrames.Add(new EasingDoubleKeyFrame { KeyTime = KeyTime.FromTimeSpan(half), Value = NarrowDip, EasingFunction = new SineEase { EasingMode = EasingMode.EaseInOut } });
        anim.KeyFrames.Add(new EasingDoubleKeyFrame { KeyTime = KeyTime.FromTimeSpan(Cycle), Value = WideDip, EasingFunction = new SineEase { EasingMode = EasingMode.EaseInOut } });
        Storyboard.SetTarget(anim, band);
        Storyboard.SetTargetProperty(anim, "Width");
        var story = new Storyboard { RepeatBehavior = RepeatBehavior.Forever };
        story.Children.Add(anim);

        root.Loaded += (_, _) =>
        {
            if (!UiLifetime.IsClosed)
            {
                story.Begin();
            }
        };
        root.Unloaded += (_, _) =>
        {
            if (!UiLifetime.IsClosed)
            {
                story.Stop();
            }
        };
        return root;
    }
}
