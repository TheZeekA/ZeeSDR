// SPDX-License-Identifier: GPL-3.0-or-later
using System.Buffers;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Encodings.Web;
using System.Text.Json;
using ZeeSDR.Native.Engine;
using ZeeSDR.Native.Interop;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Native.Render;

/// <summary>A renderer call failed: the <c>zsr_status</c> and the renderer's message.</summary>
public sealed class RendererException : Exception
{
    public RendererException()
        : this(ZsrStatus.Internal, "renderer error")
    {
    }

    public RendererException(string message)
        : this(ZsrStatus.Internal, message)
    {
    }

    public RendererException(string message, Exception innerException)
        : base(message, innerException)
    {
        Status = ZsrStatus.Internal;
    }

    public RendererException(ZsrStatus status, string message)
        : base(string.IsNullOrEmpty(message) ? $"renderer error {status}" : message)
    {
        Status = status;
    }

    /// <summary>The renderer's status code.</summary>
    public ZsrStatus Status { get; }
}

/// <summary>
/// The Direct3D renderer (zeesdr_render.dll) wired to the engine, as <c>tools/zeesdr-waterfall-demo/engine_bridge.cpp</c>
/// does it in C++.
///
/// Threading:
/// <list type="bullet">
/// <item>The factories call <c>zsr_create</c> on the calling thread, which becomes the owner thread (the UI thread in
/// the app). <see cref="Dispose"/> and <see cref="TryRecover"/> run only there; elsewhere they throw. No finalizer ever
/// destroys the renderer: a host that is never disposed is leaked.</item>
/// <item>Renderer requests arrive on the render thread (offscreen: the <see cref="RenderFrameOffscreen"/> caller) and
/// are only routed: engine work is posted to the engine worker (<c>zse_*</c> never runs on the render thread or the UI
/// thread), and SPLIT/CURSOR/DEVICE_LOST are raised on the UI thread through <see cref="IUiDispatcher"/>.</item>
/// <item>Engine events reach the renderer through one engine tap, on the engine dispatcher thread, where the
/// <c>zsr_*</c> calls only latch state. <c>zse_fft_attach</c> (no API lock) is also called there.</item>
/// <item>Every <c>zsr_*</c> call made off the owner thread holds a read lock on the renderer's lifetime;
/// <see cref="Dispose"/> takes the write lock before <c>zsr_destroy</c>, so nothing is mid-call on a freed
/// renderer. Lock order: the lifetime lock, then the state lock. A snapshot (which can block for seconds) is counted
/// instead: <see cref="Dispose"/> never waits on it, it detaches the tap and leaves the destroy to the last snapshot
/// to finish, which posts it to the UI (owner) thread.</item>
/// </list>
/// </summary>
public sealed unsafe class RendererHost : IWaterfall, IDisposable
{
    private const int MaxBookmarks = 4096;
    private const string EmptyBandPlan = "{\"name\":\"\",\"bands\":[]}";
    private static readonly string[] NoNames = [];

    private readonly EngineHost engine;
    private readonly IUiDispatcher ui;
    private readonly bool offscreen;
    private readonly Thread owner;

    // Read: any zsr_* call off the owner thread. Write: Dispose clearing 'renderer'. Never disposed itself: a late
    // reader (a queued sync job) may still enter after Dispose and then sees renderer == 0.
    private readonly ReaderWriterLockSlim life = new(LockRecursionPolicy.SupportsRecursion);
    private readonly object stateLock = new();
    private readonly Dictionary<string, double> vfoOffsets = new(StringComparer.Ordinal);
    private nint renderer;
    private GCHandle self;
    private IDisposable[] taps = [];
    private volatile bool requestsOpen;
    private bool disposed;
    private double bandHz;
    private DisplaySettings applied;
    private Action<string>? log;
    private int lastSnapshotThreadId;
    private bool destroyed;
    private readonly object snapshotGate = new();
    private int snapshotsInFlight;
    private nint pendingDestroy;

    private RendererHost(EngineHost engine, IUiDispatcher ui, bool offscreen)
    {
        this.engine = engine;
        this.ui = ui;
        this.offscreen = offscreen;
        owner = Thread.CurrentThread;
        applied = DisplayMapping.Defaults();
    }

    /// <summary>The pointer shape the renderer asks for. UI thread.</summary>
    public event Action<ZsrCursor>? CursorRequested;

    /// <summary>The splitter was dragged to this spectrum fraction (apply it with <see cref="ApplyDisplay"/>). UI thread.</summary>
    public event Action<float>? SplitRequested;

    /// <summary>The GPU device was lost: call <see cref="TryRecover"/> on the owner thread. UI thread.</summary>
    public event Action? DeviceLost;

    /// <summary>
    /// The wheel over the waterfall asked to tune (renderer ABI 3, ZSR_REQ_TUNE_STEP): the receiver (null for the selected
    /// one) and the signed notches (up is positive). Raised on the UI thread.
    /// </summary>
    public event Action<string?, int>? TuneStepRequested;

    /// <summary>Where failures are reported. Default: the engine host's log. Any thread; must not block.</summary>
    public Action<string> Log
    {
        get => Volatile.Read(ref log) ?? (s => engine.Log("renderer: " + s));
        set => Volatile.Write(ref log, value ?? throw new ArgumentNullException(nameof(value)));
    }

    /// <inheritdoc/>
    public IReadOnlyList<string> PaletteNames
    {
        get
        {
            if (!TryEnterLive(out nint r))
            {
                return NoNames;
            }

            try
            {
                if (ZsrApi.zsr_palette_count(r, out int count) != ZsrStatus.Ok)
                {
                    SafeLog("zsr_palette_count: " + NativeJson.LastZsrError());
                    return NoNames;
                }

                var names = new List<string>(count);
                for (int i = 0; i < count; i++)
                {
                    names.Add(PaletteName(r, i));
                }

                return names;
            }
            finally
            {
                life.ExitReadLock();
            }
        }
    }

