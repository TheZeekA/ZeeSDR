// THROWAWAY spike (Task 14). --measure: runs checks (a)-(e) as far as they can be automated,
// writes <out>/metrics.json + a few PNGs, then exits.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Threading.Tasks;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;
using Windows.Foundation;
using Windows.Graphics;

namespace SpikeApp;

public sealed partial class Measure
{
    private readonly MainWindow W;
    private readonly string Out;
    private readonly Dictionary<string, object?> R = new();
    private readonly byte[] _rb = new byte[3840 * 2400 * 4];

    public Measure(MainWindow w, string outDir) { W = w; Out = outDir; }

    record struct Rc(int X, int Y, int W, int H);

    [StructLayout(LayoutKind.Sequential)] struct RECT { public int L, T, Rr, B; }
    [LibraryImport("user32.dll")] [return: MarshalAs(UnmanagedType.Bool)] private static partial bool GetClientRect(IntPtr h, out RECT r);
    [LibraryImport("user32.dll")] private static partial int GetSystemMetrics(int i);

    public async Task RunAsync()
    {
        var sw = Stopwatch.StartNew();
        try
        {
            Directory.CreateDirectory(Out);
            if (W.AppWindow.Presenter is OverlappedPresenter op) op.IsAlwaysOnTop = true;  // keep unoccluded for screen grabs
            await WaitFor(() => W.Attached || W.AttachHr != 0, 5000);
            R["attach_hr"] = $"0x{W.AttachHr:X8}";
            if (!W.Attached) throw new Exception("attach failed");
            await Task.Delay(1500);
            var st0 = Native.Stats();
            R["env"] = new Dictionary<string, object?>
            {
                ["refresh_ms"] = st0.refreshMs,
                ["refresh_hz"] = 1000.0 / st0.refreshMs,
                ["window_dpi"] = Native.GetDpiForWindow(W.Hwnd),
                ["composition_scale"] = W.Panel.CompositionScaleX,
                ["displays"] = Displays().Select(d => $"{d.OuterBounds.Width}x{d.OuterBounds.Height}@({d.OuterBounds.X},{d.OuterBounds.Y})").ToList(),
                ["os"] = Environment.OSVersion.VersionString,
                // Lock screen up => screen grabs show the lock screen and frame pacing may differ from interactive use.
                ["session_locked"] = Process.GetProcessesByName("LogonUI").Length > 0,
            };
            var only = Environment.GetEnvironmentVariable("SPIKE_ONLY");  // e.g. "ad" for perf experiments
            if (only == "ad") { await CheckAD(); await CheckHwnd(); return; }
            await ScreenGrabSanity();
            await CheckAD();
            await CheckE();
            await CheckB();
            await CheckDpi();
            await CheckC();
            await CheckHwnd();
        }
        catch (Exception ex) { R["exception"] = ex.ToString(); }
        finally
        {
            var stEnd = Native.Stats();
            R["final"] = new { stEnd.deviceRemoved, stEnd.presentErrors, stEnd.resizes, stEnd.frameIndex, stEnd.waitTimeouts };
            R["measure_seconds"] = sw.Elapsed.TotalSeconds;
            File.WriteAllText(Path.Combine(Out, "metrics.json"),
                JsonSerializer.Serialize(R, new JsonSerializerOptions { WriteIndented = true, IncludeFields = true }));
            W.Detach();
            Application.Current.Exit();
        }
    }

    // ------------------------------------------------------------------ helpers
    static async Task<bool> WaitFor(Func<bool> cond, int ms)
    {
        var sw = Stopwatch.StartNew();
        while (!cond()) { if (sw.ElapsedMilliseconds > ms) return false; await Task.Delay(10); }
        return true;
    }

    // DisplayArea.FindAll() cannot be enumerated with foreach/LINQ (CsWinRT InvalidCastException); index it.
    static List<DisplayArea> Displays() { var a = DisplayArea.FindAll(); var l = new List<DisplayArea>(); for (int i = 0; i < a.Count; i++) l.Add(a[i]); return l; }

    int ToolbarPx() => (int)Math.Round(W.Toolbar.ActualHeight * W.Panel.CompositionScaleX);

    async Task<bool> ResizePanelTo(int pw, int ph)
    {
        W.AppWindow.ResizeClient(new SizeInt32(pw, ph + ToolbarPx()));
        bool lay = await WaitFor(() => { var (w, h, _) = W.PanelPhysical(); return Math.Abs(w - pw) <= 1 && Math.Abs(h - ph) <= 1; }, 2000);
        bool bb = await WaitFor(() => { var s = Native.Stats(); var (w, h, _) = W.PanelPhysical(); return s.bbW == w && s.bbH == h; }, 1000);
        return lay && bb;
    }

