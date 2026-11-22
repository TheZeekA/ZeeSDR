// SPDX-License-Identifier: GPL-3.0-or-later
using CommunityToolkit.Mvvm.ComponentModel;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Satellites;
using ZeeSDR.Shell.Text;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>
/// The sky view of the selected pass (Phase 4c Task 8): the track from <c>Satellite Predictor.track</c> at 10 s steps, the sentence
/// that says where the satellite rises, peaks and sets, the minute-by-minute table (the accessible form of the plot) and the
/// "now" marker while the pass is in progress. The marker moves in steps once a second (no animation, so reduced motion is
/// honoured). UI thread only.
/// </summary>
public sealed class SkyTrackViewModel : ObservableObject
{
    /// <summary>The track's step in seconds (longer for very long passes, to stay under the engine's 720-point limit).</summary>
    public const int StepSeconds = 10;

    /// <summary>The help-pack key prefix of the compass words (built at run time; listed in <c>HelpKeys.DynamicPrefixes</c>).</summary>
    public const string SkyCompassPrefix = "satellites.compass.";

    private readonly ISatellitePredictor predictor;
    private readonly Func<string, string> text;
    private readonly Func<DateTime, string> clock;
    private readonly TimeProvider time;
    private PassRowViewModel? pass;
    private SkyTrackModel model = new([]);
    private string summary = "";
    private string title = "";
    private string tableText = "";
    private double nowOffset = double.NaN;
    private int generation;

    public SkyTrackViewModel(ISatellitePredictor predictor, Func<string, string> text, Func<DateTime, string> clock, TimeProvider time)
    {
        this.predictor = predictor ?? throw new ArgumentNullException(nameof(predictor));
        this.text = text ?? throw new ArgumentNullException(nameof(text));
        this.clock = clock ?? throw new ArgumentNullException(nameof(clock));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        title = text(HelpKeys.SatellitesSkyTitle);
        summary = text(HelpKeys.SatellitesSkyNone);
    }

    public PassRowViewModel? Pass => pass;

    public SkyTrackModel Model => model;

    public bool HasPass => pass is not null;

    /// <summary>"Sky view", or "Sky view: ISS" once a pass is selected.</summary>
    public string Title
    {
        get => title;
        private set => SetProperty(ref title, value);
    }

    /// <summary>"Rises in the south-west at 14:03, peaks at 62 degrees in the north-west at 14:08, sets in the north-east at 14:13", or the prompt to select a pass.</summary>
    public string Summary
    {
        get => summary;
        private set => SetProperty(ref summary, value);
    }

    /// <summary>The minute table, one line per row: "14:03: south-west, 0 degrees up".</summary>
    public string TableText
    {
        get => tableText;
        private set => SetProperty(ref tableText, value);
    }

    /// <summary>Seconds from the start of the pass to now while it is in progress; NaN otherwise.</summary>
    public double NowOffsetSeconds
    {
        get => nowOffset;
        private set
        {
            if (SetProperty(ref nowOffset, value))
            {
                OnPropertyChanged(nameof(NowVisible));
            }
        }
    }

    public bool NowVisible => !double.IsNaN(nowOffset);

    /// <summary>The label at the rising end of the track.</summary>
    public string RisesLabel => text(HelpKeys.SatellitesSkyRises);

    /// <summary>The label at the setting end of the track.</summary>
    public string SetsLabel => text(HelpKeys.SatellitesSkySets);

    /// <summary>The letter on the plot's rim for <c>N</c>, <c>E</c>, <c>S</c> or <c>W</c>.</summary>
    public string Letter(char direction) => text(direction switch
    {
        'N' => HelpKeys.SatellitesSkyNorth,
        'E' => HelpKeys.SatellitesSkyEast,
        'S' => HelpKeys.SatellitesSkySouth,
        _ => HelpKeys.SatellitesSkyWest,
    });

    /// <summary>The compass word of an azimuth ("north-west").</summary>
    public string CompassWord(double azimuth) => text(SkyCompassPrefix + SkyTrackModel.CompassKey(azimuth));

    /// <summary>Selects a pass (or none): the sentence appears at once, the track follows when the engine answers.</summary>
    public async Task LoadAsync(PassRowViewModel? selected)
    {
        int gen = ++generation;
        pass = selected;
        OnPropertyChanged(nameof(Pass));
        OnPropertyChanged(nameof(HasPass));
        model = new SkyTrackModel([]);
        TableText = "";
        NowOffsetSeconds = double.NaN;
        if (selected is null)
        {
            Title = text(HelpKeys.SatellitesSkyTitle);
            Summary = text(HelpKeys.SatellitesSkyNone);
            OnPropertyChanged(nameof(Model));
            return;
        }

        SatellitePass p = selected.Pass;
        Title = TextTemplate.Fill(text(HelpKeys.SatellitesSkyTitleFor), ("name", selected.Name));
        Summary = TextTemplate.Fill(text(HelpKeys.SatellitesSkySummary),
            ("aosDir", CompassWord(p.AosAzimuth)), ("aos", clock(p.AosUtc)),
            ("el", UiNumber.Format(p.MaxElevation, 0, UiFormat.Culture)), ("tcaDir", CompassWord(p.TcaAzimuth)), ("tca", clock(p.TcaUtc)),
            ("losDir", CompassWord(p.LosAzimuth)), ("los", clock(p.LosUtc)));

        int step = Math.Max(StepSeconds, (int)Math.Ceiling(Math.Max(1, (p.LosUtc - p.AosUtc).TotalSeconds) / 700.0));
        EngineResult<IReadOnlyList<TrackPoint>> r = await predictor.TrackAsync(p.Norad, p.AosUtc, p.LosUtc, step).ConfigureAwait(true);
        if (gen != generation)
        {
            return;
        }

        model = new SkyTrackModel(r.Ok && r.Value is not null ? r.Value : []);
        TableText = string.Join("\n", model.MinuteRows().Select(Row(p)));
        OnPropertyChanged(nameof(Model));
        Tick();
    }

    /// <summary>Moves the "now" marker (once a second while the section is shown).</summary>
    public void Tick()
    {
        if (pass is null || !model.HasTrack)
        {
            NowOffsetSeconds = double.NaN;
            return;
        }

        double offset = (time.GetUtcNow().UtcDateTime - pass.Pass.AosUtc).TotalSeconds;
        NowOffsetSeconds = offset >= 0 && offset <= model.DurationSeconds ? offset : double.NaN;
    }

    private Func<SkyRow, string> Row(SatellitePass p) => r =>
        TextTemplate.Fill(text(HelpKeys.SatellitesSkyRow), ("time", clock(p.AosUtc.AddSeconds(r.OffsetSeconds))), ("dir", CompassWord(r.Azimuth)),
            ("el", UiNumber.Format(r.Elevation, 0, UiFormat.Culture)));
}
