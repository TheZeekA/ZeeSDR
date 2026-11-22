// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Satellites;

namespace ZeeSDR.Shell.Tests.Fakes;

/// <summary>A radio for Tune and start and Doppler tests: records every call; a tune echoes its frequency back like the engine's VFO event.</summary>
internal sealed class FakeSatelliteRadio : ISatelliteRadio
{
    private readonly object gate = new();
    private readonly List<double> tunes = [];

    public bool IsRunning { get; set; } = true;

    public bool IsFileSource { get; set; }

    public string? SelectedVfoName { get; set; } = "Radio";

    public double TunedHz { get; set; } = 100_000_000;

    public double LowHz { get; set; } = 144_000_000;

    public double HighHz { get; set; } = 147_000_000;

    public bool KnowsRange { get; set; } = true;

    /// <summary>When set, <see cref="TuneExactAsync"/> answers only once this completes (a busy engine).</summary>
    public Task? TuneGate { get; set; }

    public bool Echo { get; set; } = true;

    public List<string> Modes { get; } = [];

    public List<string> Presets { get; } = [];

    public List<string> Offered { get; } = [];

    public string? PresetProblem { get; set; }

    public EngineResult ModeResult { get; set; } = EngineResult.Success;

    public event Action<double>? TunedHzChanged;

    public double[] Tunes
    {
        get
        {
            lock (gate)
            {
                return [.. tunes];
            }
        }
    }

    public bool TryGetTunableRange(out double lowHz, out double highHz)
    {
        lowHz = LowHz;
        highHz = HighHz;
        return KnowsRange;
    }

    public Task<EngineResult> SetModeAsync(string mode)
    {
        Modes.Add(mode);
        return Task.FromResult(ModeResult);
    }

    public async Task<EngineResult> TuneExactAsync(double hz)
    {
        lock (gate)
        {
            tunes.Add(hz);
        }

        if (TuneGate is { } g)
        {
            await g.ConfigureAwait(false);
        }

        TunedHz = hz;
        if (Echo)
        {
            TunedHzChanged?.Invoke(hz);
        }

        return EngineResult.Success;
    }

    public Task<string?> ApplyPresetAsync(string presetId)
    {
        Presets.Add(presetId);
        return Task.FromResult(PresetProblem);
    }

    public void OfferDecoder(string decoderModule) => Offered.Add(decoderModule);

    /// <summary>The user retunes by hand.</summary>
    public void UserTunes(double hz)
    {
        TunedHz = hz;
        TunedHzChanged?.Invoke(hz);
    }
}