    Rc PanelRect()
    {
        var p = W.Panel.TransformToVisual(null).TransformPoint(new Point(0, 0));
        double s = W.Panel.XamlRoot.RasterizationScale;
        var pt = new Native.POINT();
        Native.ClientToScreen(W.Hwnd, ref pt);
        var (w, h, _) = W.PanelPhysical();
        return new Rc(pt.X + (int)Math.Round(p.X * s), pt.Y + (int)Math.Round(p.Y * s), w, h);
    }

    static Rc ClipToScreen(Rc r)
    {
        int vx = GetSystemMetrics(76), vy = GetSystemMetrics(77), vw = GetSystemMetrics(78), vh = GetSystemMetrics(79);
        int x0 = Math.Max(r.X, vx), y0 = Math.Max(r.Y, vy);
        int x1 = Math.Min(r.X + r.W, vx + vw), y1 = Math.Min(r.Y + r.H, vy + vh);
        return new Rc(x0, y0, Math.Max(0, x1 - x0), Math.Max(0, y1 - y0));
    }

    // Grab source: GDI screen grab (what the user sees) when it matches the readback; otherwise
    // PrintWindow(PW_RENDERFULLCONTENT) on our window (still works when the session is locked).
    bool _useWindowGrab;
    readonly byte[] _wg = new byte[4000 * 2600 * 4];
    [LibraryImport("user32.dll")] [return: MarshalAs(UnmanagedType.Bool)] private static partial bool GetWindowRect(IntPtr h, out RECT r);

    byte[] Grab(Rc r) => _useWindowGrab ? WindowGrab(r) : ScreenGrab(r);

    static unsafe byte[] ScreenGrab(Rc r)
    {
        var buf = new byte[r.W * r.H * 4];
        fixed (byte* p = buf) if (Native.sr_screen_grab(r.X, r.Y, r.W, r.H, p) != 0) throw new Exception("screen grab failed");
        return buf;
    }

    // Crops screen-space rect r out of a PrintWindow capture; pixels outside the window are mid-gray.
    unsafe byte[] WindowGrab(Rc r)
    {
        int ww, wh, rc;
        fixed (byte* p = _wg) rc = Native.sr_window_grab(W.Hwnd, p, _wg.Length, out ww, out wh);
        if (rc != 0) throw new Exception($"window grab failed {rc}");
        GetWindowRect(W.Hwnd, out var wr);
        var buf = new byte[r.W * r.H * 4];
        Array.Fill(buf, (byte)128);
        for (int y = 0; y < r.H; y++)
        {
            int sy = r.Y + y - wr.T;
            if (sy < 0 || sy >= wh) continue;
            int x0 = Math.Max(0, wr.L - r.X), x1 = Math.Min(r.W, wr.L + ww - r.X);
            if (x1 <= x0) continue;
            Buffer.BlockCopy(_wg, (sy * ww + (r.X + x0 - wr.L)) * 4, buf, (y * r.W + x0) * 4, (x1 - x0) * 4);
        }
        return buf;
    }

    unsafe (byte[] buf, SrReadbackInfo info, int rc) ReadbackSync()
    {
        int rc;
        SrReadbackInfo info;
        fixed (byte* p = _rb) rc = Native.sr_readback(p, _rb.Length, out info);
        var buf = rc == 1 ? _rb.AsSpan(0, info.w * info.h * 4).ToArray() : Array.Empty<byte>();
        return (buf, info, rc);
    }

    Task<(byte[] buf, SrReadbackInfo info, int rc)> Readback() => Task.Run(ReadbackSync);

    unsafe (byte[] buf, SrReadbackInfo info, int rc) PaletteReadback(int id)
    {
        int rc;
        SrReadbackInfo info;
        fixed (byte* p = _rb) rc = Native.sr_set_palette_readback(id, p, _rb.Length, out info);
        var buf = rc == 1 ? _rb.AsSpan(0, info.w * info.h * 4).ToArray() : Array.Empty<byte>();
        return (buf, info, rc);
    }

    struct Cls { public long Total, Magenta, Black, Green, Orange, Gray; public double F(long n) => Total == 0 ? 0 : (double)n / Total; }