    /// <summary>Test-only: the last display settings the renderer accepted.</summary>
    internal DisplaySettings AppliedDisplayForTest => applied;

    /// <summary>Test-only: the managed thread id of the last <see cref="SnapshotAsync"/> call into the renderer.</summary>
    internal int LastSnapshotThreadIdForTest => Volatile.Read(ref lastSnapshotThreadId);

    /// <summary>Test seam: runs on the snapshot thread just before <c>zsr_snapshot_png</c> (to hold a snapshot in flight).</summary>
    internal Action? SnapshotHoldForTest { get; set; }

    /// <summary>Test-only: <c>zsr_destroy</c> has run.</summary>
    internal bool IsDestroyedForTest => Volatile.Read(ref destroyed);

    /// <summary>
    /// An offscreen renderer (tests, diagnostics) drawn by <see cref="RenderFrameOffscreen"/>. The calling thread
    /// becomes the owner thread. Throws <see cref="RendererException"/> on failure.
    /// </summary>
    public static RendererHost CreateOffscreen(EngineHost engine, IUiDispatcher ui, int widthPx, int heightPx, int adapter) =>
        Create(engine, ui, ZsrConst.TargetOffscreen, 0, widthPx, heightPx, 1f, adapter);

    /// <summary>
    /// A renderer presenting into a SwapChainPanel (<paramref name="panelUnknown"/>: any IUnknown of the panel). Call
    /// it on the panel's UI thread, which becomes the owner thread. Throws <see cref="RendererException"/> on failure.
    /// </summary>
    public static RendererHost CreateForPanel(EngineHost engine, IUiDispatcher ui, nint panelUnknown, int widthPx,
        int heightPx, float dpiScale, int adapter)
    {
        if (panelUnknown == 0)
        {
            throw new ArgumentException("the panel pointer is null", nameof(panelUnknown));
        }

        return Create(engine, ui, ZsrConst.TargetSwapchainPanel, panelUnknown, widthPx, heightPx, dpiScale, adapter);
    }

    /// <summary>The clock of the FFT ring's timestamps (QPC in ns), for <see cref="RenderFrameOffscreen"/>.</summary>
    public static long MonotonicNowNs()
    {
        long t = Stopwatch.GetTimestamp();
        long f = Stopwatch.Frequency;
        return ((t / f) * 1_000_000_000L) + ((t % f) * 1_000_000_000L / f);
    }

    /// <summary>
    /// Reads the engine state into the renderer, on the engine worker: attaches the FFT ring, lists the VFOs (and each
    /// one's mode label), and reads the view and the centre frequency. Call it after the engine's init; the host calls
    /// it itself after EVENTS_DROPPED. Failures are logged; the task never faults.
    /// </summary>
    public Task SyncFromEngineAsync() =>
        RendererTasks.Observe(engine.Worker.Invoke(() =>
        {
            SyncOnWorker();
            return 0;
        }), SafeLog);

    /// <summary>
    /// Shutdown step 1: renderer requests (view, tune, VFO drags, split, cursor, device lost) are dropped from now on.
    /// The renderer keeps drawing and accepting calls until <see cref="Dispose"/>. Any thread; idempotent.
    /// </summary>
    public void StopRequests()
    {
        requestsOpen = false;
    }

    /// <summary>Physical pixels; 0 x 0 pauses rendering.</summary>
    public void Resize(int w, int h, float scale) => Quick(r => ZsrApi.zsr_resize(r, w, h, scale), "zsr_resize");

    /// <summary>false pauses rendering.</summary>
    public void SetVisible(bool visible) => Quick(r => ZsrApi.zsr_set_visible(r, visible ? 1 : 0), "zsr_set_visible");

    /// <summary>A pointer event (physical pixels). StructSize is filled in when it is 0.</summary>
#pragma warning disable CA1720 // The name is the shared contract (plan Task 4): zsr_pointer.
    public void Pointer(in ZsrPointerEvent e)
    {
        ZsrPointerEvent copy = e;
        if (copy.StructSize == 0)
        {
            copy.StructSize = (uint)sizeof(ZsrPointerEvent);
        }

        Quick(r => ZsrApi.zsr_pointer(r, in copy), "zsr_pointer");
    }
#pragma warning restore CA1720

    /// <summary>A pinch / two-finger pan delta since the previous call.</summary>
    public void Manipulation(float scale, float tx, float cx, float cy) =>
        Quick(r => ZsrApi.zsr_manipulation(r, scale, tx, cx, cy), "zsr_manipulation");

    /// <summary>A key event while the panel has focus (VK code, <c>ZSR_MOD_*</c>).</summary>
    public void Key(int vk, bool down, uint mods) => Quick(r => ZsrApi.zsr_key(r, vk, down ? 1 : 0, mods), "zsr_key");

    /// <summary>Offscreen only: renders one frame at <paramref name="nowNs"/> (<see cref="MonotonicNowNs"/>).</summary>
    public ZsrStatus RenderFrameOffscreen(long nowNs)
    {
        RequireOffscreen();
        ObjectDisposedException.ThrowIf(!TryEnterLive(out nint r), this);

        try
        {
            return ZsrApi.zsr_render_frame(r, nowNs);
        }
        finally
        {
            life.ExitReadLock();
        }
    }

    /// <summary>Offscreen only: the last rendered frame, top-down BGRA8.</summary>
    public (byte[] Bgra, int Width, int Height) ReadPixels()
    {
        RequireOffscreen();
        ObjectDisposedException.ThrowIf(!TryEnterLive(out nint r), this);

        try
        {
            ZsrStatus st = ZsrApi.zsr_read_pixels(r, null, 0, out nuint needed, out _, out _);
            if (st != ZsrStatus.BufferTooSmall)
            {
                throw new RendererException(st, "zsr_read_pixels: " + NativeJson.LastZsrError());
            }

            byte[] bgra = new byte[checked((int)needed)];
            int w, h;
            fixed (byte* p = bgra)
            {
                st = ZsrApi.zsr_read_pixels(r, p, (nuint)bgra.Length, out needed, out w, out h);
            }

            if (st != ZsrStatus.Ok)
            {
                throw new RendererException(st, "zsr_read_pixels: " + NativeJson.LastZsrError());
            }

            return (bgra, w, h);
        }
        finally
        {
            life.ExitReadLock();
        }
    }

