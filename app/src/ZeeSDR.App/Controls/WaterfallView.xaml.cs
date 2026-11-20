// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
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
using ZeeSDR.App.Services;
using ZeeSDR.Native.Interop;
using ZeeSDR.Native.Render;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Text;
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
    /// <summary>The notification shown when the waterfall can't start or the GPU device could not be recovered.</summary>
    public const string RenderDeviceNotificationId = "render-device";

    /// <summary>The plain words shown when the renderer can't be created (the renderer's own message goes to the log).</summary>
    public const string CreateFailedMessage = "Your graphics driver couldn't start the waterfall. Updating the graphics driver may help.";

    /// <summary>The retries after the first failed recovery: 1, 2 and 4 s later.</summary>
    private static readonly TimeSpan[] RecoveryDelays = [TimeSpan.FromSeconds(1), TimeSpan.FromSeconds(2), TimeSpan.FromSeconds(4)];
    private static readonly TimeSpan StatsInterval = TimeSpan.FromSeconds(1);

    private readonly PointerTracker tracker = new();
    private RendererHost? renderer;
    private DispatcherQueueTimer? statsTimer;
    private DispatcherQueueTimer? recoveryTimer;
    private XamlRoot? watchedRoot;
    private AppWindow? watchedWindow;
    private int recoveryRetries;
    private bool loading;
    private bool? lastVisible;
    private bool sizePending;
    private (int W, int H, float Scale)? lastSent;
    private double scaleX;
    private double scaleY;

    public WaterfallView()
    {
        InitializeComponent();
        Loaded += OnLoaded;
        SwapPanel.SizeChanged += (_, _) => RequestSize();
        SwapPanel.CompositionScaleChanged += (_, _) =>
        {
            UpdateScale();
            RequestSize();
        };
        RegisterPropertyChangedCallback(VisibilityProperty, (_, _) => UpdateVisible());

        SwapPanel.PointerPressed += OnPointerPressed;
        SwapPanel.PointerMoved += OnPointerMoved;
        SwapPanel.PointerReleased += OnPointerReleased;
        SwapPanel.PointerExited += OnPointerExited;
        SwapPanel.PointerWheelChanged += OnPointerWheelChanged;
        SwapPanel.PointerCaptureLost += OnPointerEnded;
        SwapPanel.PointerCanceled += OnPointerEnded;
        SwapPanel.ManipulationDelta += OnManipulationDelta;
        KeyDown += (_, e) => OnKey(e, true);
        KeyUp += (_, e) => OnKey(e, false);
        SignalsToggle.KeyDown += (_, e) => e.Handled = e.Key is VirtualKey.Left or VirtualKey.Right or VirtualKey.Up or VirtualKey.Down; // the switch keeps its own arrows; they don't tune
        LostFocus += (_, _) => CancelPresses(touchOnly: false);
    }

    protected override Microsoft.UI.Xaml.Automation.Peers.AutomationPeer OnCreateAutomationPeer() => new Accessibility.WaterfallAutomationPeer(this);

    /// <summary>The name a screen reader reads: the middle and the width of the band on show (the whole band; the renderer owns the zoom), or the tuned frequency while the band is unknown.</summary>
    internal string AccessibleName()
    {
        if (Composition?.Main is not { } m)
        {
            return Localization.S.Text("waterfall.waterfall");
        }

        return m.BandHz > 0
            ? Localization.S.Fill(HelpKeys.WaterfallA11yName, ("centre", FrequencyText.Short(m.CentreHz, UiFormat.Culture)), ("span", FrequencyText.Short(m.BandHz, UiFormat.Culture)))
            : Localization.S.Fill(HelpKeys.WaterfallA11yNameNoBand, ("tuned", m.TunedText));
    }

    /// <summary>"{n} signals" while Find signals is on (the section header's count), else nothing.</summary>
    internal string AccessibleStatus() => signals is { IsOn: true } s ? s.CountText : "";

    /// <summary>The window's composition; set by the window before the view is loaded.</summary>
    public ShellComposition? Composition { get; set; }

    /// <summary>The last size sent to the renderer (physical pixels and scale), or null before the renderer exists.</summary>
    public (int W, int H, float Scale)? SentSize => lastSent;

    /// <summary>The renderer this view created and drives, while the composition still holds it.</summary>
    private RendererHost? Live =>
        renderer is { } r && Composition is { IsShuttingDown: false } c && ReferenceEquals(c.Renderer, r) ? r : null;

    private async void OnLoaded(object sender, RoutedEventArgs e)
    {
        UpdateScale();
        WatchHost();
        if (Composition is not { } c)
        {
            return;
        }

        HookSignals(c);

        // A second Loaded (re-templating, moved in the tree) reuses the renderer.
        if (renderer is not null || loading)
        {
            RequestSize();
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

            UpdateScale();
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
                    "The waterfall couldn't start", CreateFailedMessage, []));
                return;
            }

            host.Log = s => c.Log.Warn("renderer: " + s);
            host.SnapTune = hz => c.Main.Signals.SnapHz(hz); // a double-click near a found signal (Phase 5a P16); runs on the render thread
            host.CursorRequested += cursor => SwapPanel.SetCursor((int)cursor);
            host.SplitRequested += OnSplitRequested;
            host.DeviceLost += OnDeviceLost;
            host.TuneStepRequested += OnTuneStepRequested;
            renderer = host;
            c.Renderer = host;
            lastSent = (w, h, scale);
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

    // ---- The signal finder's corner switch. ----

    private SignalsViewModel? signals;

    /// <summary>Shows the corner switch and keeps it in step with the finder (once).</summary>
    private void HookSignals(ShellComposition c)
    {
        if (signals is not null)
        {
            return;
        }

        signals = c.Main.Signals;
        signals.PropertyChanged += (_, _) => UpdateSignalsToggle();
        SignalsToggle.Visibility = Visibility.Visible;
        UpdateSignalsToggle();
    }

    private void UpdateSignalsToggle()
    {
        if (signals is null || UiLifetime.IsClosed)
        {
            return;
        }

        syncingSignals = true; // the Checked events this raises show the finder's state; they are not the user's choice
        SignalsToggle.IsChecked = signals.IsOn;
        syncingSignals = false;
        AutomationProperties.SetName(SignalsToggle, signals.ToggleText);
        ToolTipService.SetToolTip(SignalsToggle, Localization.S.Fill(HelpKeys.WaterfallSignalsTip, ("tip", signals.ToggleText)));
    }

    private bool syncingSignals;

    /// <summary>The user's choice: a click, Space or UI Automation's Toggle (which raises no Click, but does change IsChecked).</summary>
    private async void OnSignalsToggleChanged(object sender, RoutedEventArgs e)
    {
        if (syncingSignals || signals is null || UiLifetime.IsClosed || SignalsToggle.IsChecked == signals.IsOn)
        {
            return;
        }

#pragma warning disable CA1031 // An async void handler must not throw; the switch is put back either way.
        try
        {
            await signals.ToggleCommand.ExecuteAsync(null).ConfigureAwait(true);
        }
        catch (Exception)
        {
        }
#pragma warning restore CA1031

        UpdateSignalsToggle(); // a refused change puts the switch back
    }

    // ---- Size and scale. ----

    /// <summary>Caches the panel's composition scale (the raster scale until the first layout gives one).</summary>
    private void UpdateScale()
    {
        double fallback = XamlRoot?.RasterizationScale ?? 1;
        if (!(fallback > 0) || !double.IsFinite(fallback))
        {
            fallback = 1;
        }

        double sx = SwapPanel.CompositionScaleX;
        double sy = SwapPanel.CompositionScaleY;
        scaleX = sx > 0 && double.IsFinite(sx) ? sx : fallback;
        scaleY = sy > 0 && double.IsFinite(sy) ? sy : scaleX;
    }

    /// <summary>The panel's size in physical pixels and the cached composition scale.</summary>
    private (int W, int H, float Scale) PhysicalSize()
    {
        int w = (int)Math.Round(Math.Max(0, SwapPanel.ActualWidth) * scaleX);
        int h = (int)Math.Round(Math.Max(0, SwapPanel.ActualHeight) * scaleY);
        return (w, h, (float)scaleX);
    }

    /// <summary>
    /// One resize per dispatcher turn: a DPI change raises both SizeChanged and CompositionScaleChanged, and each
    /// <c>zsr_resize</c> may wait for a present, so they are coalesced, and a size equal to the last one sent is skipped.
    /// </summary>
    private void RequestSize()
    {
        if (sizePending || Live is null)
        {
            return;
        }

        sizePending = true;
        if (!DispatcherQueue.TryEnqueue(() =>
        {
            sizePending = false;
            if (!UiLifetime.IsClosed)
            {
                ApplySizeNow();
            }
        }))
        {
            sizePending = false;
        }
    }

    private void ApplySizeNow()
    {
        if (Live is not { } r)
        {
            return;
        }

        (int W, int H, float Scale) now = PhysicalSize();
        if (lastSent == now)
        {
            return;
        }

        lastSent = now;
        r.Resize(now.W, now.H, now.Scale);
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
            RequestSize(); // skipped when the size did not change while hidden
        }
    }

    // ---- Renderer requests. ----

    /// <summary>The wheel over the waterfall: tune the receiver by notches of its tuning step (the app.display wheel mode decides plain or Ctrl).</summary>
    private async void OnTuneStepRequested(string? vfo, int notches)
    {
        if (Composition is not { IsShuttingDown: false } c)
        {
            return;
        }

        try
        {
            Shell.Engine.EngineResult r = await c.Main.TuneByStepsAsync(vfo, notches).ConfigureAwait(true);
            if (!r.Ok)
            {
                c.Log.Info($"wheel tune {vfo ?? "(selected)"} {notches}: {r.Status} {r.Message}");
            }
        }
#pragma warning disable CA1031 // A UI event handler: a failed tune is logged.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            c.Log.Warn("wheel tune failed: " + ex.Message);
        }
    }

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
            lastSent = null;
            UpdateVisible();
            RequestSize();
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
        t.Tick += (_, _) =>
        {
            if (!UiLifetime.IsClosed)
            {
                tick(); // never after the window has closed: its XAML may already be gone
            }
        };
        return t;
    }

    // ---- Statistics for the UI tests (AutomationIds.Stats, in the UIA Raw view only). ----

    private void StartStats()
    {
        if (statsTimer is not null)
        {
            return;
        }

        statsTimer = DispatcherQueue.CreateTimer();
        statsTimer.Interval = StatsInterval;
        statsTimer.IsRepeating = true;
        statsTimer.Tick += (s, _) =>
        {
            if (UiLifetime.IsClosed)
            {
                s.Stop();
                return;
            }

            UpdateStats();
        };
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
        uint id = e.Pointer.PointerId;

        // Pinches and two-finger pans go through the manipulation; the mouse and the pen never start one.
        SwapPanel.ManipulationMode = device is PointerDeviceKind.Touch
            ? ManipulationModes.Scale | ManipulationModes.TranslateX
            : ManipulationModes.None;
        Focus(FocusState.Pointer);
        if (device == PointerDeviceKind.Touch)
        {
            if (tracker.TouchDown(id))
            {
                CancelPresses(touchOnly: true); // the second finger: the gesture takes over
            }

            if (!tracker.ForwardsTouchPointer)
            {
                e.Handled = true;
                return;
            }
        }

        Press(e, p, device, Button(p.Properties.PointerUpdateKind));
    }

    private void Press(PointerRoutedEventArgs e, PointerPoint p, PointerDeviceKind device, int button)
    {
        if (button < 0)
        {
            return;
        }

        if (button == 0 && SwapPanel.CapturePointer(e.Pointer))
        {
            tracker.NotePress(e.Pointer.PointerId, device);
        }

        Send(PointerKind.Down, e, p, button);
        e.Handled = true;
    }

    /// <summary>A button change while another button is held arrives as a move: forward it as the press or release it is.</summary>
    private void OnPointerMoved(object sender, PointerRoutedEventArgs e)
    {
        PointerDeviceKind device = Device(e.Pointer.PointerDeviceType);
        if (device == PointerDeviceKind.Touch && !tracker.ForwardsTouchPointer)
        {
            return;
        }

        PointerPoint p = e.GetCurrentPoint(SwapPanel);
        PointerUpdateKind kind = p.Properties.PointerUpdateKind;
        int button = Button(kind);
        if (button >= 0 && IsPress(kind))
        {
            Press(e, p, device, button);
        }
        else if (button >= 0)
        {
            Release(e, p, button);
        }
        else
        {
            Send(PointerKind.Move, e, p, 0);
        }
    }

    private void OnPointerReleased(object sender, PointerRoutedEventArgs e)
    {
        PointerPoint p = e.GetCurrentPoint(SwapPanel);
        bool touch = e.Pointer.PointerDeviceType == PointerDeviceType.Touch;
        if (!touch || tracker.ForwardsTouchPointer)
        {
            Release(e, p, Button(p.Properties.PointerUpdateKind));
        }

        if (touch)
        {
            tracker.TouchUp(e.Pointer.PointerId);
        }

        SwapPanel.ReleasePointerCapture(e.Pointer);
    }

    private void Release(PointerRoutedEventArgs e, PointerPoint p, int button)
    {
        if (button < 0)
        {
            return;
        }

        if (button == 0)
        {
            tracker.EndPress(e.Pointer.PointerId);
        }

        Send(PointerKind.Up, e, p, button);
        e.Handled = true;
    }

    private void OnPointerExited(object sender, PointerRoutedEventArgs e)
    {
        if (e.Pointer.PointerDeviceType == PointerDeviceType.Touch && !tracker.ForwardsTouchPointer)
        {
            return;
        }

        Send(PointerKind.Leave, e, e.GetCurrentPoint(SwapPanel), 0);
    }

    /// <summary>Capture lost or the pointer cancelled: a press still open must be cancelled (header contract).</summary>
    private void OnPointerEnded(object sender, PointerRoutedEventArgs e)
    {
        if (tracker.EndPress(e.Pointer.PointerId))
        {
            Send(PointerKind.Cancel, e, e.GetCurrentPoint(SwapPanel), 0);
        }

        if (e.Pointer.PointerDeviceType == PointerDeviceType.Touch)
        {
            tracker.TouchUp(e.Pointer.PointerId);
        }
    }

    private void OnPointerWheelChanged(object sender, PointerRoutedEventArgs e)
    {
        PointerPoint p = e.GetCurrentPoint(SwapPanel);
        Send(PointerKind.Wheel, e, p, 0, p.Properties.MouseWheelDelta, p.Properties.IsHorizontalMouseWheel);
        e.Handled = true;
    }

    /// <summary>Cancels the open presses (focus went elsewhere, or a second finger started a gesture), with their own devices.</summary>
    private void CancelPresses(bool touchOnly)
    {
        IReadOnlyList<(uint Id, PointerDeviceKind Device)> open = tracker.TakeOpenPresses(touchOnly);
        if (open.Count == 0 || Live is not { } r)
        {
            return;
        }

        foreach ((uint id, PointerDeviceKind device) in open)
        {
            r.Pointer(PointerMapping.ToNative(PointerKind.Cancel, device, id, 0, 0, scaleX, 0, false, false, false, 0, false,
                tracker.SyntheticTimestamp()));
        }
    }

    private void Send(PointerKind kind, PointerRoutedEventArgs e, PointerPoint p, int button, int wheel = 0, bool horizontal = false)
    {
        ulong time = tracker.Stamp(p.Timestamp);
        if (Live is not { } r)
        {
            return;
        }

        VirtualKeyModifiers m = e.KeyModifiers;
        r.Pointer(PointerMapping.ToNative(kind, Device(e.Pointer.PointerDeviceType), e.Pointer.PointerId, p.Position.X, p.Position.Y,
            scaleX, button, m.HasFlag(VirtualKeyModifiers.Shift), m.HasFlag(VirtualKeyModifiers.Control),
            m.HasFlag(VirtualKeyModifiers.Menu), wheel, horizontal, time));
    }

    /// <summary>Two or more fingers: pinch zoom and two-finger pan. One finger stays on the pointer path.</summary>
    private void OnManipulationDelta(object sender, ManipulationDeltaRoutedEventArgs e)
    {
        if (e.PointerDeviceType != PointerDeviceType.Touch || !tracker.ForwardManipulation || Live is not { } r)
        {
            return;
        }

        float zoom = e.Delta.Scale;
        if (!(zoom > 0) || !float.IsFinite(zoom))
        {
            zoom = 1;
        }

        r.Manipulation(zoom, (float)(e.Delta.Translation.X * scaleX), (float)(e.Position.X * scaleX), (float)(e.Position.Y * scaleY));
        e.Handled = true;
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

    private static PointerDeviceKind Device(PointerDeviceType t) => t switch
    {
        PointerDeviceType.Touch => PointerDeviceKind.Touch,
        PointerDeviceType.Pen => PointerDeviceKind.Pen,
        PointerDeviceType.Touchpad => PointerDeviceKind.Touchpad,
        _ => PointerDeviceKind.Mouse,
    };

    private static bool IsPress(PointerUpdateKind k) =>
        k is PointerUpdateKind.LeftButtonPressed or PointerUpdateKind.RightButtonPressed or PointerUpdateKind.MiddleButtonPressed;

    /// <summary>0 left (and touch and pen contact), 1 right, 2 middle; -1 for other buttons (X1/X2) and plain moves.</summary>
    private static int Button(PointerUpdateKind k) => k switch
    {
        PointerUpdateKind.LeftButtonPressed or PointerUpdateKind.LeftButtonReleased => 0,
        PointerUpdateKind.RightButtonPressed or PointerUpdateKind.RightButtonReleased => 1,
        PointerUpdateKind.MiddleButtonPressed or PointerUpdateKind.MiddleButtonReleased => 2,
        _ => -1,
    };
}