    // BGRA. Classifies pixels in [x0,x1) x [y0,y1) of a w-wide buffer, every `step` pixels.
    static Cls Classify(byte[] b, int w, int x0, int y0, int x1, int y1, int step = 1)
    {
        var c = new Cls();
        for (int y = y0; y < y1; y += step)
            for (int x = x0; x < x1; x += step)
            {
                int i = (y * w + x) * 4;
                int B = b[i], G = b[i + 1], Rr = b[i + 2];
                c.Total++;
                if (Rr >= 235 && G <= 30 && B >= 235) c.Magenta++;
                if (Rr <= 4 && G <= 4 && B <= 4) c.Black++;
                if (G >= 230 && Rr <= 40 && B <= 40) c.Green++;
                if (Rr >= 240 && G >= 100 && G <= 156 && B <= 30) c.Orange++;
                if (Math.Abs(Rr - G) <= 2 && Math.Abs(G - B) <= 2) c.Gray++;
            }
        return c;
    }

    static (int x0, int y0, int x1, int y1, long n) BBox(byte[] b, int w, int h, Func<int, int, int, bool> pred)
    {
        int x0 = int.MaxValue, y0 = int.MaxValue, x1 = -1, y1 = -1; long n = 0;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
            {
                int i = (y * w + x) * 4;
                if (!pred(b[i + 2], b[i + 1], b[i])) continue;
                n++; x0 = Math.Min(x0, x); y0 = Math.Min(y0, y); x1 = Math.Max(x1, x); y1 = Math.Max(y1, y);
            }
        return (x0, y0, x1, y1, n);
    }

    static object StatsObj(SrStats s) => new
    {
        s.wallSec, s.frames, fps = s.frames / Math.Max(1e-9, s.wallSec), s.p50Ms, s.p95Ms, s.p99Ms, s.maxMs, s.meanMs,
        s.refreshMs, p99_over_refresh = s.p99Ms / s.refreshMs, s.lateFrames, s.cpuPct, s.busyPct, s.bbW, s.bbH, s.scale,
        s.frameStatsOk, s.presentCountDelta, s.presentRefreshCountDelta, s.syncRefreshCountDelta, s.deviceRemoved,
        s.presentErrors, s.waitTimeouts, s.waitPct, s.presentPct, s.bufferCount, s.maxLatency, s.presentSync, s.adapter, s.cpuCyclesPct, s.selfCapHz,
    };

    async Task<SrStats> Window(int ms)
    {
        Native.sr_reset_stats();
        await Task.Delay(ms);
        return Native.Stats();
    }

    void SaveCrop(string name, byte[] buf, int w, int h, int x, int y, int cw, int ch)
    {
        x = Math.Clamp(x, 0, w - 1); y = Math.Clamp(y, 0, h - 1);
        cw = Math.Min(cw, w - x); ch = Math.Min(ch, h - y);
        Native.WritePng(Path.Combine(Out, name), buf, w, x, y, cw, ch);
    }

    // ------------------------------------------------------------------ sanity: does a grab see the swap chain?
    (double diff, double black, bool valid) CompareGrab(byte[] rb, SrReadbackInfo info, int rc, byte[] g, Rc r)
    {
        // Mean abs diff over a central 256x256 block (away from the XAML overlay in the top-left).
        int cx = r.W / 2 - 128, cy = r.H / 2 - 128; double diff = 0; long n = 0;
        if (rc == 1 && info.w == r.W && info.h == r.H)
            for (int y = cy; y < cy + 256; y++)
                for (int x = cx; x < cx + 256; x++)
                    for (int k = 0; k < 3; k++) { int i = (y * r.W + x) * 4 + k; diff += Math.Abs(rb[i] - g[i]); n++; }
        var c = Classify(g, r.W, 0, 0, r.W, r.H, 4);
        double d = n > 0 ? diff / n : -1;
        return (d, c.F(c.Black), n > 0 && d < 12 && c.F(c.Black) < 0.01);
    }

    async Task ScreenGrabSanity()
    {
        var r = PanelRect();
        var (rb, info, rc) = await Readback();
        var sg = ScreenGrab(r);
        var wg = WindowGrab(r);
        Directory.CreateDirectory(Path.Combine(Out, "debug"));
        if (rc == 1) Native.WritePng(Path.Combine(Out, "debug", "sanity_readback.png"), rb, info.w, 0, 0, info.w, info.h);
        Native.WritePng(Path.Combine(Out, "debug", "sanity_screengrab.png"), sg, r.W, 0, 0, r.W, r.H);
        Native.WritePng(Path.Combine(Out, "debug", "sanity_windowgrab.png"), wg, r.W, 0, 0, r.W, r.H);
        var s = CompareGrab(rb, info, rc, sg, r);
        var w = CompareGrab(rb, info, rc, wg, r);
        _useWindowGrab = !s.valid && w.valid;
        R["grab_sanity"] = new
        {
            panel_rect = r, readback_rc = rc, readback_size = $"{info.w}x{info.h}",
            screen = new { mean_abs_diff_center = s.diff, black_frac = s.black, s.valid },
            window = new { mean_abs_diff_center = w.diff, black_frac = w.black, w.valid },
            source_used = s.valid ? "screen (GDI BitBlt)" : w.valid ? "window (PrintWindow PW_RENDERFULLCONTENT)" : "none valid",
        };
    }

