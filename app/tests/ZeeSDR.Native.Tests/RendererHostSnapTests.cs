// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Native.Interop;
using ZeeSDR.Native.Render;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Native.Tests;

/// <summary>
/// Phase 5a P16: <see cref="RendererHost.SnapTune"/> maps the Hz of a tune request before it reaches the engine. Like
/// <see cref="RendererHostTests"/> each test creates and disposes its renderer on the test thread.
/// </summary>
[TestClass]
public class RendererHostSnapTests
{
    private static readonly TimeSpan Wait = TimeSpan.FromSeconds(5);

    public TestContext TestContext { get; set; } = null!;

    private CancellationToken Ct => TestContext.CancellationToken;

    private void ResetVfo()
    {
        Task t = EngineFixture.ResetVfoAsync(Ct);
        Bounded.Wait(() => t.IsCompleted, TimeSpan.FromSeconds(20), "ResetVfoAsync", Ct);
        t.GetAwaiter().GetResult();
    }

    private static bool OffsetIs(EngineEvent e, double offset, double tolerance) =>
        e.Type == EngineEventType.VfoChanged && e.Owner == "Radio" && RendererHostTests.Offset(e.PayloadJson) is double off && Math.Abs(off - offset) <= tolerance;

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void TuneRequestUsesSnap()
    {
        RendererHost r = RendererHostTests.Create();
        try
        {
            ResetVfo();
            var asked = new List<double>();
            r.SnapTune = hz =>
            {
                asked.Add(hz);
                return 100_150_000; // a found signal's centre, off the step grid
            };
            int mark = EngineFixture.Events.Mark;
            r.InjectRequestForTest(RendererHostTests.Request(ZsrConst.ReqTune, 100_212_345, 0, "Radio"));
            EngineFixture.Events.WaitFor(e => OffsetIs(e, 150_000, 1), Wait, mark, Ct);
            CollectionAssert.AreEqual((double[])[100_212_345], asked.ToArray(), "the snap is asked once, with the clicked Hz");
        }
        finally
        {
            r.Dispose();
        }
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void ThrowingOrNonFiniteSnapTunesWhereClicked()
    {
        RendererHost r = RendererHostTests.Create();
        try
        {
            ResetVfo();
            r.SnapTune = _ => throw new InvalidOperationException("boom");
            int mark = EngineFixture.Events.Mark;
            r.InjectRequestForTest(RendererHostTests.Request(ZsrConst.ReqTune, 100_212_345, 1, "Radio")); // a double-click: exactly there
            EngineFixture.Events.WaitFor(e => OffsetIs(e, 212_345, 1), Wait, mark, Ct);

            r.SnapTune = _ => double.NaN;
            mark = EngineFixture.Events.Mark;
            r.InjectRequestForTest(RendererHostTests.Request(ZsrConst.ReqTune, 100_112_345, 1, "Radio"));
            EngineFixture.Events.WaitFor(e => OffsetIs(e, 112_345, 1), Wait, mark, Ct);
        }
        finally
        {
            r.Dispose();
        }
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void NoSnapLeavesTheRequestAlone()
    {
        RendererHost r = RendererHostTests.Create();
        try
        {
            ResetVfo();
            r.SnapTune = hz => hz; // identity: not snapped, so the double-click stays exact
            int mark = EngineFixture.Events.Mark;
            r.InjectRequestForTest(RendererHostTests.Request(ZsrConst.ReqTune, 100_212_345, 1, "Radio"));
            EngineFixture.Events.WaitFor(e => OffsetIs(e, 212_345, 1), Wait, mark, Ct);
        }
        finally
        {
            r.Dispose();
        }
    }
}
