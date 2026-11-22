// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Satellites;

namespace ZeeSDR.Shell.Tests.Fakes;

/// <summary>
/// A stand-in for the engine's <c>Satellite Predictor</c> module (the plan's method contract), so the shell is tested without the
/// native DLL. Calls complete synchronously and are recorded; passes are scripted.
/// </summary>
internal sealed class FakeSatellitePredictor : ISatellitePredictor
{
    private readonly object gate = new();
    private readonly List<string> calls = [];

    public EngineResult Ready { get; set; } = EngineResult.Success;

    public Func<IReadOnlyList<int>, DateTime, int, int, IReadOnlyList<SatellitePass>> PassesFunc { get; set; } = (_, _, _, _) => [];

    public Func<int, DateTime, long, LookResult> LookFunc { get; set; } = (_, _, _) => new LookResult(180, 45, 800, 0, 0, false);

    public Func<int, DateTime, DateTime, int, IReadOnlyList<TrackPoint>> TrackFunc { get; set; } = (_, _, _, _) => [];

    public List<ObserverLocation> Observers { get; } = [];

    public List<string> Loaded { get; } = [];

    public List<(IReadOnlyList<int> Ids, DateTime From, int Hours, int MinElevation)> PassCalls { get; } = [];

    public string? PassesNote { get; set; }

    public int LoadAccepts { get; set; } = int.MaxValue;

    public string[] Calls
    {
        get
        {
            lock (gate)
            {
                return [.. calls];
            }
        }
    }

    public int Count(string name) => Calls.Count(c => c == name);

    private void Record(string name)
    {
        lock (gate)
        {
            calls.Add(name);
        }
    }

    public Task<EngineResult> EnsureReadyAsync()
    {
        Record("ready");
        return Task.FromResult(Ready);
    }

    public Task<EngineResult<LoadSummary>> LoadAsync(string tleText)
    {
        Record("load");
        lock (gate)
        {
            Loaded.Add(tleText);
        }

        int n = TleText.Parse(tleText, out int rejected).Count;
        return Task.FromResult(new EngineResult<LoadSummary>(EngineStatus.Ok, "", new LoadSummary(Math.Min(n, LoadAccepts), rejected)));
    }

    public Task<EngineResult> SetObserverAsync(ObserverLocation location)
    {
        Record("observer");
        lock (gate)
        {
            Observers.Add(location);
        }

        return Task.FromResult(EngineResult.Success);
    }

    public Task<EngineResult<PassList>> PassesAsync(IReadOnlyList<int> ids, DateTime fromUtc, int hours, int minElevation)
    {
        Record("passes");
        lock (gate)
        {
            PassCalls.Add((ids, fromUtc, hours, minElevation));
        }

        return Task.FromResult(new EngineResult<PassList>(EngineStatus.Ok, "", new PassList(PassesFunc(ids, fromUtc, hours, minElevation), false, PassesNote)));
    }

    public Task<EngineResult<IReadOnlyList<TrackPoint>>> TrackAsync(int id, DateTime fromUtc, DateTime toUtc, int stepSeconds)
    {
        Record("track");
        return Task.FromResult(new EngineResult<IReadOnlyList<TrackPoint>>(EngineStatus.Ok, "", TrackFunc(id, fromUtc, toUtc, stepSeconds)));
    }

    public Task<EngineResult<LookResult>> LookAsync(int id, DateTime timeUtc, long downlinkHz)
    {
        Record("look");
        return Task.FromResult(new EngineResult<LookResult>(EngineStatus.Ok, "", LookFunc(id, timeUtc, downlinkHz)));
    }

    /// <summary>A pass of <paramref name="norad"/> that starts <paramref name="startsIn"/> from <paramref name="now"/> and lasts <paramref name="length"/>.</summary>
    public static SatellitePass Pass(int norad, DateTime now, TimeSpan startsIn, TimeSpan length, double maxEl)
    {
        DateTime aos = now + startsIn;
        bool inProgress = startsIn < TimeSpan.Zero;
        return new SatellitePass(norad, inProgress ? now : aos, aos + length, aos + (length / 2), maxEl, 200, 20, 310, (int)length.TotalSeconds, inProgress);
    }
}
