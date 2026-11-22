// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.Extensions.Time.Testing;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Satellites;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class SkyTrackModelTests
{
    private const double R = 100;

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NorthIsUpAndZenithIsCentre()
    {
        PlotPoint zenith = SkyTrackModel.ToPlot(123, 90, R);
        Assert.AreEqual(0, zenith.X, 1e-9);
        Assert.AreEqual(0, zenith.Y, 1e-9);

        PlotPoint north = SkyTrackModel.ToPlot(0, 0, R);
        Assert.AreEqual(0, north.X, 1e-9);
        Assert.AreEqual(-R, north.Y, 1e-9, "north on the horizon is the top of the rim (y grows downwards)");
        PlotPoint east = SkyTrackModel.ToPlot(90, 0, R);
        Assert.AreEqual(R, east.X, 1e-9);
        Assert.AreEqual(0, east.Y, 1e-9);
        PlotPoint south = SkyTrackModel.ToPlot(180, 0, R);
        Assert.AreEqual(R, south.Y, 1e-9);
        PlotPoint west = SkyTrackModel.ToPlot(270, 0, R);
        Assert.AreEqual(-R, west.X, 1e-9);

        PlotPoint ring30 = SkyTrackModel.ToPlot(0, 30, R);
        Assert.AreEqual(-R * 2 / 3, ring30.Y, 1e-9, "the 30 degree ring is two thirds of the way out");
        PlotPoint ring60 = SkyTrackModel.ToPlot(0, 60, R);
        Assert.AreEqual(-R / 3, ring60.Y, 1e-9);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AzElToPointsRoundTrip()
    {
        var rng = new Random(0x4C);
        for (int i = 0; i < 2000; i++)
        {
            double az = rng.NextDouble() * 360;
            double el = rng.NextDouble() * 89.9;
            (double a, double e) = SkyTrackModel.FromPlot(SkyTrackModel.ToPlot(az, el, R), R);
            Assert.AreEqual(el, e, 1e-9);
            Assert.AreEqual(az, a, 1e-7);
        }

        // Out-of-range inputs never produce NaN or a point outside the rim.
        foreach ((double az, double el) in new[] { (-90.0, -5.0), (720.0, 120.0), (double.NaN, 10.0), (10.0, double.PositiveInfinity) })
        {
            PlotPoint p = SkyTrackModel.ToPlot(az, el, R);
            Assert.IsTrue(double.IsFinite(p.X) && double.IsFinite(p.Y) && (p.X * p.X) + (p.Y * p.Y) <= (R * R) + 1e-6);
        }

        Assert.AreEqual(270, SkyTrackModel.NormalizeAzimuth(-90), 1e-9);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CompassWordsAtBoundaries()
    {
        (double az, string key)[] cases =
        [
            (0, "n"), (22.49, "n"), (22.5, "ne"), (45, "ne"), (67.49, "ne"), (67.5, "e"), (90, "e"), (112.5, "se"), (135, "se"), (157.5, "s"), (180, "s"),
            (202.5, "sw"), (225, "sw"), (247.5, "w"), (270, "w"), (292.5, "nw"), (315, "nw"), (337.49, "nw"), (337.5, "n"), (359.99, "n"), (360, "n"), (-10, "n"), (-45, "nw"), (405, "ne"),
        ];
        foreach ((double az, string key) in cases)
        {
            Assert.AreEqual(key, SkyTrackModel.CompassKey(az), $"{az} degrees");
        }

        Assert.AreEqual("n", SkyTrackModel.CompassKey(double.NaN));
        HelpPack help = HelpPack.Embedded;
        foreach (string key in SkyTrackModel.CompassKeys)
        {
            Assert.IsFalse(string.IsNullOrWhiteSpace(help.Text(SkyTrackViewModel.SkyCompassPrefix + key)), key);
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void InterpolationAndMinuteRows()
    {
        var m = new SkyTrackModel([new(0, 350, 0), new(60, 10, 40), new(120, 30, 0)]);
        (double az, double el) = m.At(30)!.Value;
        Assert.AreEqual(0, az, 1e-9, "350 to 10 degrees goes the short way, through north");
        Assert.AreEqual(20, el, 1e-9);
        Assert.AreEqual(0, m.At(-5)!.Value.Elevation, 1e-9, "before the start clamps");
        Assert.AreEqual(30, m.At(500)!.Value.Azimuth, 1e-9, "after the end clamps");
        Assert.AreEqual(3, m.MinuteRows().Count, "the start, one minute, and the end");
        Assert.AreEqual(120, m.MinuteRows()[^1].OffsetSeconds);
        Assert.AreEqual(40, m.Peak!.Value.Elevation);
        Assert.IsFalse(new SkyTrackModel([]).HasTrack);
        Assert.IsNull(new SkyTrackModel([]).At(1));
        Assert.IsFalse(new SkyTrackModel([new(0, double.NaN, 1), new(1, 1, double.PositiveInfinity)]).HasTrack, "bad points are dropped");
    }
}

[TestClass]
public class SkyTrackViewModelTests
{
    private static readonly DateTimeOffset Start = new(2026, 11, 22, 8, 0, 0, TimeSpan.Zero);

    public TestContext TestContext { get; set; } = null!;

    private static SatellitePass Pass(DateTime start) =>
        new(25544, start, start.AddMinutes(10), start.AddMinutes(5), 62, 225, 45, 315, 600, false);

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task SummarySentence()
    {
        var predictor = new FakeSatellitePredictor
        {
            TrackFunc = (_, from, _, _) => [new TrackPoint(0, 225, 0), new TrackPoint(300, 315, 62), new TrackPoint(600, 45, 0)],
        };
        var time = new FakeTimeProvider(Start);
        var sky = new SkyTrackViewModel(predictor, HelpPack.Embedded.Text, d => d.ToString("HH:mm", System.Globalization.CultureInfo.InvariantCulture), time);
        Assert.AreEqual("Select a pass to see where the satellite will be in the sky.", sky.Summary);
        Assert.IsFalse(sky.HasPass);

        DateTime aos = Start.UtcDateTime.AddMinutes(63); // 09:03
        var row = new PassRowViewModel(Pass(aos), null, "ISS", "", "", "", [], false);
        await sky.LoadAsync(row);
        Assert.AreEqual("Rises in the south-west at 09:03, peaks at 62 degrees in the north-west at 09:08, sets in the north-east at 09:13", sky.Summary);
        Assert.AreEqual("Sky view: ISS", sky.Title);
        Assert.IsTrue(sky.Model.HasTrack);
        string[] lines = sky.TableText.Split('\n');
        Assert.AreEqual(11, lines.Length, "a line each minute from 09:03 to 09:13");
        Assert.AreEqual("09:03: south-west, 0 degrees up", lines[0]);
        Assert.AreEqual("09:08: north-west, 62 degrees up", lines[5]);
        Assert.AreEqual("09:13: north-east, 0 degrees up", lines[^1]);
        Assert.AreEqual(1, predictor.Count("track"));

        await sky.LoadAsync(null);
        Assert.IsFalse(sky.HasPass);
        Assert.AreEqual("", sky.TableText);
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task NowMarkerOnlyWhileInProgressAndFollowsTheClock()
    {
        var predictor = new FakeSatellitePredictor { TrackFunc = (_, _, _, _) => [new TrackPoint(0, 0, 0), new TrackPoint(600, 180, 0)] };
        var time = new FakeTimeProvider(Start);
        var sky = new SkyTrackViewModel(predictor, HelpPack.Embedded.Text, d => d.ToString("HH:mm", System.Globalization.CultureInfo.InvariantCulture), time);
        await sky.LoadAsync(new PassRowViewModel(Pass(Start.UtcDateTime.AddMinutes(5)), null, "ISS", "", "", "", [], false));
        Assert.IsFalse(sky.NowVisible, "the pass has not started");
        time.Advance(TimeSpan.FromMinutes(8));
        sky.Tick();
        Assert.IsTrue(sky.NowVisible);
        Assert.AreEqual(180, sky.NowOffsetSeconds, 1e-6);
        time.Advance(TimeSpan.FromMinutes(10));
        sky.Tick();
        Assert.IsFalse(sky.NowVisible, "the pass is over");
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task FailedTrackStillGivesTheSentence()
    {
        var predictor = new FakeSatellitePredictor { TrackFunc = (_, _, _, _) => [] };
        var sky = new SkyTrackViewModel(predictor, HelpPack.Embedded.Text, d => d.ToString("HH:mm", System.Globalization.CultureInfo.InvariantCulture), new FakeTimeProvider(Start));
        await sky.LoadAsync(new PassRowViewModel(Pass(Start.UtcDateTime), null, "ISS", "", "", "", [], false));
        StringAssert.StartsWith(sky.Summary, "Rises in the south-west");
        Assert.IsFalse(sky.Model.HasTrack);
        Assert.AreEqual("", sky.TableText);
    }
}