    /// <summary>The renderer's statistics.</summary>
    public ZsrStats Stats()
    {
        var s = new ZsrStats { StructSize = (uint)sizeof(ZsrStats) };
        Checked(r => ZsrApi.zsr_get_stats(r, ref s), "zsr_get_stats");
        return s;
    }

    /// <summary>The cursor readout of the last rendered frame.</summary>
    public ZsrCursorReadout Readout()
    {
        var c = new ZsrCursorReadout { StructSize = (uint)sizeof(ZsrCursorReadout) };
        Checked(r => ZsrApi.zsr_get_cursor_readout(r, ref c), "zsr_get_cursor_readout");
        return c;
    }

    /// <summary>
    /// After <see cref="DeviceLost"/>: rebuilds the device on the owner thread. True when the renderer runs again (also
    /// when nothing was lost). Throws on another thread.
    /// </summary>
    public bool TryRecover()
    {
        if (Thread.CurrentThread != owner)
        {
            throw new InvalidOperationException("RendererHost.TryRecover must be called on the thread that created it");
        }

        if (disposed)
        {
            return false;
        }

        ZsrStatus st = ZsrApi.zsr_recover(renderer);
        if (st != ZsrStatus.Ok)
        {
            SafeLog($"zsr_recover: {st} {NativeJson.LastZsrError()}");
        }

        return st == ZsrStatus.Ok;
    }

    /// <inheritdoc/>
    public void ApplyDisplay(DisplaySettings s)
    {
        ArgumentNullException.ThrowIfNull(s);
        ZsrDisplaySettings n = DisplayMapping.ToNative(s);
        if (!TryEnterLive(out nint r))
        {
            return;
        }

        try
        {
            if (ZsrApi.zsr_set_display(r, in n) == ZsrStatus.Ok)
            {
                applied = s;
            }
            else
            {
                SafeLog("display settings refused, keeping the previous ones: " + NativeJson.LastZsrError());
            }
        }
        finally
        {
            life.ExitReadLock();
        }
    }

    /// <inheritdoc/>
    public void SetBookmarks(IReadOnlyList<WaterfallBookmark> shown)
    {
        ArgumentNullException.ThrowIfNull(shown);
        if (shown.Count > MaxBookmarks)
        {
            SafeLog($"{shown.Count} bookmarks; only the first {MaxBookmarks} are drawn");
        }

        // Hints are sent only while the renderer draws them (ruling B3): renderer ABI 3 draws them as a hover card.
        string json = WaterfallBookmarkJson.Write(shown, includeHints: DrawsBookmarkHints);
        Quick(r => ZsrApi.zsr_set_bookmarks_json(r, json), "zsr_set_bookmarks_json");
    }

    /// <summary>
    /// Whether the renderer draws a bookmark chip's hint: renderer ABI 3 shows it in the chip's hover card (it was off
    /// while a hint was only bytes the renderer parsed and dropped, review minor 1).
    /// </summary>
    internal const bool DrawsBookmarkHints = true;

    /// <inheritdoc/>
    public void SetWheelStep(double stepHz) =>
        Quick(r => ZsrApi.zsr_set_wheel_step(r, double.IsFinite(stepHz) && stepHz > 0 ? stepHz : 0), "zsr_set_wheel_step");

    private volatile bool animateViews = true;

    /// <inheritdoc/>
    public void SetAnimateViews(bool animate) => animateViews = animate;

    /// <inheritdoc/>
    public void SetWheelZoom(bool zoom) =>
        Quick(r => ZsrApi.zsr_set_wheel_mode(r, zoom ? ZsrConst.WheelZoom : ZsrConst.WheelTune), "zsr_set_wheel_mode");

    /// <inheritdoc/>
    public void SetBandPlan(string? bandPlanJson) =>
        Quick(r => ZsrApi.zsr_set_band_plan_json(r, bandPlanJson ?? EmptyBandPlan), "zsr_set_band_plan_json");

    /// <inheritdoc/>
    public int ImportPalette(string json)
    {
        ArgumentNullException.ThrowIfNull(json);
        if (!TryEnterLive(out nint r))
        {
            return -1;
        }

        try
        {
            ZsrStatus st = ZsrApi.zsr_import_palette_json(r, json, out int index);
            if (st != ZsrStatus.Ok)
            {
                SafeLog($"palette refused: {st} {NativeJson.LastZsrError()}");
                return -1;
            }

            return index;
        }
        finally
        {
            life.ExitReadLock();
        }
    }

    /// <summary>
    /// Writes the current frame as a PNG on a thread-pool thread (never the UI thread, never the engine worker). An
    /// offscreen renderer first renders a frame there, because its snapshot uses the last rendered frame.
    /// </summary>
    public Task<EngineResult> SnapshotAsync(string pngPath)
    {
        ArgumentNullException.ThrowIfNull(pngPath);
        return Task.Run(() =>
        {
            Volatile.Write(ref lastSnapshotThreadId, Environment.CurrentManagedThreadId);
            try
            {
                // Counted, not under the lifetime lock: a snapshot can block for seconds and Dispose must never wait on
                // it. Dispose then leaves the destroy to the last snapshot to finish (FinishSnapshot).
                nint r;
                lock (snapshotGate)
                {
                    r = renderer;
                    if (r == 0)
                    {
                        return new EngineResult(EngineStatus.Unavailable, "the waterfall is closed");
                    }

                    snapshotsInFlight++;
                }

                try
                {
                    if (offscreen)
                    {
                        ZsrStatus f = ZsrApi.zsr_render_frame(r, MonotonicNowNs());
                        if (f != ZsrStatus.Ok)
                        {
                            return ToResult(f, NativeJson.LastZsrError());
                        }
                    }

                    SnapshotHoldForTest?.Invoke();
                    ZsrStatus st = ZsrApi.zsr_snapshot_png(r, pngPath);
                    return st == ZsrStatus.Ok ? EngineResult.Success : ToResult(st, NativeJson.LastZsrError());
                }
                finally
                {
                    FinishSnapshot();
                }
            }
#pragma warning disable CA1031 // Reported through the result.
            catch (Exception ex)
#pragma warning restore CA1031
            {
                return new EngineResult(EngineStatus.Internal, ex.Message);
            }
        });
    }