    // ------------------------------------------------------------------ (a) smoothness + (d) CPU at 1080p
    async Task CheckAD()
    {
        bool sized = await ResizePanelTo(1920, 1080);
        await Task.Delay(1000);
        var s = await Window(10_000);
        R["a_d_1080p"] = new
        {
            sized_exactly = sized, stats = StatsObj(s),
            a_pass = s.p99Ms < 1.5 * s.refreshMs, d_pass = s.cpuCyclesPct < 5.0 && s.cpuPct < 5.0,
        };
        // Mitigation run: app-side pacing 3% below the observed present rate (only meaningful when an external
        // frame cap holds the present rate below refresh and the driver spins inside Present()).
        double observedHz = s.frames / Math.Max(1e-9, s.wallSec), refreshHz = 1000.0 / s.refreshMs;
        int capHz = (int)Math.Floor(Math.Min(observedHz, refreshHz) * 0.97);
        Native.sr_set_self_cap(capHz);
        await Task.Delay(500);
        var sCap = await Window(10_000);
        Native.sr_set_self_cap(0);
        R["a_d_1080p_selfpaced"] = new
        {
            self_cap_hz = capHz, stats = StatsObj(sCap),
            a_pass = sCap.p99Ms < 1.5 * sCap.refreshMs, d_pass = sCap.cpuCyclesPct < 5.0,
        };
        // Extra data points (not part of the pass criteria).
        Native.sr_set_fft_rate(60);
        var s60 = await Window(5_000);
        Native.sr_set_fft_rate(20);
        bool big = await ResizePanelTo(3200, 1800);
        await Task.Delay(500);
        var sBig = await Window(5_000);
        R["extra"] = new
        {
            fft60hz_1080p = StatsObj(s60),
            panel_3200x1800 = new { sized_exactly = big, stats = StatsObj(sBig) },
        };
        await ResizePanelTo(1920, 1080);
    }

    // ------------------------------------------------------------------ (e) palette switch recolours whole history next frame
    async Task CheckE()
    {
        // The palette switch and the readback request go to native as ONE request (same lock), so the
        // readback lands on the first frame the render thread starts after the switch. We require that
        // frame to be the one on which the new LUT was first used (retry if the request raced a frame).
        (byte[] buf, SrReadbackInfo info, int rc) a1 = default, a2 = default, b = default;
        int attempts = 0;
        do
        {
            attempts++;
            W.SetPalette(0);
            await Task.Delay(300);
            a1 = await Readback();
            a2 = await Readback();
            b = PaletteReadback(1);  // palette switch + readback in one native request
            W.SetPalette(1);         // keep the UI button in sync (re-uploads the same LUT next frame)
        } while (attempts < 5 && b.info.frameIndex != b.info.paletteAppliedFrame);
        int w = b.info.w, h = b.info.h, band = 64;

        var lutA = new byte[1024];
        unsafe { fixed (byte* p = lutA) Native.sr_get_lut(0, p); }
        // Recover normalised level n in [0,1] per pixel: Aurora via nearest LUT entry, Grayscale via G.
        double[] InvAurora(byte[] buf) => Rows(buf, w, h - band, h, (r, g, bb) =>
        {
            int best = 0, bd = int.MaxValue;
            for (int k = 0; k < 256; k++)
            {
                int dr = r - lutA[k * 4], dg = g - lutA[k * 4 + 1], db = bb - lutA[k * 4 + 2], d = dr * dr + dg * dg + db * db;
                if (d < bd) { bd = d; best = k; }
            }
            return best / 255.0;
        });
        double[] InvGray(byte[] buf) => Rows(buf, w, h - band, h, (r, g, bb) => g / 255.0);
        double corrBaseline = Corr(InvAurora(a1.buf), InvAurora(a2.buf));
        double corrSwitch = Corr(InvAurora(a2.buf), InvGray(b.buf));

        var cA = Classify(a2.buf, w, 0, h - band, w, h);
        var cB = Classify(b.buf, w, 0, h - band, w, h);
        var cBAll = Classify(b.buf, w, 0, 0, w, h, 2);
        // 0 = applied to the frame that was in flight when the request arrived (it had not reached the palette
        // step yet), 1 = applied to the first frame started after the request. Either way: "next frame".
        long latency = b.info.paletteAppliedFrame - b.info.requestFrame;
        SaveCrop("palette_aurora.png", a2.buf, w, h, 0, h - 256, 512, 256);
        SaveCrop("palette_grayscale.png", b.buf, w, h, 0, h - 256, 512, 256);
        W.SetPalette(2);
        var em = await Readback();
        SaveCrop("palette_ember.png", em.buf, em.info.w, em.info.h, 0, em.info.h - 256, 512, 256);
        W.SetPalette(0);
        R["e_palette"] = new
        {
            readback_rcs = new[] { a1.rc, a2.rc, b.rc }, attempts,
            request_frame = b.info.requestFrame, palette_applied_frame = b.info.paletteAppliedFrame, readback_frame = b.info.frameIndex,
            apply_latency_frames = latency,
            oldest_band_rows = band,
            gray_frac_oldest_rows_before = cA.F(cA.Gray), gray_frac_oldest_rows_after = cB.F(cB.Gray),
            gray_frac_whole_frame_after = cBAll.F(cBAll.Gray),
            level_corr_baseline_aurora_vs_aurora = corrBaseline, level_corr_aurora_vs_grayscale = corrSwitch,
            pass = b.rc == 1 && latency <= 1 && b.info.frameIndex == b.info.paletteAppliedFrame
                   && cB.F(cB.Gray) > 0.99 && cBAll.F(cBAll.Gray) > 0.99 && cA.F(cA.Gray) < 0.05 && corrSwitch > corrBaseline - 0.05,
        };
    }

