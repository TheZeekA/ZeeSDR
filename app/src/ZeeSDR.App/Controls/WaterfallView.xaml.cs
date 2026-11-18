// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Input;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Windows.System;
using Windows.UI.Core;
using WinRT;
using ZeeSDR.App.Composition;
using ZeeSDR.Native.Interop;
using ZeeSDR.Native.Render;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.ViewModels;
using DispatcherQueueTimer = Microsoft.UI.Dispatching.DispatcherQueueTimer;

namespace ZeeSDR.App.Controls;

/// <summary>
/// Hosts the Direct3D waterfall (P23). On the first <c>Loaded</c> it waits for the startup, creates the renderer on its
/// <see cref="WaterfallPanel"/> (physical pixels), reads the engine state into it, then attaches it to the
/// <see cref="ShellComposition.Waterfall"/> proxy, which replays the palettes, display, bookmarks and band plan. It keeps
/// the renderer's size, scale and visibility in step with the panel and the window, and forwards pointer, touch and
/// key input. It never disposes the renderer: <see cref="ShellComposition.ShutdownAsync"/> owns that. UI thread only.
/// </summary>
public sealed partial class WaterfallView : UserControl
{
    /// <summary>The notification shown when the GPU device could not be recovered.</summary>
    public const string RenderDeviceNotificationId = "render-device";

    /// <summary>The retries after the first failed recovery: 1, 2 and 4 s later.</summary>
    private static readonly TimeSpan[] RecoveryDelays = [TimeSpan.FromSeconds(1), TimeSpan.FromSeconds(2), TimeSpan.FromSeconds(4)];
    private static readonly TimeSpan StatsInterval = TimeSpan.FromSeconds(1);

    private readonly HashSet<uint> pressed = [];
    private RendererHost? renderer;
    private DispatcherQueueTimer? statsTimer;
    private DispatcherQueueTimer? recoveryTimer;
    private XamlRoot? watchedRoot;
    private AppWindow? watchedWindow;
    private int recoveryRetries;
    private bool loading;
    private bool manipulating;
    private bool? lastVisible;

    public WaterfallView()
    {
        InitializeComponent();
        Loaded += OnLoaded;
        SwapPanel.SizeChanged += (_, _) => ApplySize();
        SwapPanel.CompositionScaleChanged += (_, _) => ApplySize();
        RegisterPropertyChangedCallback(VisibilityProperty, (_, _) => UpdateVisible());

        SwapPanel.PointerPressed += OnPointerPressed;
        SwapPanel.PointerMoved += OnPointerMoved;
        SwapPanel.PointerReleased += OnPointerReleased;
        SwapPanel.PointerExited += OnPointerExited;
        SwapPanel.PointerWheelChanged += OnPointerWheelChanged;
        SwapPanel.PointerCaptureLost += OnPointerEnded;
        SwapPanel.PointerCanceled += OnPointerEnded;
        SwapPanel.ManipulationStarted += OnManipulationStarted;
        SwapPanel.ManipulationDelta += OnManipulationDelta;
        SwapPanel.ManipulationCompleted += OnManipulationCompleted;
        KeyDown += (_, e) => OnKey(e, true);
        KeyUp += (_, e) => OnKey(e, false);
        LostFocus += (_, _) => CancelPresses();
    }

    /// <summary>The window's composition; set by the window before the view is loaded.</summary>
    public ShellComposition? Composition { get; set; }

    /// <summary>The renderer this view created and drives, while the composition still holds it.</summary>
    private RendererHost? Live =>
        renderer is { } r && Composition is { IsShuttingDown: false } c && ReferenceEquals(c.Renderer, r) ? r : null;

