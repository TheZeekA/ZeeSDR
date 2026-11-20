// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Concurrent;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json;
using ZeeSDR.Native.Engine;
using ZeeSDR.Native.Interop;
using ZeeSDR.Native.Render;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Waterfall;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Native.Tests;

/// <summary>
/// RendererHost on the shared engine (<see cref="EngineFixture"/>: File source running) with an offscreen WARP
/// renderer. Each test creates and disposes its renderer on the test thread (the renderer's owner thread), so the
/// tests are synchronous: an await could resume on another thread, where Dispose throws.
/// </summary>
[TestClass]
public class RendererHostTests
{
    private const int Width = 640;
    private const int Height = 360;
    private static readonly TimeSpan Wait = TimeSpan.FromSeconds(5);
    private static readonly Stopwatch PointerClock = Stopwatch.StartNew();
    private static readonly string[] BuiltInPalettes = ["Aurora", "Ember", "Ocean", "Viridis", "Turbo", "Grayscale", "Cividis"];

    public TestContext TestContext { get; set; } = null!;

    private CancellationToken Ct => TestContext.CancellationToken;

    private static EngineHost Host => EngineFixture.Host;

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void IngestsFramesFromEngine()
    {
        RendererHost r = Create();
        try
        {
            Await(r.SyncFromEngineAsync(), TimeSpan.FromSeconds(15), "SyncFromEngineAsync");
            RenderUntilIngested(r);

            (byte[] bgra, int w, int h) = r.ReadPixels();
            Assert.AreEqual(Width, w);
            Assert.AreEqual(Height, h);
            Assert.AreEqual(w * h * 4, bgra.Length);
            int differing = 0;
            for (int i = 0; i < bgra.Length; i += 4)
            {
                // Night #0B1020 is B=0x20 G=0x10 R=0x0B in BGRA.
                int d = Math.Max(Math.Abs(bgra[i] - 0x20), Math.Max(Math.Abs(bgra[i + 1] - 0x10), Math.Abs(bgra[i + 2] - 0x0B)));
                if (d > 24)
                {
                    differing++;
                }
            }

            Assert.IsGreaterThanOrEqualTo(w * h / 100, differing, $"{differing} of {w * h} pixels differ from Night");
        }
        finally
        {
            r.Dispose();
        }
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void TuneRequestReachesEngine()
    {
        RendererHost r = Create();
        try
        {
            Await(EngineFixture.ResetVfoAsync(Ct), TimeSpan.FromSeconds(20), "ResetVfoAsync");
            int mark = EngineFixture.Events.Mark;
            r.InjectRequestForTest(Request(ZsrConst.ReqTune, 100_200_000, 0, "Radio"));
            EngineFixture.Events.WaitFor(e => e.Type == EngineEventType.VfoChanged && e.Owner == "Radio"
                && Offset(e.PayloadJson) is double off && Math.Abs(off - 200_000) <= 1, Wait, mark, Ct);
        }
        finally
        {
            r.Dispose();
        }
    }

    /// <summary>Beta.6: a double-click (TUNE with b = 1) lands exactly where it was made, not on the step's grid.</summary>
    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void DoubleClickTuneIsExact()
    {
        RendererHost r = Create();
        try
        {
            Await(EngineFixture.ResetVfoAsync(Ct), TimeSpan.FromSeconds(20), "ResetVfoAsync");
            int mark = EngineFixture.Events.Mark;
            r.InjectRequestForTest(Request(ZsrConst.ReqTune, 100_212_345, 1, "Radio"));
            EngineFixture.Events.WaitFor(e => e.Type == EngineEventType.VfoChanged && e.Owner == "Radio"
                && Offset(e.PayloadJson) is double off && Math.Abs(off - 212_345) <= 1, Wait, mark, Ct);

            mark = EngineFixture.Events.Mark;
            r.InjectRequestForTest(Request(ZsrConst.ReqTune, 100_312_345, 0, "Radio")); // b = 0: snapped as before
            EngineFixture.Events.WaitFor(e => e.Type == EngineEventType.VfoChanged && e.Owner == "Radio"
                && Offset(e.PayloadJson) is double off && Math.Abs(off - 312_345) > 1, Wait, mark, Ct);
        }
        finally
        {
            r.Dispose();
        }
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void SelectVfoRequestSelectsTheReceiver()
    {
        // Renderer ABI 3: a click on a receiver that isn't the selected one asks for zse_select_vfo.
        RendererHost r = Create();
        try
        {
            EngineFixture.Expect(Await(Host.CreateInstanceAsync("radio", "Radio 2"), TimeSpan.FromSeconds(20), "create Radio 2"), "create Radio 2");
            int mark = EngineFixture.Events.Mark;
            r.InjectRequestForTest(Request(ZsrConst.ReqSelectVfo, 0, 0, "Radio 2"));
            EngineFixture.Events.WaitFor(e => e.Type == EngineEventType.VfoChanged && e.Owner == "Radio 2"
                && e.PayloadJson.Contains("\"selected\":true", StringComparison.Ordinal), Wait, mark, Ct);

            mark = EngineFixture.Events.Mark;
            r.InjectRequestForTest(Request(ZsrConst.ReqSelectVfo, 0, 0, "Radio"));
            EngineFixture.Events.WaitFor(e => e.Type == EngineEventType.VfoChanged && e.Owner == "Radio"
                && e.PayloadJson.Contains("\"selected\":true", StringComparison.Ordinal), Wait, mark, Ct);
        }
        finally
        {
            Await(Host.DeleteInstanceAsync("Radio 2"), TimeSpan.FromSeconds(20), "delete Radio 2");
            r.Dispose();
        }
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void ViewRequestsCoalesce()
    {
        RendererHost r = Create();
        using var gate = new ManualResetEventSlim(false);
        int views = 0;
        int blockerStarted = 0;
        try
        {
            Host.Worker.JobRanForTest = kind =>
            {
                if (kind == "view")
                {
                    Interlocked.Increment(ref views);
                }
            };
            Task<int> blocker = Host.Worker.Invoke(() =>
            {
                Volatile.Write(ref blockerStarted, 1);
                gate.Wait(TimeSpan.FromSeconds(20));
                return 0;
            });
            Bounded.Wait(() => Volatile.Read(ref blockerStarted) == 1, Wait, "the worker is blocked", Ct);

            double last = 0;
            for (int i = 0; i < 200; i++)
            {
                last = -100_000 + (i * 500);
                r.InjectRequestForTest(Request(ZsrConst.ReqView, last, 200_000, ""));
            }

            gate.Set();
            Bounded.Wait(() => blocker.IsCompleted && Host.Worker.IsIdleForTest, Wait, "the views ran", Ct);
            int ran = Volatile.Read(ref views);
            Assert.IsTrue(ran is >= 1 and <= 2, $"{ran} view jobs for 200 requests");

            (double offset, double span) = Await(Host.Worker.Invoke(() =>
            {
                ZseApi.zse_get_view(out double o, out double s);
                return (o, s);
            }), Wait, "zse_get_view");
            Assert.AreEqual(last, offset, 1.0, "the final view is the last request");
            Assert.AreEqual(200_000, span, 1.0);
        }
        finally
        {
            gate.Set();
            Host.Worker.JobRanForTest = null;
            Host.Worker.PostView(0, 1e9); // back to the full band (clamped) for the next tests
            r.Dispose();
        }
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void DisposedRendererGetsNoTaps()
    {
        int before = Host.TapCountForTest;
        RendererHost r = Create();
        Assert.IsGreaterThan(before, Host.TapCountForTest, "the renderer registered its taps");
        r.Dispose();
        Assert.AreEqual(before, Host.TapCountForTest, "Dispose removed every tap");

        // Events that the taps would have routed (VFO_CHANGED, VIEW_CHANGED) reach nothing freed.
        // Bounded waits total 10 + 5 + 5 + 10 + 10 = 40 s, well under the 60 s test timeout.
        Await(EngineFixture.ResetVfoAsync(Ct), TimeSpan.FromSeconds(10), "ResetVfoAsync");
        int mark = EngineFixture.Events.Mark;
        EngineResult tune = Await(Host.TuneVfoAsync("Radio", 100_300_000), Wait, "tune Radio");
        Assert.IsTrue(tune.Ok, tune.Message);
        EngineFixture.Events.WaitFor(e => e.Type == EngineEventType.VfoChanged && e.Owner == "Radio", Wait, mark, Ct);
        Assert.AreEqual(before, Host.TapCountForTest);

        RendererHost again = Create();
        try
        {
            Await(again.SyncFromEngineAsync(), TimeSpan.FromSeconds(10), "SyncFromEngineAsync");
            RenderUntilIngested(again);
        }
        finally
        {
            again.Dispose();
        }

        Assert.AreEqual(before, Host.TapCountForTest);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void DisposeFromOtherThreadThrows()
    {
        RendererHost r = Create();
        try
        {
            Task other = Task.Run(r.Dispose, Ct);
            Bounded.Wait(() => other.IsCompleted, Bounded.Io, "Dispose on another thread", Ct); // a hosted runner can stall for seconds
            var ex = Assert.ThrowsExactly<InvalidOperationException>(() => other.GetAwaiter().GetResult());
            Assert.AreEqual("RendererHost must be disposed on the thread that created it", ex.Message);
            Assert.AreEqual((uint)Marshal.SizeOf<ZsrStats>(), r.Stats().StructSize, "still usable");
        }
        finally
        {
            r.Dispose();
        }

        r.Dispose(); // idempotent
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void ApplyDisplayRejectsInvalidAndKeepsOld()
    {
        RendererHost r = Create();
        var log = new List<string>();
        r.Log = s =>
        {
            lock (log)
            {
                log.Add(s);
            }
        };
        try
        {
            DisplaySettings defaults = DisplayMapping.Defaults();
            DisplaySettings before = r.AppliedDisplayForTest;
            DisplaySettings invalid = defaults with { AutoLevels = false, MinDb = -50, MaxDb = -50 };
            r.ApplyDisplay(invalid);
            lock (log)
            {
                Assert.IsNotEmpty(log, "the refusal is logged");
            }

            Assert.AreEqual(before, r.AppliedDisplayForTest, "the old settings are kept");
            Assert.AreEqual((uint)Marshal.SizeOf<ZsrStats>(), r.Stats().StructSize, "stats still readable");

            DisplaySettings valid = defaults with { Palette = 5 };
            int logged;
            lock (log)
            {
                logged = log.Count;
            }

            r.ApplyDisplay(valid);
            Assert.AreEqual(valid, r.AppliedDisplayForTest, "a valid display is accepted");
            lock (log)
            {
                Assert.HasCount(logged, log, "nothing logged for a valid display");
            }
        }
        finally
        {
            r.Dispose();
        }
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void PaletteNamesListsSevenBuiltIns()
    {
        RendererHost r = Create();
        try
        {
            CollectionAssert.AreEqual(
                BuiltInPalettes,
                r.PaletteNames.ToArray());
        }
        finally
        {
            r.Dispose();
        }
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void CallbackExceptionsAreContained()
    {
        // PumpDispatcher has no catch of its own: a handler exception that escaped the host would fail RunAll.
        var ui = new PumpDispatcher();
        RendererHost r = RendererHost.CreateOffscreen(Host, ui, Width, Height, ZsrConst.AdapterWarp);
        var log = new List<string>();
        r.Log = s =>
        {
            lock (log)
            {
                log.Add(s);
            }
        };
        var thrown = new List<ZsrCursor>();
        var cursors = new List<ZsrCursor>();
        var splits = new List<float>();
        r.CursorRequested += c =>
        {
            thrown.Add(c);
            throw new InvalidOperationException("a handler that throws");
        };
        r.CursorRequested += cursors.Add; // a later handler of the same event still runs
        r.SplitRequested += splits.Add;
        try
        {
            r.InjectRequestForTest(Request(ZsrConst.ReqCursor, ZsrConst.CursorHand, 0, ""));
            r.InjectRequestForTest(Request(ZsrConst.ReqCursor, ZsrConst.CursorSizeWe, 0, ""));
            r.InjectRequestForTest(Request(ZsrConst.ReqSplit, 0.4, 0, ""));
            Assert.AreEqual(3, ui.RunAll(), "three posts, run on the test thread");
            CollectionAssert.AreEqual(new[] { ZsrCursor.Hand, ZsrCursor.SizeWe }, thrown);
            CollectionAssert.AreEqual(new[] { ZsrCursor.Hand, ZsrCursor.SizeWe }, cursors);
            Assert.HasCount(1, splits);
            Assert.AreEqual(0.4f, splits[0], 1e-6f);
            lock (log)
            {
                Assert.AreEqual(2, log.Count(s => s.Contains("a renderer event handler threw", StringComparison.Ordinal)),
                    string.Join(" | ", log));
            }
        }
        finally
        {
            r.Dispose();
        }
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void TuneStepRequestReachesTheUi()
    {
        // Renderer ABI 3: the wheel asks to tune by signed notches; "" is the selected receiver; 0 and NaN are dropped.
        var ui = new PumpDispatcher();
        RendererHost r = RendererHost.CreateOffscreen(Host, ui, Width, Height, ZsrConst.AdapterWarp);
        var seen = new List<(string? Vfo, int Notches)>();
        r.TuneStepRequested += (v, n) => seen.Add((v, n));
        try
        {
            r.InjectRequestForTest(Request(ZsrConst.ReqTuneStep, 2, 0, ""));
            r.InjectRequestForTest(Request(ZsrConst.ReqTuneStep, -1, 0, "Radio 2"));
            r.InjectRequestForTest(Request(ZsrConst.ReqTuneStep, 0, 0, ""));
            r.InjectRequestForTest(Request(ZsrConst.ReqTuneStep, double.NaN, 0, ""));
            ui.RunAll();
            CollectionAssert.AreEqual(new (string?, int)[] { (null, 2), ("Radio 2", -1) }, seen);
            r.SetWheelZoom(true); // the renderer takes either mode
            r.SetWheelZoom(false);
        }
        finally
        {
            r.Dispose();
        }
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void StopRequestsRoutesNothingMore()
    {
        var ui = new PumpDispatcher();
        RendererHost r = RendererHost.CreateOffscreen(Host, ui, Width, Height, ZsrConst.AdapterWarp);
        var splits = new List<float>();
        var cursors = new List<ZsrCursor>();
        int lost = 0;
        r.SplitRequested += splits.Add;
        r.CursorRequested += cursors.Add;
        r.DeviceLost += () => lost++;
        try
        {
            r.InjectRequestForTest(Request(ZsrConst.ReqSplit, 0.4, 0, ""));
            Assert.AreEqual(1, ui.RunAll(), "routed before the stop");
            Assert.HasCount(1, splits);

            // Posted before the stop, run after it: dropped.
            r.InjectRequestForTest(Request(ZsrConst.ReqSplit, 0.45, 0, ""));
            r.InjectRequestForTest(Request(ZsrConst.ReqDeviceLost, 0, 0, ""));
            r.StopRequests();
            Assert.AreEqual(2, ui.RunAll(), "the two posts run");
            Assert.HasCount(1, splits, "but their handlers do not");
            Assert.AreEqual(0, lost);

            // Requested after the stop: not even posted.
            r.InjectRequestForTest(Request(ZsrConst.ReqSplit, 0.5, 0, ""));
            r.InjectRequestForTest(Request(ZsrConst.ReqCursor, ZsrConst.CursorHand, 0, ""));
            r.InjectRequestForTest(Request(ZsrConst.ReqDeviceLost, 0, 0, ""));
            Assert.AreEqual(0, ui.RunAll(), "nothing is posted after the stop");
            Assert.HasCount(1, splits);
            Assert.IsEmpty(cursors);
            Assert.AreEqual(0, lost);

            // The renderer itself still works.
            Assert.AreEqual(ZsrStatus.Ok, r.RenderFrameOffscreen(RendererHost.MonotonicNowNs()));
            Assert.IsGreaterThan(0ul, r.Stats().FramesRendered);
        }
        finally
        {
            r.Dispose();
        }
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void SnapshotWritesPngOffUiThread()
    {
        RendererHost r = Create();
        try
        {
            Await(r.SyncFromEngineAsync(), TimeSpan.FromSeconds(15), "SyncFromEngineAsync");
            RenderUntilIngested(r);
            string path = Path.Combine(TestPaths.NewTempDir("snap-ζ"), "wäterfall-ζ.png");
            Task<EngineResult> snap = r.SnapshotAsync(path);
            EngineResult result = Await(snap, TimeSpan.FromSeconds(15), "SnapshotAsync");
            Assert.IsTrue(result.Ok, $"{result.Status} {result.Message}");
            Assert.AreNotEqual(Environment.CurrentManagedThreadId, r.LastSnapshotThreadIdForTest, "off the caller's thread");
            byte[] head = new byte[8];
            using (FileStream f = File.OpenRead(path))
            {
                f.ReadExactly(head);
            }

            CollectionAssert.AreEqual(new byte[] { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A }, head);
        }
        finally
        {
            r.Dispose();
        }
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void CreateFailureThrowsRendererException()
    {
        int before = Host.TapCountForTest;
        var ex = Assert.ThrowsExactly<RendererException>(() =>
            RendererHost.CreateOffscreen(Host, new ImmediateDispatcher(), 0, Height, ZsrConst.AdapterWarp));
        Assert.AreEqual(ZsrStatus.InvalidArg, ex.Status);
        Assert.IsFalse(string.IsNullOrEmpty(ex.Message));
        Assert.AreEqual(before, Host.TapCountForTest, "no tap left behind");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void DisplayDefaultsMatchContract()
    {
        Assert.AreEqual(new DisplaySettings(0, true, -110f, -30f, 1f, ZsrConst.ReducePeak, 0.3f, 0x3E7u, 0.3f, 10f, 0,
            ZsrConst.ThemeDark), DisplayMapping.Defaults());
        ZsrDisplaySettings n = DisplayMapping.ToNative(DisplayMapping.Defaults() with { Palette = 3, AutoLevels = false });
        Assert.AreEqual((uint)Marshal.SizeOf<ZsrDisplaySettings>(), n.StructSize);
        Assert.AreEqual(3, n.Palette);
        Assert.AreEqual(0, n.AutoLevels);
        Assert.AreEqual(0x3E7u, n.Features);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void HostDataIsAcceptedAndBadPaletteRefused()
    {
        RendererHost r = Create();
        var log = new List<string>();
        r.Log = s =>
        {
            lock (log)
            {
                log.Add(s);
            }
        };
        try
        {
            r.SetBandPlan("{\"name\":\"Test\",\"bands\":[{\"name\":\"FM\",\"type\":\"broadcast\",\"start\":88000000,\"end\":108000000}]}");
            r.SetBandPlan(null);
            r.SetBookmarks([new WaterfallBookmark("Föö", 100_100_000, "#F59E0B", 9, "a hint the v1 renderer ignores"), new WaterfallBookmark("Bar", 100_200_000, null, 0, null)]);
            lock (log)
            {
                Assert.IsEmpty(log, string.Join(" | ", log));
            }

            Assert.AreEqual(-1, r.ImportPalette("{ not json"));
            lock (log)
            {
                Assert.HasCount(1, log, "the refused palette is logged");
            }

            Assert.HasCount(7, r.PaletteNames);
        }
        finally
        {
            r.Dispose();
        }
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void DisposeDuringSnapshotDefersDestroy()
    {
        var ui = new PumpDispatcher();
        int before = Host.TapCountForTest;
        RendererHost r = RendererHost.CreateOffscreen(Host, ui, Width, Height, ZsrConst.AdapterWarp);
        using var gate = new ManualResetEventSlim(false);
        int held = 0;
        bool disposed = false;
        try
        {
            Assert.AreEqual(ZsrStatus.Ok, r.RenderFrameOffscreen(RendererHost.MonotonicNowNs()));
            r.SnapshotHoldForTest = () =>
            {
                Volatile.Write(ref held, 1);
                gate.Wait(TimeSpan.FromSeconds(10));
            };
            string path = Path.Combine(TestPaths.NewTempDir("snap-held"), "held.png");
            Task<EngineResult> snap = r.SnapshotAsync(path);
            Bounded.Wait(() => Volatile.Read(ref held) == 1, Wait, "the snapshot is in flight", Ct);

            var sw = Stopwatch.StartNew();
            r.Dispose();
            disposed = true;
            Assert.IsLessThan(1000L, sw.ElapsedMilliseconds, "Dispose never waits on a snapshot");
            Assert.AreEqual(before, Host.TapCountForTest, "the tap is detached at once");
            Assert.IsFalse(r.IsDestroyedForTest, "destroy waits for the snapshot");

            gate.Set();
            EngineResult result = Await(snap, TimeSpan.FromSeconds(15), "the held snapshot");
            Assert.IsTrue(result.Ok, $"{result.Status} {result.Message}");

            // The snapshot posted the destroy to the UI thread (here: the test thread, the owner).
            Bounded.Wait(() =>
            {
                ui.RunAll();
                return r.IsDestroyedForTest;
            }, Wait, "the deferred destroy ran", Ct);
            Assert.IsTrue(File.Exists(path));
        }
        finally
        {
            gate.Set();
            if (!disposed)
            {
                r.Dispose();
            }
        }
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void PointerMoveProducesCursorRequest()
    {
        RendererHost r = Create();
        var cursors = new List<ZsrCursor>();
        r.CursorRequested += cursors.Add; // ImmediateDispatcher: runs inside RenderFrameOffscreen, on this thread
        try
        {
            WaitForCallback(r, () => cursors.Count > 0);
            Assert.IsNotEmpty(cursors);
        }
        finally
        {
            r.Dispose();
        }
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void DisposeFromRendererCallbackThrows()
    {
        RendererHost r = Create();
        var errors = new List<Exception>();
        r.CursorRequested += _ =>
        {
            try
            {
                r.Dispose();
            }
#pragma warning disable CA1031 // Recorded for the assertion.
            catch (Exception ex)
#pragma warning restore CA1031
            {
                errors.Add(ex);
            }
        };
        try
        {
            WaitForCallback(r, () => errors.Count > 0);
            Assert.IsInstanceOfType<InvalidOperationException>(errors[0]);
            Assert.AreEqual("cannot dispose from a renderer callback", errors[0].Message);
            Assert.IsFalse(r.IsDestroyedForTest);
            Assert.AreEqual((uint)Marshal.SizeOf<ZsrStats>(), r.Stats().StructSize, "still usable");
        }
        finally
        {
            r.Dispose();
        }

        Assert.IsTrue(r.IsDestroyedForTest, "a later Dispose on the owner thread destroys it");
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void VfoEdgeDragSetsEngineBandwidth()
    {
        // Bounded waits total 8 + 5 + 6 + 8 + 15 (edge search) + 5 + 5 (restore) = 52 s, plus 8 drag frames, under the
        // 60 s test timeout.
        RendererHost r = Create();
        double bw = 0;
        try
        {
            Await(EngineFixture.ResetVfoAsync(Ct), TimeSpan.FromSeconds(8), "ResetVfoAsync");
            Host.Worker.PostView(0, 1e9); // the whole band
            EngineResult<string> vfos = Await(Host.ListVfosJsonAsync(), Wait, "zse_list_vfos");
            Assert.IsTrue(vfos.Ok, vfos.Message);
            (bw, bool locked) = RadioBandwidth(vfos.Value!);
            if (locked)
            {
                Assert.Inconclusive("the Radio VFO's bandwidth is locked by its decoder");
            }

            Await(r.SyncFromEngineAsync(), TimeSpan.FromSeconds(6), "SyncFromEngineAsync");
            RenderUntilIngested(r, TimeSpan.FromSeconds(8));
            var cursors = new List<ZsrCursor>();
            r.CursorRequested += cursors.Add;

            // Hover rightwards from the middle of the spectrum until the renderer asks for SIZE_WE: the VFO's edge. Each
            // probe costs a frame (up to ~500 ms on WARP on a loaded CI runner), so it steps 8 px: the edge grab zone
            // is +-6 px at scale 1 (passband.cpp hitTestVfo), 13 px wide, which an 8 px stride cannot skip.
            const float y = 40f;
            const float stride = 8f;
            float? edge = null;
            int probes = 0;
            var sw = Stopwatch.StartNew();
            for (float x = (Width / 2f) + 1; x < Width - 2 && edge is null; x += stride)
            {
                Assert.IsLessThan(15_000L, sw.ElapsedMilliseconds,
                    $"edge search took too long: {probes} probes up to x={x} (Radio bandwidth {bw} Hz)");
                Ptr(r, ZsrConst.PtrMove, x, y);
                r.RenderFrameOffscreen(RendererHost.MonotonicNowNs());
                probes++;
                if (cursors.Count > 0 && cursors[^1] == ZsrCursor.SizeWe)
                {
                    edge = x;
                }
            }

            Assert.IsNotNull(edge, $"no VFO edge found in the spectrum: {probes} probes, cursors [{string.Join(",", cursors)}], "
                + $"Radio bandwidth {bw} Hz");
            int mark = EngineFixture.Events.Mark;
            float x0 = edge.Value;
            Ptr(r, ZsrConst.PtrDown, x0, y);
            r.RenderFrameOffscreen(RendererHost.MonotonicNowNs());
            Ptr(r, ZsrConst.PtrMove, x0 - 10, y);
            r.RenderFrameOffscreen(RendererHost.MonotonicNowNs());
            Ptr(r, ZsrConst.PtrMove, x0 - 30, y);
            r.RenderFrameOffscreen(RendererHost.MonotonicNowNs());
            Ptr(r, ZsrConst.PtrUp, x0 - 30, y);
            for (int i = 0; i < 5; i++)
            {
                r.RenderFrameOffscreen(RendererHost.MonotonicNowNs());
            }

            double original = bw;
            EngineFixture.Events.WaitFor(e => e.Type == EngineEventType.VfoChanged && e.Owner == "Radio"
                && Bandwidth(e.PayloadJson) is double b && Math.Abs(b - original) > 1000, Wait, mark, Ct);
        }
        finally
        {
            r.Dispose();
            if (bw > 0)
            {
                double restore = bw;
                Await(Host.Worker.Invoke(() => ZseApi.zse_vfo_set_bandwidth("Radio", restore)), Wait, "restore bandwidth");
            }
        }
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void VfoOffsetRequestReachesEngine()
    {
        RendererHost r = Create();
        try
        {
            Await(EngineFixture.ResetVfoAsync(Ct), TimeSpan.FromSeconds(10), "ResetVfoAsync");
            int mark = EngineFixture.Events.Mark;
            r.InjectRequestForTest(Request(ZsrConst.ReqVfoOffset, 150_000, 0, "Radio"));
            EngineFixture.Events.WaitFor(e => e.Type == EngineEventType.VfoChanged && e.Owner == "Radio"
                && Offset(e.PayloadJson) is double off && Math.Abs(off - 150_000) <= 1, Wait, mark, Ct);
        }
        finally
        {
            r.Dispose();
        }
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void DeviceLostRequestRaisesEvent()
    {
        // The renderer's device-loss fault injection is internal to its C++ code (not in the ABI), so the routing is
        // checked through the request seam.
        var ui = new PumpDispatcher();
        RendererHost r = RendererHost.CreateOffscreen(Host, ui, Width, Height, ZsrConst.AdapterWarp);
        int lost = 0;
        r.DeviceLost += () => lost++;
        try
        {
            r.InjectRequestForTest(Request(ZsrConst.ReqDeviceLost, 0, 0, ""));
            Assert.AreEqual(0, lost, "raised through the dispatcher, not inline");
            Assert.AreEqual(1, ui.RunAll());
            Assert.AreEqual(1, lost);
            Assert.IsTrue(r.TryRecover(), "nothing was lost, so recovery is a no-op success");
        }
        finally
        {
            r.Dispose();
        }
    }

    // Moves the pointer in and out of the waterfall, rendering after each step, until a renderer callback (through
    // the real UnmanagedCallersOnly thunk) satisfies 'done'. Bounded 5 s.
    private void WaitForCallback(RendererHost r, Func<bool> done)
    {
        int step = 0;
        Bounded.Wait(() =>
        {
            // CURSOR is sent on a change, and again after LEAVE: alternate move and leave.
            Ptr(r, step++ % 2 == 0 ? ZsrConst.PtrMove : ZsrConst.PtrLeave, 20 + (step % 7), Height - 40);
            r.RenderFrameOffscreen(RendererHost.MonotonicNowNs());
            return done();
        }, Wait, "a renderer callback", Ct);
    }

    private static void Ptr(RendererHost r, int kind, float x, float y) =>
        r.Pointer(new ZsrPointerEvent
        {
            Kind = kind,
            Device = ZsrConst.DevMouse,
            PointerId = 1,
            X = x,
            Y = y,
            Button = 0,
            TimeUs = PointerClock.Elapsed.Ticks / 10,
        });

    private static (double Bandwidth, bool Locked) RadioBandwidth(string vfosJson)
    {
        using var doc = JsonDocument.Parse(vfosJson);
        foreach (JsonElement v in doc.RootElement.EnumerateArray())
        {
            if (v.GetProperty("name").GetString() == "Radio")
            {
                bool locked = v.TryGetProperty("bandwidthLocked", out JsonElement l) && l.ValueKind == JsonValueKind.True;
                return (v.GetProperty("bandwidthHz").GetDouble(), locked);
            }
        }

        Assert.Fail("no Radio VFO: " + vfosJson);
        return default;
    }

    private static double? Bandwidth(string payload)
    {
        using var doc = JsonDocument.Parse(payload);
        return doc.RootElement.TryGetProperty("bandwidthHz", out JsonElement b) && b.ValueKind == JsonValueKind.Number
            ? b.GetDouble()
            : null;
    }

    internal static RendererHost Create() =>
        RendererHost.CreateOffscreen(Host, new ImmediateDispatcher(), Width, Height, ZsrConst.AdapterWarp);

    // FFT frames a test waits to see ingested: a drawn spectrum and several waterfall rows (one frame ingests every ring
    // slot written since the previous frame, so this is normally reached by the first frame).
    private const ulong MinIngested = 8;

    // Renders frames until the renderer has ingested at least MinIngested FFT frames and drawn a frame with them (a
    // frame ingests before it draws, in one zsr_render_frame call). It waits on the renderer's own counters, never on a
    // frame count in a fixed time: a 640x360 WARP frame takes ~25 ms on a dev machine but 200-500 ms on a loaded
    // 4-vCPU CI runner. Bounded (10 s by default); a timeout reports the counters, the frame times and the engine state.
    private void RenderUntilIngested(RendererHost r, TimeSpan? timeout = null)
    {
        var sw = Stopwatch.StartNew();
        int frames = 0;
        double slowestMs = 0;
        ZsrStatus last = ZsrStatus.Ok;
        try
        {
            // The condition renders a frame, so it is not the cheap non-blocking poll Bounded.Wait asks for: the
            // timeout is checked between frames and can overshoot by at most one frame (~500 ms on a loaded CI
            // runner), which the 60 s test timeouts absorb.
            Bounded.Wait(() =>
            {
                ulong renderedBefore = r.Stats().FramesRendered;
                long t0 = Stopwatch.GetTimestamp();
                last = r.RenderFrameOffscreen(RendererHost.MonotonicNowNs());
                slowestMs = Math.Max(slowestMs, Stopwatch.GetElapsedTime(t0).TotalMilliseconds);
                frames++;
                Assert.AreEqual(ZsrStatus.Ok, last, "zsr_render_frame");
                ZsrStats s = r.Stats();
                return s.FftFramesIngested >= MinIngested && s.FramesRendered > renderedBefore;
            }, timeout ?? TimeSpan.FromSeconds(10), $"{MinIngested} FFT frames ingested and drawn", Ct);
        }
        catch (AssertFailedException ex)
        {
            ZsrStats s = r.Stats();
            string engine;
            try
            {
                EngineResult<bool> running = Await(Host.IsRunningAsync(), TimeSpan.FromSeconds(2), "zse_is_running");
                engine = $"{running.Status} running={running.Value}";
            }
            catch (AssertFailedException probe)
            {
                engine = probe.Message;
            }

            Assert.Fail($"{ex.Message} | ingested={s.FftFramesIngested} dropped={s.FftFramesDropped} "
                + $"rendered={s.FramesRendered} frames={frames} in {sw.ElapsedMilliseconds} ms (slowest {slowestMs:0} ms, "
                + $"gpu p50 {s.GpuMsP50:0.0} ms) last={last} warp={s.AdapterIsWarp} engine: {engine}");
        }
    }

    // Waits for a task on the test thread (bounded), so the test never leaves its thread.
    private T Await<T>(Task<T> task, TimeSpan timeout, string what)
    {
        Bounded.Wait(() => task.IsCompleted, timeout, what, Ct);
        return task.GetAwaiter().GetResult();
    }

    private void Await(Task task, TimeSpan timeout, string what)
    {
        Bounded.Wait(() => task.IsCompleted, timeout, what, Ct);
        task.GetAwaiter().GetResult();
    }

    internal static unsafe ZsrRequest Request(int kind, double a, double b, string vfo)
    {
        var req = new ZsrRequest { StructSize = (uint)sizeof(ZsrRequest), Kind = kind, A = a, B = b };
        byte[] name = Encoding.UTF8.GetBytes(vfo);
        Assert.IsLessThan(128, name.Length);
        for (int i = 0; i < name.Length; i++)
        {
            req.Vfo[i] = name[i];
        }

        return req;
    }

    internal static double? Offset(string payload)
    {
        using var doc = JsonDocument.Parse(payload);
        return doc.RootElement.TryGetProperty("offsetHz", out JsonElement o) && o.ValueKind == JsonValueKind.Number
            ? o.GetDouble()
            : null;
    }
}

/// <summary>Queues posts and runs them on <see cref="RunAll"/>, with no catch of its own (a leaked exception fails it).</summary>
internal sealed class PumpDispatcher : IUiDispatcher
{
    private readonly ConcurrentQueue<Action> queue = new();
    private readonly int thread = Environment.CurrentManagedThreadId;

    public bool HasThreadAccess => Environment.CurrentManagedThreadId == thread;

    public bool Post(Action action)
    {
        ArgumentNullException.ThrowIfNull(action);
        queue.Enqueue(action);
        return true;
    }

    /// <summary>Runs every queued post on the calling thread; returns how many ran.</summary>
    public int RunAll()
    {
        int n = 0;
        while (queue.TryDequeue(out Action? a))
        {
            a();
            n++;
        }

        return n;
    }
}