    static double[] Rows(byte[] b, int w, int y0, int y1, Func<int, int, int, double> f)
    {
        var v = new double[(y1 - y0) * w];
        for (int y = y0, k = 0; y < y1; y++) for (int x = 0; x < w; x++, k++) { int i = (y * w + x) * 4; v[k] = f(b[i + 2], b[i + 1], b[i]); }
        return v;
    }

    static double Corr(double[] a, double[] b)
    {
        int n = Math.Min(a.Length, b.Length); if (n == 0) return double.NaN;
        double ma = 0, mb = 0; for (int i = 0; i < n; i++) { ma += a[i]; mb += b[i]; } ma /= n; mb /= n;
        double sab = 0, saa = 0, sbb = 0;
        for (int i = 0; i < n; i++) { double da = a[i] - ma, db = b[i] - mb; sab += da * db; saa += da * da; sbb += db * db; }
        return sab / Math.Sqrt(saa * sbb);
    }

    // ------------------------------------------------------------------ (b) resize
    sealed class Sample { public double T; public bool AtTarget; public double InMag, InBlack, FullMag, FullBlack; }

    List<Sample> SampleWhile(Func<Rc> fullRect, Func<Rc> interiorRect, Func<(int w, int h)> targetClient, int durationMs)
    {
        var list = new List<Sample>();
        var sw = Stopwatch.StartNew();
        while (sw.ElapsedMilliseconds < durationMs)
        {
            var full = ClipToScreen(fullRect());
            var inner = interiorRect();
            if (full.W <= 0 || full.H <= 0) continue;
            byte[] g = Grab(full);
            GetClientRect(W.Hwnd, out var cr);
            var tc = targetClient();
            var cf = Classify(g, full.W, 0, 0, full.W, full.H, 3);
            int ix0 = Math.Clamp(inner.X - full.X, 0, full.W), iy0 = Math.Clamp(inner.Y - full.Y, 0, full.H);
            int ix1 = Math.Clamp(inner.X + inner.W - full.X, 0, full.W), iy1 = Math.Clamp(inner.Y + inner.H - full.Y, 0, full.H);
            var ci = Classify(g, full.W, ix0, iy0, ix1, iy1, 3);
            list.Add(new Sample
            {
                T = sw.Elapsed.TotalMilliseconds, AtTarget = cr.Rr - cr.L == tc.w && cr.B - cr.T == tc.h,
                InMag = ci.F(ci.Magenta), InBlack = ci.F(ci.Black), FullMag = cf.F(cf.Magenta), FullBlack = cf.F(cf.Black),
            });
        }
        return list;
    }