    /// <inheritdoc/>
    public void ResetView()
    {
        double band;
        lock (stateLock)
        {
            band = bandHz;
        }

        if (!(band > 0))
        {
            SafeLog("cannot show the whole band: its width is not known yet");
            return;
        }

        Quick(r => ZsrApi.zsr_set_view(r, 0, band, animateViews ? 1 : 0), "zsr_set_view");
        engine.Worker.PostView(0, band);
    }

    /// <summary>
    /// Owner thread only (throws elsewhere). Stops routing requests, removes the engine taps (after which no engine
    /// event reaches the renderer), destroys the renderer, then frees the callback's GCHandle. Idempotent.
    /// Never call it after an engine shutdown timeout (P5): the process is terminated instead.
    /// </summary>
    public void Dispose()
    {
        if (Thread.CurrentThread != owner)
        {
            throw new InvalidOperationException("RendererHost must be disposed on the thread that created it");
        }

        if (disposed)
        {
            return;
        }

        // On the owner thread the lifetime read lock is held only during an owner-side zsr_* call, i.e. here from a
        // renderer callback raised inline inside RenderFrameOffscreen: the write lock below could never be granted.
        if (life.IsReadLockHeld)
        {
            throw new InvalidOperationException("cannot dispose from a renderer callback");
        }

        disposed = true;
        requestsOpen = false;
        foreach (IDisposable tap in taps)
        {
            tap.Dispose();
        }

        taps = [];

        nint r;
        bool deferred;
        life.EnterWriteLock();
        try
        {
            lock (snapshotGate)
            {
                r = renderer;
                renderer = 0;
                deferred = snapshotsInFlight > 0;
                if (deferred)
                {
                    pendingDestroy = r;
                }
            }
        }
        finally
        {
            life.ExitWriteLock();
        }

        if (!deferred)
        {
            FinishDestroy(r);
        }

        GC.SuppressFinalize(this);
    }

    // The last snapshot to end posts the destroy Dispose deferred to the UI (owner) thread. If the dispatcher has gone
    // away the renderer is leaked (logged), never destroyed off its owner thread.
    private void FinishSnapshot()
    {
        nint r = 0;
        lock (snapshotGate)
        {
            snapshotsInFlight--;
            if (snapshotsInFlight == 0 && pendingDestroy != 0)
            {
                r = pendingDestroy;
                pendingDestroy = 0;
            }
        }

        if (r == 0)
        {
            return;
        }

        bool posted;
        try
        {
            posted = ui.Post(() => FinishDestroy(r));
        }
#pragma warning disable CA1031 // A dispatcher that has gone away: the renderer is leaked (logged below).
        catch (Exception ex)
#pragma warning restore CA1031
        {
            SafeLog("posting the renderer destroy failed: " + ex.Message);
            posted = false;
        }

        if (!posted)
        {
            SafeLog("the renderer was leaked: its destroy could not be posted to the UI thread");
        }
    }

    // Owner thread. zsr_destroy waits for an in-flight callback; after it returns the callback never runs again, so the
    // handle can go. If the renderer was abandoned (a callback blocked for 10 s) a dispatched callback may still run:
    // the handle is then leaked rather than freed under it.
    private void FinishDestroy(nint r)
    {
        if (Thread.CurrentThread != owner)
        {
            SafeLog("the renderer was leaked: its destroy ran on a thread that did not create it");
            return;
        }

        ZsrApi.zsr_destroy(r);
        Volatile.Write(ref destroyed, true);
        string err = NativeJson.LastZsrError();
        if (err.Length == 0)
        {
            self.Free();
        }
        else
        {
            SafeLog("zsr_destroy: " + err);
        }
    }

    /// <summary>Test seam: routes <paramref name="req"/> exactly as the renderer callback does.</summary>
    internal void InjectRequestForTest(in ZsrRequest req)
    {
        ZsrRequest copy = req;
        HandleRequest(RendererCallbacks.Copy(&copy));
    }

    /// <summary>
    /// Phase 5a P16: maps the Hz of a tune request (a click on the waterfall) to the Hz to tune to, for snapping a click to a
    /// found signal. Called on the render thread, so it must be quick and must not block or touch UI state. An exception or
    /// a result that is not finite leaves the clicked Hz. Unset: no snapping.
    /// </summary>
    public Func<double, double>? SnapTune { get; set; }

