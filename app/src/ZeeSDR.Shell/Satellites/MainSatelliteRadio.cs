// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Presets;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Satellites;

/// <summary>
/// The real <see cref="ISatelliteRadio"/>: the main view-model's selected radio, the engine's exact tune and the preset picker.
/// The Doppler timer reads from a pool thread, so everything it reads comes from an immutable snapshot taken on the UI thread
/// whenever the main view-model changes (never from the view-model's own lists).
/// </summary>
public sealed class MainSatelliteRadio : ISatelliteRadio
{
    private const string FileSourceName = "File";

    private sealed record Snapshot(bool Running, bool File, string? Vfo, double CentreHz, double BandHz, double TunedHz);

    private readonly MainViewModel main;
    private readonly IEngineClient engine;
    private readonly Func<PresetPickerViewModel?> picker;
    private readonly Func<PresetCatalog?> presets;
    private volatile Snapshot snap;
    private double lastTuned;

    public MainSatelliteRadio(MainViewModel main, IEngineClient engine, Func<PresetPickerViewModel?> picker, Func<PresetCatalog?> presets)
    {
        this.main = main ?? throw new ArgumentNullException(nameof(main));
        this.engine = engine ?? throw new ArgumentNullException(nameof(engine));
        this.picker = picker ?? throw new ArgumentNullException(nameof(picker));
        this.presets = presets ?? throw new ArgumentNullException(nameof(presets));
        snap = Take();
        lastTuned = snap.TunedHz;
        main.PropertyChanged += OnMainChanged;
        main.VfoUpdated += OnVfoUpdated;
    }

    /// <inheritdoc/>
    public event Action<double>? TunedHzChanged;

    /// <inheritdoc/>
    public bool IsRunning => snap.Running;

    /// <inheritdoc/>
    public bool IsFileSource => snap.File;

    /// <inheritdoc/>
    public string? SelectedVfoName => snap.Vfo;

    /// <inheritdoc/>
    public double TunedHz => snap.TunedHz;

    /// <inheritdoc/>
    public bool TryGetTunableRange(out double lowHz, out double highHz)
    {
        Snapshot s = snap;
        if (s.BandHz > 0 && double.IsFinite(s.BandHz) && double.IsFinite(s.CentreHz))
        {
            lowHz = s.CentreHz - (s.BandHz / 2);
            highHz = s.CentreHz + (s.BandHz / 2);
            return true;
        }

        lowHz = highHz = 0;
        return false;
    }

    /// <inheritdoc/>
    public Task<EngineResult> SetModeAsync(string mode)
    {
        string? radio = main.SelectedVfo?.Name;
        return radio is null
            ? Task.FromResult(new EngineResult(EngineStatus.NotFound, "There is no radio to set up."))
            : engine.SetValueAsync(radio, "mode", MainViewModel.JsonString(mode));
    }

    /// <inheritdoc/>
    public Task<EngineResult> TuneExactAsync(double hz)
    {
        // A null or empty VFO name would make the engine retune the tuner's centre: refuse instead.
        string? vfo = snap.Vfo;
        return string.IsNullOrEmpty(vfo)
            ? Task.FromResult(new EngineResult(EngineStatus.NotFound, "There is no radio to tune."))
            : engine.TuneVfoExactAsync(vfo, hz);
    }

    /// <inheritdoc/>
    public async Task<string?> ApplyPresetAsync(string presetId)
    {
        if (picker() is not { } p || presets()?.Get(presetId) is not { } preset)
        {
            return "That preset is not available.";
        }

        PresetResult r = await p.ApplyAsync(preset).ConfigureAwait(true);
        return r.Outcome is PresetOutcome.Applied or PresetOutcome.AppliedNotTuned ? null : r.Message;
    }

    /// <inheritdoc/>
    public void OfferDecoder(string decoderModule) => main.Decoders.ShowOffer(decoderModule);

    /// <summary>Stops listening to the main view-model (the window is closing).</summary>
    public void Detach()
    {
        main.PropertyChanged -= OnMainChanged;
        main.VfoUpdated -= OnVfoUpdated;
    }

    private Snapshot Take() => new(main.RunState == RunState.Running, string.Equals(main.SelectedSource, FileSourceName, StringComparison.Ordinal),
        main.SelectedVfo?.Name, main.CentreHz, main.BandHz, main.TunedHz);

    private void OnVfoUpdated(string name, VfoState? state) => Refresh();

    private void OnMainChanged(object? sender, PropertyChangedEventArgs e) => Refresh();

    private void Refresh()
    {
        snap = Take(); // UI thread
        if (snap.TunedHz != lastTuned)
        {
            lastTuned = snap.TunedHz;
            TunedHzChanged?.Invoke(lastTuned);
        }
    }
}