    static object Summ(List<Sample> s)
    {
        const double thr = 0.002;
        var bad = s.Where(x => x.InMag > thr || x.InBlack > thr).ToList();
        var edge = s.Where(x => x.AtTarget && (x.FullMag > thr || x.FullBlack > thr)).ToList();
        return new
        {
            samples = s.Count,
            sample_rate_hz = s.Count / Math.Max(1e-3, (s.LastOrDefault()?.T ?? 0) / 1000.0),
            interior_flash_samples = bad.Count,
            interior_max_magenta = s.Count > 0 ? s.Max(x => x.InMag) : 0, interior_max_black = s.Count > 0 ? s.Max(x => x.InBlack) : 0,
            edge_gap_samples_after_window_resized = edge.Count,
            edge_max_magenta = s.Count > 0 ? s.Where(x => x.AtTarget).Select(x => x.FullMag).DefaultIfEmpty(0).Max() : 0,
            edge_max_black = s.Count > 0 ? s.Where(x => x.AtTarget).Select(x => x.FullBlack).DefaultIfEmpty(0).Max() : 0,
            edge_gap_last_seen_ms = edge.Count > 0 ? edge.Max(x => x.T) : 0,
        };
    }

    async Task CheckB()
    {
        W.SetPalette(0);  // Aurora has no pure black and no magenta
        var results = new Dictionary<string, object?>();
        foreach (bool sync in new[] { true, false })
        {
            Native.sr_set_sync_resize(sync ? 1 : 0);
            await ResizePanelTo(1600, 900);
            await Task.Delay(300);
            var steps = new List<object>();
            var sizes = new (int w, int h)[] { (1200, 700), (2400, 1300), (800, 500), (1920, 1080), (3000, 1600), (1280, 720), (1600, 900) };
            int tb = ToolbarPx();
            foreach (var (pw, ph) in sizes)
            {
                var before = PanelRect();
                var target = new Rc(before.X, before.Y, pw, ph);
                var inner = new Rc(before.X, before.Y, Math.Min(before.W, pw), Math.Min(before.H, ph));
                var sampler = Task.Run(() => SampleWhile(() => target, () => inner, () => (pw, ph + tb), 600));
                W.AppWindow.ResizeClient(new SizeInt32(pw, ph + tb));
                var samples = await sampler;
                bool settled = await WaitFor(() => { var s = Native.Stats(); var (w, h, _) = W.PanelPhysical(); return s.bbW == w && s.bbH == h && Math.Abs(w - pw) <= 1; }, 1500);
                var st = Native.Stats();
                var (lw, lh, _) = W.PanelPhysical();
                var rb = await Readback();
                var crb = rb.rc == 1 ? Classify(rb.buf, rb.info.w, 0, 0, rb.info.w, rb.info.h, 4) : new Cls();
                var gfull = Grab(ClipToScreen(PanelRect()));
                var cg = Classify(gfull, ClipToScreen(PanelRect()).W, 0, 0, ClipToScreen(PanelRect()).W, ClipToScreen(PanelRect()).H, 4);
                steps.Add(new
                {
                    from = $"{before.W}x{before.H}", to = $"{pw}x{ph}", settled, panel_px = $"{lw}x{lh}", bb = $"{st.bbW}x{st.bbH}",
                    bb_matches_panel = st.bbW == lw && st.bbH == lh,
                    readback_black_frac = crb.F(crb.Black), settled_screen_magenta_frac = cg.F(cg.Magenta), settled_screen_black_frac = cg.F(cg.Black),
                    transition = Summ(samples),
                });
            }
            // Drag emulation: 60 resizes ~16 ms apart (window edge being dragged), sampled continuously.
            await ResizePanelTo(1200, 700);
            var dragTarget = new Rc(PanelRect().X, PanelRect().Y, 2000, 1150);
            var dragInner = new Rc(PanelRect().X, PanelRect().Y, 1200, 700);
            int cw = 0, ch = 0;
            var dragSampler = Task.Run(() => SampleWhile(() => dragTarget, () => dragInner, () => (cw, ch), 1500));
            for (int i = 0; i <= 60; i++)
            {
                int pw = 1200 + (2000 - 1200) * i / 60, ph = 700 + (1150 - 700) * i / 60;
                cw = pw; ch = ph + tb;
                W.AppWindow.ResizeClient(new SizeInt32(cw, ch));
                await Task.Delay(16);
            }
            var drag = await dragSampler;
            await WaitFor(() => Native.Stats().bbW == W.PanelPhysical().w, 1000);
            var stDrag = Native.Stats();
            results[sync ? "sync_resize" : "async_resize"] = new
            {
                steps,
                drag = Summ(drag),
                device_removed = stDrag.deviceRemoved, present_errors = stDrag.presentErrors,
            };
        }
        Native.sr_set_sync_resize(1);
        await ResizePanelTo(1920, 1080);
        R["b_resize"] = results;
    }

