// SPDX-License-Identifier: GPL-3.0-or-later
using System.Reflection;
using Microsoft.UI;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Windows.UI;
using ZeeSDR.Native.Interop;

namespace ZeeSDR.App.Views;

/// <summary>The About dialog (palette action "About ZeeSDR"). UI thread only.</summary>
public sealed partial class AboutDialog : ContentDialog
{
    public AboutDialog()
    {
        InitializeComponent();
        string version = Version();
        VersionText.Text = "Version " + version;
        AbiText.Text = $"Radio engine ABI {Abi(NativeVersions.EngineAbi)} · Waterfall renderer ABI {Abi(NativeVersions.RendererAbi)}";
        ActualThemeChanged += (_, _) => ApplyWordmarkTheme();
        Loaded += (_, _) => ApplyWordmarkTheme();
        ApplyWordmarkTheme();
    }

    /// <summary>The app's <c>AssemblyInformationalVersion</c>, without the build metadata after <c>+</c>.</summary>
    public static string Version()
    {
        string v = typeof(AboutDialog).Assembly.GetCustomAttribute<AssemblyInformationalVersionAttribute>()?.InformationalVersion
            ?? typeof(AboutDialog).Assembly.GetName().Version?.ToString() ?? "unknown";
        int plus = v.IndexOf('+', StringComparison.Ordinal);
        return plus > 0 ? v[..plus] : v;
    }

    /// <summary>An ABI version, or "unknown" (exempt from the engine worker: these two calls take no lock).</summary>
    private static string Abi(Func<uint> read)
    {
        try
        {
            return read().ToString(System.Globalization.CultureInfo.InvariantCulture);
        }
        catch (Exception e) when (e is DllNotFoundException or EntryPointNotFoundException or BadImageFormatException)
        {
            return "unknown";
        }
    }

    /// <summary>The wordmark as the brand files draw it: on Night with warm white in dark, on white with Night in light.</summary>
    private void ApplyWordmarkTheme()
    {
        bool light = ActualTheme == ElementTheme.Light;
        var night = (Color)Application.Current.Resources["ZsNight"];
        var warm = (Color)Application.Current.Resources["ZsWarmWhite"];
        Wordmark.Background = new SolidColorBrush(light ? Colors.White : night);
        Zee.Foreground = new SolidColorBrush(light ? night : warm);
        Tagline.Foreground = new SolidColorBrush(light ? Color.FromArgb(0xFF, 0x47, 0x55, 0x69) : Color.FromArgb(0xFF, 0x94, 0xA3, 0xB8));
    }
}
