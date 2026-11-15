// THROWAWAY spike (Task 14). Window built in code: toolbar + SwapChainPanel hosting spike_render.dll.
using System;
using System.Linq;
using System.Runtime.InteropServices;
using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;
using Windows.Foundation;
using Windows.Graphics;
using WinRT;

namespace SpikeApp;

public sealed class MainWindow : Window
{
    public static readonly string[] PaletteNames = { "Aurora", "Grayscale", "Ember" };

    public readonly SwapChainPanel Panel;
    public readonly StackPanel Toolbar;
    public readonly TextBlock Overlay;
    public readonly IntPtr Hwnd;
    public bool Attached { get; private set; }
    public int AttachHr { get; private set; }
    public int PaletteId { get; private set; }
    public int SizeChangedEvents, ScaleChangedEvents;

    private readonly Button _paletteBtn;
    private readonly ToggleButton _syncBtn;
    private readonly DispatcherTimer _timer;
    private readonly bool _measure;
    private DateTime _windowStart = DateTime.UtcNow;
    private string _lastWindow = "(first 10 s window pending)";

    public MainWindow(bool measure)
    {
        _measure = measure;
        Title = "ZeeSDR swapchain spike (throwaway)";
        Hwnd = WinRT.Interop.WindowNative.GetWindowHandle(this);

        _paletteBtn = new Button { Content = "Palette: Aurora" };
        _paletteBtn.Click += (_, _) => SetPalette((PaletteId + 1) % PaletteNames.Length);
        var flyoutBtn = new Button { Content = "Show flyout over panel" };
        flyoutBtn.Click += (_, _) => ShowTestFlyout();
        _syncBtn = new ToggleButton { Content = "Sync resize", IsChecked = true };
        _syncBtn.Click += (_, _) => Native.sr_set_sync_resize(_syncBtn.IsChecked == true ? 1 : 0);
        Toolbar = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, Padding = new Thickness(8) };
        Toolbar.Children.Add(_paletteBtn);
        Toolbar.Children.Add(flyoutBtn);
        Toolbar.Children.Add(_syncBtn);
        Toolbar.Children.Add(new TextBlock { Text = "Hover the waterfall for a tooltip.", VerticalAlignment = VerticalAlignment.Center });

        // Magenta backdrop behind the panel (SwapChainPanel.Background throws "not supported"): anything
        // not covered by the swap chain shows up unmistakably
        // (used by the automated resize check).
        Panel = new SwapChainPanel();
        Overlay = new TextBlock
        {
            FontFamily = new FontFamily("Consolas"), FontSize = 13, Foreground = new SolidColorBrush(Colors.White),
        };
        // XAML child of the SwapChainPanel: rendered above the swap chain by the compositor.
        Panel.Children.Add(new Border
        {
            Background = new SolidColorBrush(Windows.UI.Color.FromArgb(160, 0, 0, 0)),
            Padding = new Thickness(6), Margin = new Thickness(8),
            HorizontalAlignment = HorizontalAlignment.Left, VerticalAlignment = VerticalAlignment.Top,
            Child = Overlay,
        });
        ToolTipService.SetToolTip(Panel, "WinUI tooltip over the swap chain (airspace check)");

        var root = new Grid();
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
        var host = new Grid { Background = new SolidColorBrush(Windows.UI.Color.FromArgb(255, 255, 0, 255)) };
        host.Children.Add(Panel);
        Grid.SetRow(host, 1);
        root.Children.Add(Toolbar);
        root.Children.Add(host);
        Content = root;

        Panel.Loaded += (_, _) => Attach();
        Panel.SizeChanged += (_, _) => { SizeChangedEvents++; Resize(); };
        Panel.CompositionScaleChanged += (_, _) => { ScaleChangedEvents++; Resize(); };
        Closed += (_, _) => Detach();

        AppWindow.ResizeClient(new SizeInt32(1600, 1000));