    // ------------------------------------------------------------------ (b) DPI change (needs >= 2 displays with different scale)
    async Task CheckDpi()
    {
        var displays = Displays();
        var here = DisplayArea.GetFromWindowId(W.AppWindow.Id, DisplayAreaFallback.Nearest);
        var moves = new List<object>();
        foreach (var d in displays)
        {
            if (d.DisplayId.Value == here.DisplayId.Value) continue;
            int scaleEv = W.ScaleChangedEvents;
            float s0 = W.Panel.CompositionScaleX;
            W.AppWindow.Move(new PointInt32(d.WorkArea.X + 40, d.WorkArea.Y + 40));
            await Task.Delay(2000);
            var st = Native.Stats();
            var (pw, ph, s1) = W.PanelPhysical();
            var rb = await Readback();
            var c = rb.rc == 1 ? Classify(rb.buf, rb.info.w, 0, 0, rb.info.w, rb.info.h, 4) : new Cls();
            moves.Add(new
            {
                display = $"{d.OuterBounds.Width}x{d.OuterBounds.Height}", scale_before = s0, scale_after = s1,
                scale_events = W.ScaleChangedEvents - scaleEv, bb = $"{st.bbW}x{st.bbH}", panel_px = $"{pw}x{ph}",
                bb_matches = st.bbW == pw && st.bbH == ph, matrix_scale = st.scale, readback_black = c.F(c.Black), st.deviceRemoved,
            });
            W.AppWindow.Move(new PointInt32(here.WorkArea.X + 40, here.WorkArea.Y + 40));
            await Task.Delay(1500);
        }
        R["b_dpi"] = new { displays = displays.Count, moves, automated = moves.Count > 0 };
    }

    // ------------------------------------------------------------------ (c) flyout / tooltip airspace
    async Task CheckC()
    {
        var pr = PanelRect();
        double s = W.Panel.CompositionScaleX;
        var f = W.ShowTestFlyout();
        await Task.Delay(1000);
        var g = Grab(pr);
        Native.WritePng(Path.Combine(Out, "debug", "flyout_grab.png"), g, pr.W, 0, 0, pr.W, pr.H);
        var bb = BBox(g, pr.W, pr.H, (r, gg, b) => gg >= 230 && r <= 40 && b <= 40);
        var flyPopups = PopupScan((r, gg, b) => gg >= 230 && r <= 40 && b <= 40, "flyout", pr);
        var rb = await Readback();
        var crb = rb.rc == 1 ? Classify(rb.buf, rb.info.w, 0, 0, rb.info.w, rb.info.h, 2) : new Cls();
        double expected = 320 * 160 * s * s;
        if (bb.n > 0) SaveCrop("flyout_over_panel.png", g, pr.W, pr.H, bb.x0 - 80, bb.y0 - 80, bb.x1 - bb.x0 + 160, bb.y1 - bb.y0 + 160);
        f.Hide();
        await Task.Delay(400);

        // Tooltip opened programmatically (hover behaviour itself is a human check).
        var tt = new ToolTip
        {
            Content = new Border { Width = 240, Height = 60, Background = new SolidColorBrush(Windows.UI.Color.FromArgb(255, 255, 128, 0)) },
            PlacementRect = new Rect(600, 400, 1, 1),
        };
        ToolTipService.SetToolTip(W.Panel, tt);
        tt.IsOpen = true;
        await Task.Delay(1000);
        bool ttOpen = tt.IsOpen;
        var g2 = Grab(pr);
        Native.WritePng(Path.Combine(Out, "debug", "tooltip_grab.png"), g2, pr.W, 0, 0, pr.W, pr.H);
        var ttPopups = PopupScan((r, gg, b) => r >= 240 && gg >= 100 && gg <= 156 && b <= 30, "tooltip", pr);
        var bb2 = BBox(g2, pr.W, pr.H, (r, gg, b) => r >= 240 && gg >= 100 && gg <= 156 && b <= 30);
        if (bb2.n > 0) SaveCrop("tooltip_over_panel.png", g2, pr.W, pr.H, bb2.x0 - 60, bb2.y0 - 60, bb2.x1 - bb2.x0 + 120, bb2.y1 - bb2.y0 + 120);
        tt.IsOpen = false;
        ToolTipService.SetToolTip(W.Panel, "WinUI tooltip over the swap chain (airspace check)");
        double expected2 = 240 * 60 * s * s;
        R["c_airspace"] = new
        {
            flyout = new
            {
                green_px_on_screen = bb.n, expected_px = expected, coverage = bb.n / expected,
                bbox = bb.n > 0 ? $"({bb.x0},{bb.y0})-({bb.x1},{bb.y1}) in panel px" : "none",
                green_px_in_swapchain_backbuffer = crb.Green, other_process_windows = flyPopups.list,
                pass = bb.n / expected > 0.9 && crb.Green == 0,
            },
            tooltip = new
            {
                is_open_after_1s = ttOpen, orange_px_on_screen = bb2.n, expected_px = expected2, coverage = bb2.n / expected2,
                other_process_windows = ttPopups.list,
                // WinUI 3 tooltips are windowed popups (own top-level HWND above the main window), so they never
                // share a surface with the swap chain; accept either in-window or popup-window evidence.
                rendered_in = bb2.n / expected2 > 0.9 ? "main window" : ttPopups.bestPx / expected2 > 0.9 ? "separate popup HWND" : "not found",
                bbox = bb2.n > 0 ? $"({bb2.x0},{bb2.y0})-({bb2.x1},{bb2.y1}) in panel px" : "none",
                pass = bb2.n / expected2 > 0.9 || (ttPopups.bestPx / expected2 > 0.9 && ttPopups.bestOverlap > 0.9),
            },
        };
    }
}