    private async void OnLoaded(object sender, RoutedEventArgs e)
    {
        WatchHost();
        if (Composition is not { } c)
        {
            return;
        }

        // A second Loaded (re-templating, moved in the tree) reuses the renderer.
        if (renderer is not null || loading)
        {
            ApplySize();
            UpdateVisible();
            return;
        }

        loading = true;
        try
        {
            StartupResult started = await c.Startup.ConfigureAwait(true);
            if (!started.Ok || c.IsShuttingDown)
            {
                return; // the error page is shown, or the window is closing
            }

            (int w, int h, float scale) = PhysicalSize();
            RendererHost host;
            try
            {
                nint unknown = ((IWinRTObject)SwapPanel).NativeObject.ThisPtr;
                host = RendererHost.CreateForPanel(c.Engine, c.Ui, unknown, w, h, scale, c.Adapter);
            }
            catch (RendererException ex)
            {
                c.Log.Error($"the waterfall couldn't start: {ex.Status} {ex.Message}");
                c.Main.Notifications.Show(new ShellNotification(RenderDeviceNotificationId, NotificationSeverity.Error,
                    "The waterfall couldn't start", ex.Message, []));
                return;
            }

            host.Log = s => c.Log.Warn("renderer: " + s);
            host.CursorRequested += cursor => SwapPanel.SetCursor((int)cursor);
            host.SplitRequested += OnSplitRequested;
            host.DeviceLost += OnDeviceLost;
            renderer = host;
            c.Renderer = host;
            lastVisible = null;
            UpdateVisible();
            StartStats();

            await host.SyncFromEngineAsync().ConfigureAwait(true);
            if (Live is null)
            {
                return; // shutting down meanwhile
            }

            c.Waterfall.Attach(host);
            c.OnRendererAttached();
            c.Log.Info($"waterfall attached ({w} x {h} px at {scale:0.##}x)");
        }
#pragma warning disable CA1031 // The window must never crash because the waterfall could not start; the log has the reason.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            c.Log.Error("waterfall startup failed: " + ex);
        }
        finally
        {
            loading = false;
        }
    }

    /// <summary>The panel's size in physical pixels and its composition scale (the raster scale before the first layout).</summary>
    private (int W, int H, float Scale) PhysicalSize()
    {
        double sx = SwapPanel.CompositionScaleX;
        double sy = SwapPanel.CompositionScaleY;
        double fallback = XamlRoot?.RasterizationScale ?? 1;
        if (!(sx > 0) || !double.IsFinite(sx))
        {
            sx = fallback > 0 ? fallback : 1;
        }

        if (!(sy > 0) || !double.IsFinite(sy))
        {
            sy = sx;
        }

        int w = (int)Math.Round(Math.Max(0, SwapPanel.ActualWidth) * sx);
        int h = (int)Math.Round(Math.Max(0, SwapPanel.ActualHeight) * sy);
        return (w, h, (float)sx);
    }

    private void ApplySize()
    {
        if (Live is not { } r)
        {
            return;
        }

        (int w, int h, float scale) = PhysicalSize();
        r.Resize(w, h, scale);
    }

    // ---- Visibility: the view, the XAML host and the window's minimised state. ----

    private void WatchHost()
    {
        if (XamlRoot is { } root && !ReferenceEquals(root, watchedRoot))
        {
            if (watchedRoot is not null)
            {
                watchedRoot.Changed -= OnXamlRootChanged;
            }

            watchedRoot = root;
            root.Changed += OnXamlRootChanged;
        }

        if (watchedWindow is null && Composition?.Window.AppWindow is { } window)
        {
            watchedWindow = window;
            window.Changed += (_, _) => UpdateVisible();
        }

        UpdateVisible();
    }

    private void OnXamlRootChanged(XamlRoot sender, XamlRootChangedEventArgs args) => UpdateVisible();

    private bool IsShown =>
        Visibility == Visibility.Visible
        && (XamlRoot?.IsHostVisible ?? true)
        && watchedWindow?.Presenter is not OverlappedPresenter { State: OverlappedPresenterState.Minimized }
        && watchedWindow?.IsVisible != false;

    private void UpdateVisible()
    {
        if (Live is not { } r)
        {
            return;
        }

        bool shown = IsShown;
        if (shown == lastVisible)
        {
            return;
        }

        lastVisible = shown;
        r.SetVisible(shown);
        if (shown)
        {
            ApplySize();
        }
    }

    // ---- Renderer requests. ----

    /// <summary>The splitter was dragged: store it as the spectrum height, through the display settings (the panel shows it).</summary>
    private void OnSplitRequested(float split)
    {
        if (Composition is not { IsShuttingDown: false } c || !float.IsFinite(split))
        {
            return;
        }

        double height = Math.Round(split, 3);
        c.DisplayBackend.Set(new SettingId(AppDisplaySchema.Owner, "spectrumHeight"), height.ToString("R", CultureInfo.InvariantCulture), r =>
        {
            if (!r.Ok)
            {
                c.Log.Warn($"spectrum height {height}: {r.Status} {r.Message}");
            }
        });
    }

    /// <summary>The GPU device was lost: recover at once, then 1, 2 and 4 s later; after that ask the user.</summary>
    private void OnDeviceLost()
    {
        if (recoveryTimer is { IsRunning: true })
        {
            return; // a retry is already scheduled
        }

        recoveryRetries = 0;
        Composition?.Log.Warn("the waterfall's graphics device was lost; recovering");
        TryRecoverNow();
    }

    private void TryRecoverNow()
    {
        if (Live is not { } r || Composition is not { } c)
        {
            return;
        }

        bool ok;
        try
        {
            ok = r.TryRecover();
        }
#pragma warning disable CA1031 // A failed recovery is retried, then reported.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            c.Log.Warn("recovering the waterfall failed: " + ex.Message);
            ok = false;
        }

        if (ok)
        {
            c.Main.Notifications.Dismiss(RenderDeviceNotificationId);
            c.Log.Info("the waterfall recovered");
            lastVisible = null;
            UpdateVisible();
            return;
        }

        if (recoveryRetries < RecoveryDelays.Length)
        {
            recoveryTimer ??= NewTimer(TryRecoverNow);
            recoveryTimer.Interval = RecoveryDelays[recoveryRetries++];
            recoveryTimer.Start();
            return;
        }

        c.Log.Error("the waterfall could not recover its graphics device");
        c.Main.Notifications.Show(new ShellNotification(RenderDeviceNotificationId, NotificationSeverity.Error,
            "Waterfall stopped", "The waterfall stopped because the graphics driver restarted.",
            [new NotificationAction("Retry", () =>
            {
                c.Main.Notifications.Dismiss(RenderDeviceNotificationId);
                recoveryRetries = 0;
                TryRecoverNow();
                return Task.CompletedTask;
            })]));
    }

    private DispatcherQueueTimer NewTimer(Action tick)
    {
        DispatcherQueueTimer t = DispatcherQueue.CreateTimer();
        t.IsRepeating = false;
        t.Tick += (_, _) => tick();
        return t;
    }

    // ---- Statistics for the UI tests (AutomationIds.Stats). ----

    private void StartStats()
    {
        if (statsTimer is not null)
        {
            return;
        }

        statsTimer = DispatcherQueue.CreateTimer();
        statsTimer.Interval = StatsInterval;
        statsTimer.IsRepeating = true;
        statsTimer.Tick += (_, _) => UpdateStats();
        statsTimer.Start();
    }

    private void UpdateStats()
    {
        if (Live is not { } r)
        {
            if (Composition is { IsShuttingDown: true })
            {
                statsTimer?.Stop();
            }

            return;
        }

        try
        {
            ZsrStats s = r.Stats();
            string text = string.Create(CultureInfo.InvariantCulture, $"frames={s.FramesRendered} ingested={s.FftFramesIngested}");
            StatsText.Text = text;
            AutomationProperties.SetName(StatsText, text);
        }
        catch (Exception ex) when (ex is RendererException or ObjectDisposedException)
        {
            // Disposed or failing: the next tick tries again (or stops at shutdown).
        }
    }

    // ---- Pointer, touch and keys. ----

    private void OnPointerPressed(object sender, PointerRoutedEventArgs e)
    {
        PointerPoint p = e.GetCurrentPoint(SwapPanel);
        PointerDeviceKind device = Device(e.Pointer.PointerDeviceType);

        // Touch pinches and two-finger pans go through the manipulation; the mouse and the pen never do.
        SwapPanel.ManipulationMode = device is PointerDeviceKind.Touch
            ? ManipulationModes.Scale | ManipulationModes.TranslateX
            : ManipulationModes.None;
        Focus(FocusState.Pointer);
        if (manipulating && device == PointerDeviceKind.Touch)
        {
            return;
        }

        int button = Button(p.Properties.PointerUpdateKind);
        if (button < 0)
        {
            return;
        }

        if (button == 0 && SwapPanel.CapturePointer(e.Pointer))
        {
            pressed.Add(e.Pointer.PointerId);
        }

        Send(PointerKind.Down, e, p, button);
        e.Handled = true;
    }

    private void OnPointerMoved(object sender, PointerRoutedEventArgs e)
    {
        if (manipulating && e.Pointer.PointerDeviceType == PointerDeviceType.Touch)
        {
            return;
        }

        Send(PointerKind.Move, e, e.GetCurrentPoint(SwapPanel), 0);
    }

    private void OnPointerReleased(object sender, PointerRoutedEventArgs e)
    {
        PointerPoint p = e.GetCurrentPoint(SwapPanel);
        int button = Button(p.Properties.PointerUpdateKind);
        bool wasPressed = button == 0 && pressed.Remove(e.Pointer.PointerId);
        if (button >= 0 && !(manipulating && e.Pointer.PointerDeviceType == PointerDeviceType.Touch))
        {
            Send(PointerKind.Up, e, p, button);
            e.Handled = true;
        }

        if (wasPressed)
        {
            SwapPanel.ReleasePointerCapture(e.Pointer);
        }
    }

    private void OnPointerExited(object sender, PointerRoutedEventArgs e) =>
        Send(PointerKind.Leave, e, e.GetCurrentPoint(SwapPanel), 0);

    /// <summary>Capture lost or the pointer cancelled: a press still open must be cancelled (header contract).</summary>
    private void OnPointerEnded(object sender, PointerRoutedEventArgs e)
    {
        if (pressed.Remove(e.Pointer.PointerId))
        {
            Send(PointerKind.Cancel, e, e.GetCurrentPoint(SwapPanel), 0);
        }
    }

    private void OnPointerWheelChanged(object sender, PointerRoutedEventArgs e)
    {
        PointerPoint p = e.GetCurrentPoint(SwapPanel);
        Send(PointerKind.Wheel, e, p, 0, p.Properties.MouseWheelDelta, p.Properties.IsHorizontalMouseWheel);
        e.Handled = true;
    }

    /// <summary>Focus went elsewhere during a press: cancel it.</summary>
    private void CancelPresses()
    {
        if (pressed.Count == 0)
        {
            return;
        }

        uint[] ids = [.. pressed];
        pressed.Clear();
        if (Live is not { } r)
        {
            return;
        }

        float scale = PhysicalSize().Scale;
        foreach (uint id in ids)
        {
            r.Pointer(PointerMapping.ToNative(PointerKind.Cancel, PointerDeviceKind.Mouse, id, 0, 0, scale, 0, false, false, false,
                0, false, Now()));
        }
    }

    private void Send(PointerKind kind, PointerRoutedEventArgs e, PointerPoint p, int button, int wheel = 0, bool horizontal = false)
    {
        if (Live is not { } r)
        {
            return;
        }

        VirtualKeyModifiers m = e.KeyModifiers;
        r.Pointer(PointerMapping.ToNative(kind, Device(e.Pointer.PointerDeviceType), e.Pointer.PointerId, p.Position.X, p.Position.Y,
            PhysicalSize().Scale, button, m.HasFlag(VirtualKeyModifiers.Shift), m.HasFlag(VirtualKeyModifiers.Control),
            m.HasFlag(VirtualKeyModifiers.Menu), wheel, horizontal, p.Timestamp));
    }

    private void OnManipulationStarted(object sender, ManipulationStartedRoutedEventArgs e)
    {
        if (e.PointerDeviceType != PointerDeviceType.Touch)
        {
            return;
        }

        // The fingers now drive the manipulation: end their pointer presses without inertia or a final request.
        manipulating = true;
        CancelPresses();
    }

    private void OnManipulationDelta(object sender, ManipulationDeltaRoutedEventArgs e)
    {
        if (e.PointerDeviceType != PointerDeviceType.Touch || Live is not { } r)
        {
            return;
        }

        float scale = PhysicalSize().Scale;
        float zoom = e.Delta.Scale;
        if (!(zoom > 0) || !float.IsFinite(zoom))
        {
            zoom = 1;
        }

        r.Manipulation(zoom, (float)(e.Delta.Translation.X * scale), (float)(e.Position.X * scale), (float)(e.Position.Y * scale));
        e.Handled = true;
    }

    private void OnManipulationCompleted(object sender, ManipulationCompletedRoutedEventArgs e)
    {
        if (e.PointerDeviceType == PointerDeviceType.Touch)
        {
            manipulating = false;
        }
    }

    private void OnKey(KeyRoutedEventArgs e, bool down)
    {
        int vk = (int)e.Key;
        if (vk is < 1 or > 254 || Live is not { } r)
        {
            return;
        }

        uint mods = (IsDown(VirtualKey.Shift) ? ZsrConst.ModShift : 0)
            | (IsDown(VirtualKey.Control) ? ZsrConst.ModCtrl : 0)
            | (IsDown(VirtualKey.Menu) ? ZsrConst.ModAlt : 0);
        r.Key(vk, down, mods);
        if (e.Key is VirtualKey.Left or VirtualKey.Right or VirtualKey.Up or VirtualKey.Down or VirtualKey.Add or VirtualKey.Subtract
            || vk is VkOemPlus or VkOemMinus)
        {
            e.Handled = true;
        }
    }

    private const int VkOemPlus = 0xBB;
    private const int VkOemMinus = 0xBD;

    private static bool IsDown(VirtualKey key) =>
        InputKeyboardSource.GetKeyStateForCurrentThread(key).HasFlag(CoreVirtualKeyStates.Down);

    private static ulong Now() => (ulong)(System.Diagnostics.Stopwatch.GetTimestamp() / (System.Diagnostics.Stopwatch.Frequency / 1_000_000.0));

    private static PointerDeviceKind Device(PointerDeviceType t) => t switch
    {
        PointerDeviceType.Touch => PointerDeviceKind.Touch,
        PointerDeviceType.Pen => PointerDeviceKind.Pen,
        PointerDeviceType.Touchpad => PointerDeviceKind.Touchpad,
        _ => PointerDeviceKind.Mouse,
    };

    /// <summary>0 left (and touch and pen contact), 1 right, 2 middle; -1 for other buttons (X1/X2), which are ignored.</summary>
    private static int Button(PointerUpdateKind k) => k switch
    {
        PointerUpdateKind.LeftButtonPressed or PointerUpdateKind.LeftButtonReleased => 0,
        PointerUpdateKind.RightButtonPressed or PointerUpdateKind.RightButtonReleased => 1,
        PointerUpdateKind.MiddleButtonPressed or PointerUpdateKind.MiddleButtonReleased => 2,
        _ => -1,
    };
}