    private double SnapRequest(double hz)
    {
        Func<double, double>? snap = SnapTune;
        if (snap is null)
        {
            return hz;
        }

        try
        {
            double s = snap(hz);
            return double.IsFinite(s) ? s : hz;
        }
#pragma warning disable CA1031 // A failing snap must never lose the click: it tunes where it was made.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            SafeLog("snapping a tune request failed: " + ex.GetType().Name);
            return hz;
        }
    }

    // The render thread (via RendererCallbacks), or a test. Routes only: never blocks, never calls zse_* here.
    internal void HandleRequest(RendererRequest q)
    {
        if (!requestsOpen)
        {
            return;
        }

        switch (q.Kind)
        {
            case ZsrConst.ReqView:
                if (double.IsFinite(q.A) && double.IsFinite(q.B) && q.B > 0)
                {
                    engine.Worker.PostView(q.A, q.B);
                }

                break;
            case ZsrConst.ReqTune:
                if (double.IsFinite(q.A))
                {
                    string? vfo = q.Vfo.Length == 0 ? null : q.Vfo;
                    double hz = q.A;
                    bool exact = q.B == 1; // b = 1: a double-click (renderer ABI 3, beta.6): exactly where it was made, not snapped to the step
                    double snapped = SnapRequest(hz);
                    if (snapped != hz)
                    {
                        hz = snapped;
                        exact = true; // a found signal's centre is not moved onto the step grid again
                    }

                    (exact ? engine.TuneVfoExactAsync(vfo, hz) : engine.TuneVfoAsync(vfo, hz)).ContinueWith(t =>
                    {
                        if (!t.Result.Ok)
                        {
                            SafeLog($"tuning {vfo ?? "the centre"} to {hz} Hz: {t.Result.Status} {t.Result.Message}");
                        }
                    }, CancellationToken.None, TaskContinuationOptions.ExecuteSynchronously, TaskScheduler.Default);
                }

                break;
            case ZsrConst.ReqVfoOffset:
                if (q.Vfo.Length > 0 && double.IsFinite(q.A))
                {
                    string vfo = q.Vfo;
                    double a = q.A;
                    PostEngine(() => EngineCall(ZseApi.zse_vfo_set_offset(vfo, a), $"zse_vfo_set_offset({vfo})"));
                }

                break;
            case ZsrConst.ReqVfoBandwidth:
                if (q.Vfo.Length > 0 && double.IsFinite(q.A))
                {
                    string vfo = q.Vfo;
                    double a = q.A, b = q.B;
                    PostEngine(() =>
                    {
                        EngineCall(ZseApi.zse_vfo_set_bandwidth(vfo, a), $"zse_vfo_set_bandwidth({vfo})");

                        // An edge drag moves the reference point too (lower/upper-referenced VFOs, or the opposite edge).
                        bool known = TryGetVfoOffset(vfo, out double offset);
                        if (double.IsFinite(b) && (!known || Math.Abs(offset - b) > 0.5))
                        {
                            EngineCall(ZseApi.zse_vfo_set_offset(vfo, b), $"zse_vfo_set_offset({vfo})");
                        }
                    });
                }

                break;
            case ZsrConst.ReqSplit:
                if (double.IsFinite(q.A))
                {
                    float split = (float)q.A;
                    RaiseOnUi(() => SplitRequested, h => h(split));
                }

                break;
            case ZsrConst.ReqCursor:
                if (double.IsFinite(q.A))
                {
                    var cursor = (ZsrCursor)(int)q.A;
                    RaiseOnUi(() => CursorRequested, h => h(cursor));
                }

                break;
            case ZsrConst.ReqSelectVfo:
                if (q.Vfo.Length > 0)
                {
                    // Renderer ABI 3: a click on a receiver that isn't the selected one; the engine refuses a decoder's VFO,
                    // and the shell follows the selection through VFO_CHANGED, as for the receivers bar.
                    string vfo = q.Vfo;
                    engine.SelectVfoAsync(vfo).ContinueWith(t =>
                    {
                        if (!t.Result.Ok)
                        {
                            SafeLog($"selecting {vfo}: {t.Result.Status} {t.Result.Message}");
                        }
                    }, CancellationToken.None, TaskContinuationOptions.ExecuteSynchronously, TaskScheduler.Default);
                }

                break;
            case ZsrConst.ReqTuneStep:
                if (double.IsFinite(q.A) && Math.Round(q.A) is double n && n != 0)
                {
                    int notches = (int)Math.Clamp(n, -1000, 1000);
                    string? vfo = q.Vfo.Length == 0 ? null : q.Vfo;
                    RaiseOnUi(() => TuneStepRequested, h => h(vfo, notches));
                }

                break;
            case ZsrConst.ReqDeviceLost:
                RaiseOnUi(() => DeviceLost, h => h());
                break;
            default:
                break;
        }
    }

    private static RendererHost Create(EngineHost engine, IUiDispatcher ui, int targetKind, nint target, int widthPx,
        int heightPx, float dpiScale, int adapter)
    {
        ArgumentNullException.ThrowIfNull(engine);
        ArgumentNullException.ThrowIfNull(ui);
        var host = new RendererHost(engine, ui, targetKind == ZsrConst.TargetOffscreen);
        host.self = GCHandle.Alloc(host);
        var desc = new ZsrCreateDesc
        {
            StructSize = (uint)sizeof(ZsrCreateDesc),
            TargetKind = targetKind,
            Target = (void*)target,
            WidthPx = widthPx,
            HeightPx = heightPx,
            DpiScale = dpiScale,
            Adapter = adapter,
            Flags = 0,
            Callback = RendererCallbacks.OnRequestPointer,
            User = (void*)GCHandle.ToIntPtr(host.self),
        };
        ZsrStatus st = ZsrApi.zsr_create(in desc, out nint r);
        if (st != ZsrStatus.Ok)
        {
            string message = NativeJson.LastZsrError();
            host.self.Free();
            throw new RendererException(st, message.Length == 0 ? $"zsr_create: {st}" : message);
        }

        host.renderer = r;
        host.taps = [engine.AddTap(host.OnEngineEvent)];
        host.requestsOpen = true;
        return host;
    }

    // The engine dispatcher thread, under the engine's tap lock. zsr_* calls here only latch state; zse_* work goes to
    // the worker, except zse_fft_attach (no API lock).
    private void OnEngineEvent(EngineEvent e)
    {
        switch (e.Type)
        {
            case EngineEventType.FftRingChanged:
                // Events raised inside zse_init (before it returned) and drained by zse_shutdown are skipped; the sync
                // after init attaches the newest ring, so nothing is missed.
                if (engine.IsInitialised && !engine.IsStopping)
                {
                    Quick(AttachRing, "attaching the FFT ring");
                }

                break;
            case EngineEventType.ViewChanged:
                if (TryNumbers(e.PayloadJson, "offsetHz", "spanHz", out double off, out double span) && span > 0)
                {
                    Quick(r => ZsrApi.zsr_set_view(r, off, span, animateViews ? 1 : 0), "zsr_set_view");
                }

                break;
            case EngineEventType.FrequencyChanged:
                if (TryCentre(e.PayloadJson, out double hz, out bool locked))
                {
                    Quick(r => ZsrApi.zsr_set_center_frequency(r, hz, locked ? 1 : 0), "zsr_set_center_frequency");
                }

                break;
            case EngineEventType.SampleRateChanged:
                if (TryNumbers(e.PayloadJson, "effectiveSampleRate", "effectiveSampleRate", out double eff, out _) && eff > 0)
                {
                    // The band and the renderer's rate change together under stateLock, so the ring latch at sync
                    // (AttachRing) can never apply an older rate after this one. Lock order: lifetime, then stateLock.
                    Quick(r =>
                    {
                        lock (stateLock)
                        {
                            bandHz = eff;
                            return ZsrApi.zsr_set_sample_rate(r, eff);
                        }
                    }, "zsr_set_sample_rate");
                }

                break;
            case EngineEventType.VfoChanged:
                bool known = IsKnownVfo(e.Owner);
                Quick(r => ZsrApi.zsr_apply_vfo_event_json(r, e.PayloadJson), "zsr_apply_vfo_event_json");
                NoteVfo(e.PayloadJson);
                if (!known && IsKnownVfo(e.Owner) && StickyLabel(e.Owner) is { } sticky)
                {
                    SetLabel(e.Owner, sticky); // I2: a decoder's VFO (re-)appeared: its label comes with it
                }

                break;
            case EngineEventType.SettingChanged:
                if (IsKnownVfo(e.Owner) && StickyLabel(e.Owner) is null && TryModeLabel(e.PayloadJson, out string? label))
                {
                    SetLabel(e.Owner, label!);
                }

                break;
            case EngineEventType.EventsDropped:
                _ = SyncFromEngineAsync();
                break;
            default:
                break;
        }
    }

    // The engine worker, in the demo's refreshFromEngine order. Each piece of engine state is applied as soon as it
    // is read, under a short lifetime read lock, so the window in which an event (a VFO_CHANGED) can arrive between
    // the read and the apply, and then be overwritten by the older list, stays as short as the demo's.
    private void SyncOnWorker()
    {
        Debug.Assert(engine.Worker.IsWorkerThread, "zse_* called off the engine worker thread");
        if (Volatile.Read(ref renderer) == 0)
        {
            return;
        }

        Quick(AttachRing, "attaching the FFT ring");

        if (NativeJson.Fetch((byte* b, nuint c, out nuint n) => (int)ZseApi.zse_list_vfos(b, c, out n), out string vfosJson) != 0)
        {
            SafeLog("zse_list_vfos: " + NativeJson.LastZseError());
        }
        else
        {
            List<(string Name, double Offset)> vfos = ParseVfos(vfosJson);
            Quick(r =>
            {
                ZsrStatus st = ZsrApi.zsr_set_vfos_json(r, vfosJson);
                lock (stateLock)
                {
                    vfoOffsets.Clear();
                    foreach ((string name, double offset) in vfos)
                    {
                        vfoOffsets[name] = offset;
                    }
                }

                return st;
            }, "zsr_set_vfos_json");

            foreach ((string name, _) in vfos)
            {
                if (StickyLabel(name) is { } sticky)
                {
                    SetLabel(name, sticky);
                    continue;
                }

                if (NativeJson.Fetch((byte* b, nuint c, out nuint n) => (int)ZseApi.zse_get_value(name, "mode", b, c, out n),
                        out string mode) == 0 && TryString(mode, out string? label))
                {
                    SetLabel(name, label!);
                }
            }
        }

        if (ZseApi.zse_get_view(out double off, out double span) == ZseStatus.Ok
            && double.IsFinite(off) && double.IsFinite(span) && span > 0)
        {
            Quick(r => ZsrApi.zsr_set_view(r, off, span, 0), "zsr_set_view");
        }

        if (ZseApi.zse_get_center_frequency(out double hz, out int locked) == ZseStatus.Ok && double.IsFinite(hz))
        {
            Quick(r => ZsrApi.zsr_set_center_frequency(r, hz, locked), "zsr_set_center_frequency");
        }
    }

    // zse_fft_attach takes no API lock: legal on the worker and on the engine dispatcher thread. Caller holds the
    // lifetime read lock.
    private ZsrStatus AttachRing(nint r)
    {
        if (ZseApi.zse_fft_attach(out nint ring) != ZseStatus.Ok || ring == 0)
        {
            if (!engine.IsStopping)
            {
                SafeLog("zse_fft_attach: " + NativeJson.LastZseError());
            }

            return ZsrStatus.Ok;
        }

        ZsrStatus st = ZsrApi.zsr_attach_ring(r, ring);
        if (st != ZsrStatus.Ok)
        {
            return st;
        }

        // The band before the first SAMPLE_RATE_CHANGED this host sees: the newest frame's rate.
        // Latched and applied under stateLock (the caller already holds the lifetime lock: lifetime, then stateLock),
        // so a SAMPLE_RATE_CHANGED handled meanwhile is never overwritten by this older value.
        double sr = RingSampleRate(ring);
        lock (stateLock)
        {
            if (!(bandHz > 0) && sr > 0)
            {
                bandHz = sr;
                Check(ZsrApi.zsr_set_sample_rate(r, sr), "zsr_set_sample_rate");
            }
        }

        return ZsrStatus.Ok;
    }

    // The newest frame's sample rate, read with the ring's seqlock protocol (fft_ring.h); 0 if none or torn.
    // Header: slot_count @8 (u32), write_seq @16 (i64), slot_stride_bytes @28 (u32); slots from byte 64. Slot header:
    // seq @0 (i64), sample_rate @24 (double).
    private static double RingSampleRate(nint ring)
    {
        byte* p = (byte*)ring;
        long writeSeq = Volatile.Read(ref *(long*)(p + 16));
        uint slotCount = *(uint*)(p + 8);
        uint stride = *(uint*)(p + 28);
        if (writeSeq < 0 || slotCount == 0 || stride == 0)
        {
            return 0;
        }

        byte* slot = p + 64 + (long)((ulong)writeSeq % slotCount) * stride;
        long s1 = Volatile.Read(ref *(long*)slot);
        double sr = Volatile.Read(ref *(double*)(slot + 24));
        Interlocked.MemoryBarrier();
        long s2 = Volatile.Read(ref *(long*)slot);
        return s1 == (2 * writeSeq) + 2 && s2 == s1 && double.IsFinite(sr) && sr > 0 ? sr : 0;
    }

    private readonly Dictionary<string, string> stickyLabels = new(StringComparer.Ordinal); // under stateLock

    /// <inheritdoc/>
    public void SetVfoLabel(string vfo, string? label)
    {
        ArgumentNullException.ThrowIfNull(vfo);
        lock (stateLock)
        {
            if (label is null)
            {
                stickyLabels.Remove(vfo);
            }
            else
            {
                stickyLabels[vfo] = label;
            }
        }

        if (label is not null && IsKnownVfo(vfo))
        {
            SetLabel(vfo, label);
        }
    }

    /// <summary>The fixed label of a VFO (I2), or null.</summary>
    internal string? StickyLabel(string vfo)
    {
        lock (stateLock)
        {
            return stickyLabels.TryGetValue(vfo, out string? l) ? l : null;
        }
    }

    private void SetLabel(string vfo, string label) => Quick(r =>
    {
        SetLabel(r, vfo, label);
        return ZsrStatus.Ok;
    }, "zsr_set_vfo_label");

    private void SetLabel(nint r, string vfo, string label)
    {
        ZsrStatus st = ZsrApi.zsr_set_vfo_label(r, vfo, label);
        if (st is not ZsrStatus.Ok and not ZsrStatus.NotFound)
        {
            SafeLog($"zsr_set_vfo_label({vfo}): {NativeJson.LastZsrError()}");
        }
    }

    private void NoteVfo(string payload)
    {
        try
        {
            using var doc = JsonDocument.Parse(payload);
            JsonElement v = doc.RootElement;
            if (v.ValueKind != JsonValueKind.Object || !v.TryGetProperty("name", out JsonElement n)
                || n.ValueKind != JsonValueKind.String)
            {
                return;
            }

            string name = n.GetString()!;
            bool removed = v.TryGetProperty("removed", out JsonElement rm) && rm.ValueKind == JsonValueKind.True;
            double offset = v.TryGetProperty("offsetHz", out JsonElement o) && o.ValueKind == JsonValueKind.Number
                ? o.GetDouble()
                : 0;
            lock (stateLock)
            {
                if (removed)
                {
                    vfoOffsets.Remove(name);
                }
                else
                {
                    vfoOffsets[name] = offset;
                }
            }
        }
        catch (JsonException ex)
        {
            SafeLog("malformed VFO event: " + ex.Message);
        }
    }

    private bool IsKnownVfo(string name)
    {
        lock (stateLock)
        {
            return vfoOffsets.ContainsKey(name);
        }
    }

    private bool TryGetVfoOffset(string name, out double offset)
    {
        lock (stateLock)
        {
            return vfoOffsets.TryGetValue(name, out offset);
        }
    }

    // On the worker: reads the engine's thread-local message right after the call.
    private void EngineCall(ZseStatus st, string what)
    {
        if (st != ZseStatus.Ok)
        {
            SafeLog($"{what}: {st} {NativeJson.LastZseError()}");
        }
    }

    private void PostEngine(Action job)
    {
        engine.Worker.Invoke(() =>
        {
            job();
            return 0;
        }).ContinueWith(t =>
        {
            if (t.IsFaulted)
            {
                SafeLog("an engine request failed: " + t.Exception!.GetBaseException().Message);
            }
        }, CancellationToken.None, TaskContinuationOptions.ExecuteSynchronously, TaskScheduler.Default);
    }

    // Posts to the UI thread; each handler runs in its own try/catch, so one that throws stops nothing else.
    private void RaiseOnUi<T>(Func<T?> handler, Action<T> invoke)
        where T : Delegate
    {
        try
        {
            ui.Post(() =>
            {
                T? h = requestsOpen ? handler() : null; // stopped (or disposed) since the post: drop it
                if (h is null)
                {
                    return;
                }

                foreach (Delegate d in h.GetInvocationList())
                {
                    try
                    {
                        invoke((T)d);
                    }
#pragma warning disable CA1031 // A handler's failure is logged; the other handlers and later requests still run.
                    catch (Exception ex)
#pragma warning restore CA1031
                    {
                        SafeLog("a renderer event handler threw: " + ex.Message);
                    }
                }
            });
        }
#pragma warning disable CA1031 // A dispatcher that has gone away must not break the render thread.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            SafeLog("posting to the UI thread failed: " + ex.Message);
        }
    }

    // A quick zsr_* call under the lifetime read lock; a no-op once disposed, a failure is logged.
    private void Quick(Func<nint, ZsrStatus> call, string what)
    {
        if (!TryEnterLive(out nint r))
        {
            return;
        }

        try
        {
            Check(call(r), what);
        }
        finally
        {
            life.ExitReadLock();
        }
    }

    // As Quick, but throws: disposed is ObjectDisposedException, a failure RendererException.
    private void Checked(Func<nint, ZsrStatus> call, string what)
    {
        ObjectDisposedException.ThrowIf(!TryEnterLive(out nint r), this);

        try
        {
            ZsrStatus st = call(r);
            if (st != ZsrStatus.Ok)
            {
                throw new RendererException(st, $"{what}: {NativeJson.LastZsrError()}");
            }
        }
        finally
        {
            life.ExitReadLock();
        }
    }

    private void Check(ZsrStatus st, string what)
    {
        if (st != ZsrStatus.Ok)
        {
            SafeLog($"{what}: {st} {NativeJson.LastZsrError()}");
        }
    }

    // On success the caller holds the read lock and must exit it.
    private bool TryEnterLive(out nint r)
    {
        life.EnterReadLock();
        r = renderer;
        if (r != 0)
        {
            return true;
        }

        life.ExitReadLock();
        return false;
    }

    private void RequireOffscreen()
    {
        if (!offscreen)
        {
            throw new InvalidOperationException("only an offscreen renderer can be drawn and read back on demand");
        }
    }

    private string PaletteName(nint r, int index)
    {
        ZsrStatus st = ZsrApi.zsr_palette_name(r, index, null, 0, out nuint needed);
        if (st is not ZsrStatus.BufferTooSmall and not ZsrStatus.Ok || needed == 0 || needed > 4096)
        {
            SafeLog($"zsr_palette_name({index}): {st} {NativeJson.LastZsrError()}");
            return $"Palette {index + 1}";
        }

        byte[] buf = new byte[(int)needed];
        fixed (byte* p = buf)
        {
            st = ZsrApi.zsr_palette_name(r, index, p, (nuint)buf.Length, out needed);
        }

        if (st != ZsrStatus.Ok)
        {
            SafeLog($"zsr_palette_name({index}): {st} {NativeJson.LastZsrError()}");
            return $"Palette {index + 1}";
        }

        int len = Array.IndexOf(buf, (byte)0);
        return Encoding.UTF8.GetString(buf, 0, len < 0 ? buf.Length : len);
    }

    private static EngineResult ToResult(ZsrStatus st, string message) => new(st switch
    {
        ZsrStatus.Ok => EngineStatus.Ok,
        ZsrStatus.InvalidArg or ZsrStatus.Parse => EngineStatus.InvalidArg,
        ZsrStatus.State => EngineStatus.Unavailable,
        ZsrStatus.Device or ZsrStatus.DeviceLost => EngineStatus.Device,
        ZsrStatus.BufferTooSmall => EngineStatus.BufferTooSmall,
        ZsrStatus.NotFound => EngineStatus.NotFound,
        _ => EngineStatus.Internal,
    }, message.Length == 0 ? $"renderer error {st}" : message);

    private static List<(string Name, double Offset)> ParseVfos(string json)
    {
        var list = new List<(string, double)>();
        try
        {
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.ValueKind != JsonValueKind.Array)
            {
                return list;
            }

            foreach (JsonElement v in doc.RootElement.EnumerateArray())
            {
                if (v.ValueKind == JsonValueKind.Object && v.TryGetProperty("name", out JsonElement n)
                    && n.ValueKind == JsonValueKind.String)
                {
                    double offset = v.TryGetProperty("offsetHz", out JsonElement o) && o.ValueKind == JsonValueKind.Number
                        ? o.GetDouble()
                        : 0;
                    list.Add((n.GetString()!, offset));
                }
            }
        }
        catch (JsonException)
        {
        }

        return list;
    }

    private static bool TryNumbers(string json, string a, string b, out double x, out double y)
    {
        x = y = double.NaN;
        try
        {
            using var doc = JsonDocument.Parse(json);
            JsonElement root = doc.RootElement;
            if (root.ValueKind == JsonValueKind.Object
                && root.TryGetProperty(a, out JsonElement ea) && ea.ValueKind == JsonValueKind.Number
                && root.TryGetProperty(b, out JsonElement eb) && eb.ValueKind == JsonValueKind.Number)
            {
                x = ea.GetDouble();
                y = eb.GetDouble();
            }
        }
        catch (JsonException)
        {
        }

        return double.IsFinite(x) && double.IsFinite(y);
    }

    private static bool TryCentre(string json, out double hz, out bool locked)
    {
        hz = double.NaN;
        locked = false;
        try
        {
            using var doc = JsonDocument.Parse(json);
            JsonElement root = doc.RootElement;
            if (root.ValueKind == JsonValueKind.Object && root.TryGetProperty("hz", out JsonElement h)
                && h.ValueKind == JsonValueKind.Number)
            {
                hz = h.GetDouble();
                locked = root.TryGetProperty("locked", out JsonElement l) && l.ValueKind == JsonValueKind.True;
            }
        }
        catch (JsonException)
        {
        }

        return double.IsFinite(hz);
    }

    private static bool TryModeLabel(string json, out string? label)
    {
        label = null;
        try
        {
            using var doc = JsonDocument.Parse(json);
            JsonElement root = doc.RootElement;
            if (root.ValueKind == JsonValueKind.Object
                && root.TryGetProperty("key", out JsonElement k) && k.ValueKind == JsonValueKind.String
                && k.GetString() == "mode"
                && root.TryGetProperty("value", out JsonElement v) && v.ValueKind == JsonValueKind.String)
            {
                label = v.GetString();
            }
        }
        catch (JsonException)
        {
        }

        return label is not null;
    }

    private static bool TryString(string json, out string? value)
    {
        value = null;
        try
        {
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.ValueKind == JsonValueKind.String)
            {
                value = doc.RootElement.GetString();
            }
        }
        catch (JsonException)
        {
        }

        return value is not null;
    }

    private static string Json(Action<Utf8JsonWriter> write)
    {
        var buffer = new ArrayBufferWriter<byte>();
        using (var w = new Utf8JsonWriter(buffer, new JsonWriterOptions { Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping }))
        {
            write(w);
        }

        return Encoding.UTF8.GetString(buffer.WrittenSpan);
    }

    private void SafeLog(string message)
    {
        try
        {
            Log(message);
        }
#pragma warning disable CA1031 // Logging must never throw into the render, dispatcher or worker threads.
        catch (Exception)
#pragma warning restore CA1031
        {
        }
    }
}

/// <summary>Awaits a best-effort job and logs its failure (outside the unsafe host class: no await there).</summary>
internal static class RendererTasks
{
    public static async Task Observe(Task job, Action<string> log)
    {
        try
        {
            await job.ConfigureAwait(false);
        }
        catch (OperationCanceledException)
        {
            log("engine state not read: the engine is shutting down");
        }
#pragma warning disable CA1031 // Logged: the sync is best effort and its callers never see an exception.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            log("reading the engine state failed: " + ex.Message);
        }
    }
}
