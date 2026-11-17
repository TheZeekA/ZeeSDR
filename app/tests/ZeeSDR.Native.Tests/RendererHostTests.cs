// SPDX-License-Identifier: GPL-3.0-or-later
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
        Await(EngineFixture.ResetVfoAsync(Ct), TimeSpan.FromSeconds(20), "ResetVfoAsync");
        int mark = EngineFixture.Events.Mark;
        EngineResult tune = Await(Host.TuneVfoAsync("Radio", 100_300_000), Wait, "tune Radio");
        Assert.IsTrue(tune.Ok, tune.Message);
        EngineFixture.Events.WaitFor(e => e.Type == EngineEventType.VfoChanged && e.Owner == "Radio", Wait, mark, Ct);
        Assert.AreEqual(before, Host.TapCountForTest);

        RendererHost again = Create();
        try
        {
            Await(again.SyncFromEngineAsync(), TimeSpan.FromSeconds(15), "SyncFromEngineAsync");
            RenderUntilIngested(again);
        }
        finally
        {
            again.Dispose();
        }

        Assert.AreEqual(before, Host.TapCountForTest);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void DisposeFromOtherThreadThrows()
    {
        RendererHost r = Create();
        try
        {
            Task other = Task.Run(r.Dispose, Ct);
            Bounded.Wait(() => other.IsCompleted, Wait, "Dispose on another thread", Ct);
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
            int logged = log.Count;
            r.ApplyDisplay(valid);
            Assert.AreEqual(valid, r.AppliedDisplayForTest, "a valid display is accepted");
            Assert.HasCount(logged, log, "nothing logged for a valid display");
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
        RendererHost r = Create();
        var cursors = new List<ZsrCursor>();
        var splits = new List<float>();
        r.CursorRequested += c =>
        {
            lock (cursors)
            {
                cursors.Add(c);
            }

            throw new InvalidOperationException("a handler that throws");
        };
        r.SplitRequested += s =>
        {
            lock (splits)
            {
                splits.Add(s);
            }
        };
        try
        {
            r.InjectRequestForTest(Request(ZsrConst.ReqCursor, ZsrConst.CursorHand, 0, ""));
            r.InjectRequestForTest(Request(ZsrConst.ReqCursor, ZsrConst.CursorSizeWe, 0, ""));
            r.InjectRequestForTest(Request(ZsrConst.ReqSplit, 0.4, 0, ""));
            Bounded.Wait(() =>
            {
                lock (cursors)
                {
                    lock (splits)
                    {
                        return cursors.Count == 2 && splits.Count == 1;
                    }
                }
            }, Wait, "every request delivered", Ct);
            CollectionAssert.AreEqual(new[] { ZsrCursor.Hand, ZsrCursor.SizeWe }, cursors);
            Assert.AreEqual(0.4f, splits[0], 1e-6f);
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
            r.SetBookmarks([new Bookmark("Föö", 100_100_000, null, null, "General")]);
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

    private static RendererHost Create() =>
        RendererHost.CreateOffscreen(Host, new ImmediateDispatcher(), Width, Height, ZsrConst.AdapterWarp);

    // Renders a frame every 20 ms until the renderer has ingested FFT frames (bounded 10 s), then a few more so the
    // spectrum and some waterfall rows are drawn.
    private void RenderUntilIngested(RendererHost r)
    {
        var sw = Stopwatch.StartNew();
        TimeSpan next = TimeSpan.Zero;
        Bounded.Wait(() =>
        {
            if (sw.Elapsed >= next)
            {
                next = sw.Elapsed + TimeSpan.FromMilliseconds(20);
                ZsrStatus st = r.RenderFrameOffscreen(RendererHost.MonotonicNowNs());
                Assert.AreEqual(ZsrStatus.Ok, st, "zsr_render_frame");
            }

            return r.Stats().FftFramesIngested > 0;
        }, TimeSpan.FromSeconds(10), "FFT frames ingested", Ct);

        int frames = 0;
        next = sw.Elapsed;
        Bounded.Wait(() =>
        {
            if (sw.Elapsed >= next)
            {
                next = sw.Elapsed + TimeSpan.FromMilliseconds(20);
                r.RenderFrameOffscreen(RendererHost.MonotonicNowNs());
                frames++;
            }

            return frames >= 15;
        }, TimeSpan.FromSeconds(10), "more frames rendered", Ct);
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

    private static unsafe ZsrRequest Request(int kind, double a, double b, string vfo)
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

    private static double? Offset(string payload)
    {
        using var doc = JsonDocument.Parse(payload);
        return doc.RootElement.TryGetProperty("offsetHz", out JsonElement o) && o.ValueKind == JsonValueKind.Number
            ? o.GetDouble()
            : null;
    }
}