public sealed partial class Measure
{
    // Same renderer on a plain Win32 HWND flip swap chain (no XAML), 1920x1080, to tell
    // SwapChainPanel-hosting effects apart from driver/system effects.
    async Task CheckHwnd()
    {
        var (rc, s) = await Task.Run(() => { int r = Native.sr_hwnd_test(1920, 1080, 10, out var st); return (r, st); });
        R["hwnd_comparison_1080p"] = new { rc, stats = StatsObj(s) };
    }
}

public sealed partial class Measure
{
    // Our process's other visible top-level windows (WinUI windowed popups show up here) and how many
    // pixels matching `pred` each contains, via PrintWindow. Tells us whether a popup lives inside the main
    // window's composition tree or in its own HWND.
    delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc cb, IntPtr l);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr h, System.Text.StringBuilder sb, int n);

    unsafe (List<object> list, long bestPx, double bestOverlap) PopupScan(Func<int, int, int, bool> pred, string tag, Rc panel)
    {
        var res = new List<object>();
        long bestPx = 0; double bestOverlap = 0;
        uint me = (uint)Environment.ProcessId;
        var hs = new List<IntPtr>();
        EnumWindows((h, _) => { GetWindowThreadProcessId(h, out uint pid); if (pid == me && IsWindowVisible(h) && h != W.Hwnd) hs.Add(h); return true; }, IntPtr.Zero);
        foreach (var h in hs)
        {
            var sb = new System.Text.StringBuilder(256);
            GetClassName(h, sb, 256);
            GetWindowRect(h, out var wr);
            int ww, wh, rc;
            fixed (byte* p = _wg) rc = Native.sr_window_grab(h, p, _wg.Length, out ww, out wh);
            long n = 0;
            if (rc == 0)
            {
                var buf = _wg.AsSpan(0, ww * wh * 4).ToArray();
                n = BBox(buf, ww, wh, pred).n;
                if (n > 0) Native.WritePng(Path.Combine(Out, "debug", $"popup_{tag}_{h}.png"), buf, ww, 0, 0, ww, wh);
            }
            int ox = Math.Max(0, Math.Min(wr.Rr, panel.X + panel.W) - Math.Max(wr.L, panel.X));
            int oy = Math.Max(0, Math.Min(wr.B, panel.Y + panel.H) - Math.Max(wr.T, panel.Y));
            double overlap = (double)ox * oy / Math.Max(1, (wr.Rr - wr.L) * (wr.B - wr.T));
            if (n > 0) Native.WritePng(Path.Combine(Out, $"{tag}_popup_window.png"), _wg, ww, 0, 0, ww, wh);
            if (n > bestPx) { bestPx = n; bestOverlap = overlap; }
            res.Add(new { hwnd = h.ToString(), cls = sb.ToString(), rect = $"({wr.L},{wr.T})-({wr.Rr},{wr.B})", grab_rc = rc, matching_px = n, fraction_of_popup_over_panel = overlap });
        }
        return (res, bestPx, bestOverlap);
    }
}