        _timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(250) };
        _timer.Tick += (_, _) => UpdateOverlay();
        _timer.Start();
    }

    public (int w, int h, float scale) PanelPhysical()
    {
        float s = Panel.CompositionScaleX;
        return ((int)Math.Round(Panel.ActualWidth * s), (int)Math.Round(Panel.ActualHeight * s), s);
    }

    private void Attach()
    {
        if (Attached) return;
        var (w, h, s) = PanelPhysical();
        // Interop choice: C# QIs the panel's IInspectable for ISwapChainPanelNative and hands the raw
        // pointer to native. (Native QIs again defensively, so passing the IInspectable would also work.)
        IntPtr insp = ((IWinRTObject)Panel).NativeObject.ThisPtr;
        int qhr = Marshal.QueryInterface(insp, in Native.IID_ISwapChainPanelNative, out IntPtr native);
        if (qhr != 0) { AttachHr = qhr; Overlay.Text = $"QI ISwapChainPanelNative failed 0x{qhr:X8}"; return; }
        AttachHr = Native.sr_attach(native, w, h, s);
        Marshal.Release(native);  // native side holds its own reference
        Attached = AttachHr == 0;
        if (!Attached) Overlay.Text = $"sr_attach failed 0x{AttachHr:X8}";
        Native.sr_reset_stats();
        _windowStart = DateTime.UtcNow;
    }

    private void Resize()
    {
        if (!Attached) return;
        var (w, h, s) = PanelPhysical();
        if (w > 0 && h > 0) Native.sr_resize(w, h, s);
    }

    public void Detach()
    {
        if (!Attached) return;
        Attached = false;
        _timer.Stop();
        Native.sr_detach();
    }

    public void SetPalette(int id)
    {
        PaletteId = id;
        Native.sr_set_palette(id);
        _paletteBtn.Content = $"Palette: {PaletteNames[id]}";
    }

    public Flyout ShowTestFlyout()
    {
        // Solid, saturated content so a screen grab can find it unambiguously.
        var f = new Flyout
        {
            Content = new Border
            {
                Width = 320, Height = 160, Background = new SolidColorBrush(Windows.UI.Color.FromArgb(255, 0, 255, 0)),
                Child = new TextBlock
                {
                    Text = "Flyout over SwapChainPanel", Foreground = new SolidColorBrush(Colors.Black),
                    HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center,
                },
            },
        };
        f.ShowAt(Panel, new FlyoutShowOptions { Position = new Point(300, 200), Placement = FlyoutPlacementMode.Auto });
        return f;
    }

    private void UpdateOverlay()
    {
        if (!Attached) return;
        var st = Native.Stats();
        if (!_measure && (DateTime.UtcNow - _windowStart).TotalSeconds >= 10)
        {
            _lastWindow = Describe(st);
            Native.sr_reset_stats();
            _windowStart = DateTime.UtcNow;
        }
        double fps = st.wallSec > 0 ? st.frames / st.wallSec : 0;
        Overlay.Text =
            $"live   {fps,6:F1} fps  p50 {st.p50Ms:F2}  p99 {st.p99Ms:F2} ms  refresh {st.refreshMs:F2} ms  rt-CPU {st.cpuPct:F1}%\n" +
            $"last10s {_lastWindow}\n" +
            $"bb {st.bbW}x{st.bbH} @ {st.scale:F2}  palette {PaletteNames[Math.Clamp(st.paletteId, 0, 2)]}  resizes {st.resizes}  " +
            $"devRemoved {st.deviceRemoved}  presentErr {st.presentErrors}  fftRows {st.fftRows}";
    }

    public static string Describe(SrStats st) =>
        $"p50 {st.p50Ms:F2} p99 {st.p99Ms:F2} max {st.maxMs:F2} ms  late(>1.5x) {st.lateFrames}/{st.frames}  rt-CPU {st.cpuPct:F2}%";
}
