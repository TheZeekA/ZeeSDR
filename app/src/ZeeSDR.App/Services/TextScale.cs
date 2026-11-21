// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;

namespace ZeeSDR.App.Services;

/// <summary>
/// Stands in for Windows "Text size" under <c>--text-scale</c> (5a P8, test only): scales the WinUI type-ramp styles, the
/// control font-size resource and the app's <c>Zs*FontSize</c> resources, and the implicit TextBlock size. Real Windows
/// text scaling is applied by WinUI itself; this makes the same layouts reachable by automation, which cannot change the
/// system setting. Call once, after the application's resources exist and before any window is created.
/// </summary>
public static class TextScale
{
    /// <summary>The font-size keys of Brand.xaml.</summary>
    public static readonly string[] SizeKeys =
    [
        "ZsCaptionFontSize", "ZsSmallFontSize", "ZsBodyFontSize", "ZsSubtitleFontSize", "ZsTitleFontSize", "ZsDisplayFontSize",
    ];

    private static readonly string[] StyleKeys =
    [
        "DefaultTextBlockStyle", "BaseTextBlockStyle", "BodyTextBlockStyle", "BodyStrongTextBlockStyle", "CaptionTextBlockStyle",
        "SubtitleTextBlockStyle", "TitleTextBlockStyle", "TitleLargeTextBlockStyle", "DisplayTextBlockStyle",
    ];

    /// <summary>The factor applied (1 when none).</summary>
    public static double Factor { get; private set; } = 1;

    /// <summary>
    /// The text scale in force: the larger of Windows "Text size" (which WinUI applies itself) and <c>--text-scale</c>. Layout that
    /// needs room (a label beside its control) switches to a roomier form from 1.5.
    /// </summary>
    public static double Effective
    {
        get
        {
            double system = 1;
            try
            {
                system = new Windows.UI.ViewManagement.UISettings().TextScaleFactor;
            }
            catch (System.Runtime.InteropServices.COMException)
            {
                // keep 1
            }

            return Math.Max(Factor, double.IsFinite(system) && system >= 1 ? system : 1);
        }
    }

    /// <summary>True when the text is large enough that rows and dialogs use their roomy layout.</summary>
    public static bool IsLarge => Effective >= 1.5;

    public static double Caption => Size("ZsCaptionFontSize");

    public static double Small => Size("ZsSmallFontSize");

    public static double Body => Size("ZsBodyFontSize");

    /// <summary>The current value of a <c>Zs*FontSize</c> resource (scaled), or 14 when the resource is missing.</summary>
    public static double Size(string key) =>
        Application.Current?.Resources.TryGetValue(key, out object? v) == true && v is double d ? d : 14;

    /// <summary>Applies <paramref name="factor"/> (1.0 to 2.25) once.</summary>
    public static void Apply(double factor, ResourceDictionary resources)
    {
        ArgumentNullException.ThrowIfNull(resources);
        if (!(factor > 1) || Factor != 1)
        {
            return;
        }

        Factor = factor;
        ResourceDictionary r = resources;
        foreach (string key in SizeKeys)
        {
            if (r.TryGetValue(key, out object? v) && v is double d)
            {
                r[key] = d * factor;
            }
        }

        if (r.TryGetValue("ControlContentThemeFontSize", out object? c) && c is double cd)
        {
            r["ControlContentThemeFontSize"] = cd * factor;
        }

        var memo = new Dictionary<Style, Style>();
        foreach (string key in StyleKeys)
        {
            if (r.TryGetValue(key, out object? s) && s is Style style)
            {
                r[key] = Scaled(style, factor, memo);
            }
        }

        // Plain TextBlocks (no style, no size) follow the body size.
        var implicitStyle = new Style(typeof(TextBlock));
        implicitStyle.Setters.Add(new Setter(TextBlock.FontSizeProperty, r.TryGetValue("ZsBodyFontSize", out object? body) && body is double bd ? bd : 14));
        r[typeof(TextBlock)] = implicitStyle;
    }

    private static Style Scaled(Style source, double factor, Dictionary<Style, Style> memo)
    {
        if (memo.TryGetValue(source, out Style? done))
        {
            return done;
        }

        var copy = new Style(source.TargetType);
        memo[source] = copy;
        if (source.BasedOn is { } basedOn)
        {
            copy.BasedOn = Scaled(basedOn, factor, memo);
        }

        foreach (SetterBase sb in source.Setters)
        {
            if (sb is Setter s)
            {
                object? value = s.Value;
                if (s.Property == TextBlock.FontSizeProperty && value is double d)
                {
                    value = d * factor;
                }

                copy.Setters.Add(new Setter(s.Property, value));
            }
        }

        return copy;
    }
}
