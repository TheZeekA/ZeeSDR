// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Satellites;
using ZeeSDR.Shell.Tests.Fakes;

namespace ZeeSDR.Shell.Tests;

/// <summary>
/// <see cref="EngineSatellitePredictor"/> against JSON built to match what the real <c>satellite_predictor</c> module answers
/// (engine/zeesdr_modules/satellite_predictor/src/main.cpp), so a mismatch in names, shapes or error handling shows without the DLL.
/// </summary>
[TestClass]
public class SatellitePredictorContractTests
{
    private const string Owner = EngineSatellitePredictor.Owner;

    private static (EngineSatellitePredictor P, FakeEngine E) Make()
    {
        var e = new FakeEngine();
        return (new EngineSatellitePredictor(e), e);
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public async Task PassesParseEveryFieldTheModuleSends()
    {
        (EngineSatellitePredictor p, FakeEngine e) = Make();
        string? sent = null;
        e.Methods[(Owner, "passes")] = prm =>
        {
            sent = prm;
            return new EngineResult<string>(EngineStatus.Ok, "", """
                {"passes":[
                 {"id":25544,"aos":"2026-11-22T10:00:00Z","los":"2026-11-22T10:08:00Z","tca":"2026-11-22T10:04:00Z","maxEl":62.5,"aosAz":210.0,"losAz":40.0,"tcaAz":300.0,"durationS":480,"inProgress":true,"daylight":true},
                 {"id":57166,"aos":"2026-11-22T12:00:00Z","los":"2026-11-22T12:10:00Z","tca":"2026-11-22T12:05:00Z","maxEl":31.0,"aosAz":10.0,"losAz":200.0,"tcaAz":100.0,"durationS":600,"inProgress":false,"daylight":false,"truncated":true}],
                 "capped":true,"note":"Satellite 7530: orbit data too old for this satellite. Stopped early: time limit."}
                """);
        };

        EngineResult<PassList> r = await p.PassesAsync([25544, 57166], new DateTime(2026, 11, 22, 10, 0, 0, DateTimeKind.Utc), 24, 10);

        Assert.IsTrue(r.Ok);
        StringAssert.Contains(sent!, "\"from\":\"2026-11-22T10:00:00Z\"");
        PassList list = r.Value!;
        Assert.AreEqual(2, list.Passes.Count);
        Assert.IsTrue(list.Capped);
        StringAssert.Contains(list.Note!, "orbit data too old");
        StringAssert.Contains(list.Note!, "Stopped early");
        SatellitePass a = list.Passes[0];
        Assert.IsTrue(a.InProgress);
        Assert.IsTrue(a.Daylight);
        Assert.IsFalse(a.Truncated);
        Assert.AreEqual(62.5, a.MaxElevation, 1e-9);
        Assert.AreEqual(480, a.DurationSeconds);
        Assert.AreEqual(new DateTime(2026, 11, 22, 10, 4, 0, DateTimeKind.Utc), a.TcaUtc);
        Assert.IsTrue(list.Passes[1].Truncated);
        Assert.IsFalse(list.Passes[1].Daylight);
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public async Task LoadReportsUnchangedWhenNothingWasAccepted()
    {
        (EngineSatellitePredictor p, FakeEngine e) = Make();
        e.Methods[(Owner, "load")] = _ => new EngineResult<string>(EngineStatus.Ok, "",
            """{"accepted":0,"rejected":3,"newest":"","oldest":"","ids":[],"unchanged":true}""");

        EngineResult<LoadSummary> r = await p.LoadAsync("garbage");

        Assert.IsTrue(r.Ok);
        Assert.AreEqual(0, r.Value!.Accepted);
        Assert.AreEqual(3, r.Value.Rejected);
        Assert.IsTrue(r.Value.Unchanged);

        e.Methods[(Owner, "load")] = _ => new EngineResult<string>(EngineStatus.Ok, "", """{"accepted":2,"rejected":0,"newest":"2026-11-21T00:00:00Z","oldest":"2026-11-20T00:00:00Z","ids":[25544,57166]}""");
        Assert.IsFalse((await p.LoadAsync("x")).Value!.Unchanged);
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public async Task RefusalTravelsAsStatusAndMessageNotAsABody()
    {
        (EngineSatellitePredictor p, FakeEngine e) = Make();
        e.Methods[(Owner, "passes")] = _ => new EngineResult<string>(EngineStatus.Rejected, "Set your location first.", null);

        EngineResult<PassList> r = await p.PassesAsync([25544], DateTime.UtcNow, 24, 10);

        Assert.IsFalse(r.Ok);
        Assert.AreEqual(EngineStatus.Rejected, r.Status);
        Assert.AreEqual("Set your location first.", r.Message);
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public async Task LookAndTrackMatchTheModuleShape()
    {
        (EngineSatellitePredictor p, FakeEngine e) = Make();
        e.Methods[(Owner, "look")] = _ => new EngineResult<string>(EngineStatus.Ok, "",
            """{"az":123.4,"el":45.6,"rangeKm":812.3,"rangeRateKmS":-3.2,"dopplerHz":3400.5,"sunlit":true,"sunElDeg":20.1}""");
        e.Methods[(Owner, "track")] = _ => new EngineResult<string>(EngineStatus.Ok, "", """{"points":[[0,200.5,0.2],[10,201.0,5.5],[20,202.0,9.9]]}""");

        LookResult look = (await p.LookAsync(25544, DateTime.UtcNow, 145_800_000)).Value!;
        Assert.AreEqual(3400.5, look.DopplerHz, 1e-9);
        Assert.AreEqual(-3.2, look.RangeRateKmPerS, 1e-9);
        Assert.IsTrue(look.Sunlit);

        IReadOnlyList<TrackPoint> track = (await p.TrackAsync(25544, DateTime.UtcNow, DateTime.UtcNow.AddMinutes(1), 10)).Value!;
        Assert.AreEqual(3, track.Count);
        Assert.AreEqual(5.5, track[1].Elevation, 1e-9);
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public async Task EnsureReadyNeverEnablesTheModule()
    {
        (EngineSatellitePredictor p, FakeEngine e) = Make();

        await p.EnsureReadyAsync();

        Assert.AreEqual(0, e.CountCalls("EnableInstanceAsync"), "the module answers zse_call while disabled, so the shell never switches it on");
    }
}
