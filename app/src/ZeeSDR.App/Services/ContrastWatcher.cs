// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Runtime.InteropServices;
using Microsoft.UI.Dispatching;
using Windows.UI.ViewManagement;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.App.Services;

/// <summary>
/// Windows high contrast (5a P8): whether it is on and the system's colours, raising <see cref="Changed"/> on the UI
/// thread when the user switches a high-contrast theme on, off or to another. <c>--high-contrast-test</c> stands in for
/// the setting (the renderer mapping only; the XAML brand dictionaries follow the real setting).
/// </summary>
public sealed class ContrastWatcher
{
    private const int ColorWindow = 5, ColorWindowText = 8, ColorHighlight = 13, ColorHotlight = 26;

    private readonly AccessibilitySettings settings = new();
    private readonly UISettings colourSettings = new();
    private string lastState;
    private readonly DispatcherQueue ui;
    private readonly bool forced;
    private bool disposed;

    public ContrastWatcher(DispatcherQueue ui, bool forceForTest)
    {
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        forced = forceForTest;
        lastState = State();
        // HighContrastChanged is refused to an unpackaged app on some systems (0x80070490); ColorValuesChanged also fires when a
        // high-contrast theme starts, stops or changes, so listen to both and raise Changed only when the state really differs.
        try
        {
            settings.HighContrastChanged += OnChanged;
        }
        catch (COMException)
        {
            // the colour listener below carries it
        }

        colourSettings.ColorValuesChanged += OnColours;
    }

    /// <summary>Raised on the UI thread after the system's high-contrast state or scheme changed.</summary>
    public event Action? Changed;

    /// <summary>True while Windows high contrast is on, or <c>--high-contrast-test</c> was given.</summary>
    public bool IsHighContrast => forced || SystemHighContrast;

    /// <summary>The colours to map onto the renderer; null when high contrast is off.</summary>
    public HcColors? Colors => !IsHighContrast ? null : SystemHighContrast ? SystemColors() : HcColors.TestBlack;

    /// <summary>True only when Windows itself is in a high-contrast theme.</summary>
    public static bool SystemHighContrast
    {
        get
        {
            try
            {
                return new AccessibilitySettings().HighContrast;
            }
            catch (Exception e) when (e is COMException or InvalidOperationException)
            {
                return false;
            }
        }
    }

    /// <summary>The system colours now in force (read from the system each time, so a theme switch shows).</summary>
    public static HcColors SystemColors() =>
        new(Hex(GetSysColor(ColorWindow)), Hex(GetSysColor(ColorWindowText)), Hex(GetSysColor(ColorHighlight)), Hex(GetSysColor(ColorHotlight)));

    /// <summary>A <c>#RRGGBB</c> text as a colour (opaque); black for anything unreadable.</summary>
    public static Windows.UI.Color ToColor(string hex)
    {
        if (hex is { Length: 7 } && hex[0] == '#'
            && int.TryParse(hex.AsSpan(1), NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out int v))
        {
            return Windows.UI.Color.FromArgb(0xFF, (byte)(v >> 16), (byte)(v >> 8), (byte)v);
        }

        return Windows.UI.Color.FromArgb(0xFF, 0, 0, 0);
    }

    public void Stop()
    {
        if (!disposed)
        {
            disposed = true;
            colourSettings.ColorValuesChanged -= OnColours;
            try
            {
                settings.HighContrastChanged -= OnChanged;
            }
            catch (COMException)
            {
                // never subscribed
            }
        }
    }

    /// <summary>A Win32 COLORREF (0x00BBGGRR) as <c>#RRGGBB</c>.</summary>
    internal static string Hex(uint colorRef) =>
        string.Create(CultureInfo.InvariantCulture, $"#{colorRef & 0xFF:X2}{colorRef >> 8 & 0xFF:X2}{colorRef >> 16 & 0xFF:X2}");

    private void OnColours(UISettings sender, object args) => Raise();

    private static string State()
    {
        if (!SystemHighContrast)
        {
            return "off";
        }

        HcColors c = SystemColors();
        return string.Join(',', c.Window, c.WindowText, c.Highlight, c.HotTrack);
    }

    private void OnChanged(AccessibilitySettings sender, object args) => Raise();

    private void Raise()
    {
        // Raised on a thread-pool thread.
        if (!disposed)
        {
            ui.TryEnqueue(() =>
            {
                if (!disposed && !UiLifetime.IsClosed && State() is { } now && now != lastState)
                {
                    lastState = now;
                    Changed?.Invoke();
                }
            });
        }
    }

    [DllImport("user32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static extern uint GetSysColor(int index);
}
