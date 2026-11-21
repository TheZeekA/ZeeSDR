// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using System.Globalization;
using System.Text.Json;
using CommunityToolkit.Mvvm.ComponentModel;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>
/// The gain control on the toolbar: an "Auto" switch and, while Auto is off, a slider with the gain in dB. It has no state of
/// its own: it reads the selected source's <c>gainMode</c> and <c>gain</c> from the settings catalog (the same values the side
/// panel's rows show) and writes them to the engine, so the toolbar and the panel always agree. The range comes from the
/// source's own <c>gain</c> descriptor (the RTL-SDR reports what its tuner supports), not from numbers here. A source with no
/// <c>gainMode</c> and <c>gain</c> shows nothing (<see cref="IsAvailable"/> false, <see cref="UnavailableText"/> says why).
/// Presets never write these settings. UI thread only.
/// </summary>
public sealed class GainToolbarViewModel : ObservableObject, IDisposable
{
    public const string ModeKey = "gainMode";
    public const string GainKey = "gain";
    private const string Auto = "auto";
    private const string Manual = "manual";
    private const int Positions = 50;

    /// <summary>After the user moves the slider, the engine's echoes (it snaps to the tuner's nearest step) are ignored this long, so a drag doesn't jump.</summary>
    public static readonly TimeSpan EditWindow = TimeSpan.FromMilliseconds(300);

    private readonly IEngineClient engine;
    private readonly SettingsCatalog catalog;
    private readonly MainViewModel main;
    private readonly IUiDispatcher ui;
    private readonly TimeProvider time;
    private readonly HelpPack help;
    private ITimer? settle;
    private DateTimeOffset editUntil = DateTimeOffset.MinValue;
    private bool disposed;
    private bool isAvailable;
    private bool isAuto = true;
    private double gainDb;
    private double minimum;
    private double maximum = 1;
    private double step = 1;

    public GainToolbarViewModel(IEngineClient engine, SettingsCatalog catalog, MainViewModel main, IUiDispatcher ui, TimeProvider time)
    {
        this.engine = engine ?? throw new ArgumentNullException(nameof(engine));
        this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
        this.main = main ?? throw new ArgumentNullException(nameof(main));
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        help = main.Help;
        main.PropertyChanged += OnMain;
        catalog.Changed += OnCatalog;
        Refresh();
    }

    /// <summary>The selected source has an Auto/Manual choice and a gain range.</summary>
    public bool IsAvailable
    {
        get => isAvailable;
        private set
        {
            if (SetProperty(ref isAvailable, value))
            {
                OnPropertyChanged(nameof(ShowSlider));
            }
        }
    }

    /// <summary>The source chooses its own gain. True by default.</summary>
    public bool IsAuto
    {
        get => isAuto;
        set
        {
            if (!IsAvailable || value == isAuto)
            {
                return;
            }

            SetAuto(value);
            Send(ModeKey, value ? "\"auto\"" : "\"manual\"");
        }
    }

    /// <summary>The slider shows only while the gain is manual.</summary>
    public bool ShowSlider => IsAvailable && !IsAuto;

    /// <summary>The gain in dB (the source's own steps; the engine moves a typed or dragged value to the nearest one).</summary>
    public double GainDb
    {
        get => gainDb;
        set
        {
            if (!IsAvailable || IsAuto || !double.IsFinite(value))
            {
                return;
            }

            value = Math.Clamp(value, Minimum, Maximum);
            if (Math.Abs(value - gainDb) < Step / 2)
            {
                return; // the slider echoing a snapped value back
            }

            SetGain(value);
            editUntil = time.GetUtcNow() + EditWindow;
            Send(GainKey, value.ToString("0.###", CultureInfo.InvariantCulture));
        }
    }

    /// <summary>The lowest gain the source reports.</summary>
    public double Minimum
    {
        get => minimum;
        private set => SetProperty(ref minimum, value);
    }

    /// <summary>The highest gain the source reports.</summary>
    public double Maximum
    {
        get => maximum;
        private set => SetProperty(ref maximum, value);
    }

    /// <summary>What one arrow key moves: a fiftieth of the range (at least the source's own step), about 1 dB for an RTL-SDR.</summary>
    public double Step
    {
        get => step;
        private set => SetProperty(ref step, value);
    }

    /// <summary>"27.7 dB".</summary>
    public string ValueText => TextTemplate.Fill(help.Text(HelpKeys.GainValue), ("db", gainDb.ToString("0.0", CultureInfo.InvariantCulture)));

    /// <summary>The plain-language tooltip.</summary>
    public string Tooltip => help.Text(HelpKeys.GainTip);

    /// <summary>The Auto switch's tooltip (what Auto does, then the same advice).</summary>
    public string AutoTooltip => help.Text(HelpKeys.GainAutoTip);

    /// <summary>Why there is no gain control for this source.</summary>
    public string UnavailableText => help.Text(HelpKeys.GainUnavailable);

    /// <summary>Re-reads everything from the catalog (the source changed, or the source's descriptor did).</summary>
    public void Refresh()
    {
        if (disposed)
        {
            return;
        }

        if (!TryRead(out bool auto, out double db, out SettingDescriptor gain))
        {
            IsAvailable = false;
            return;
        }

        Minimum = gain.Min;
        Maximum = gain.Max;
        Step = Math.Max(gain.Step, Math.Round((gain.Max - gain.Min) / Positions));
        if (Step <= 0)
        {
            Step = 1;
        }

        IsAvailable = true;
        SetAuto(auto);
        SetGain(Math.Clamp(db, gain.Min, gain.Max));
    }

    public void Dispose()
    {
        if (disposed)
        {
            return;
        }

        disposed = true;
        main.PropertyChanged -= OnMain;
        catalog.Changed -= OnCatalog;
        settle?.Dispose();
    }

    private string? Owner => main.SelectedSource is { Length: > 0 } s ? "source." + s : null;

    private bool TryRead(out bool auto, out double db, out SettingDescriptor gain)
    {
        auto = true;
        db = 0;
        gain = null!;
        if (Owner is not { } owner)
        {
            return false;
        }

        var modeId = new SettingId(owner, ModeKey);
        var gainId = new SettingId(owner, GainKey);
        if (!catalog.TryGet(modeId, out SettingDescriptor mode) || !catalog.TryGet(gainId, out gain) ||
            gain.Type != SettingType.Float && gain.Type != SettingType.Int ||
            !(gain.Max > gain.Min) ||
            !mode.Options.Any(o => o.Value == Auto) || !mode.Options.Any(o => o.Value == Manual))
        {
            return false;
        }

        JsonElement m = catalog.ValueOf(modeId);
        auto = !(m.ValueKind == JsonValueKind.String && m.GetString() == Manual);
        JsonElement g = catalog.ValueOf(gainId);
        db = g.ValueKind == JsonValueKind.Number && g.TryGetDouble(out double d) && double.IsFinite(d) ? d : gain.Min;
        return true;
    }

    private void SetAuto(bool value)
    {
        if (SetProperty(ref isAuto, value, nameof(IsAuto)))
        {
            OnPropertyChanged(nameof(ShowSlider));
        }
    }

    private void SetGain(double value)
    {
        if (SetProperty(ref gainDb, value, nameof(GainDb)))
        {
            OnPropertyChanged(nameof(ValueText));
        }
    }

    private void Send(string key, string json)
    {
        if (Owner is not { } owner)
        {
            return;
        }

        engine.SetValueCoalesced(owner, key, json, r =>
        {
            if (!r.Ok && !disposed)
            {
                Refresh(); // refused: show what the source really has
            }
        });
    }

    private void OnMain(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(MainViewModel.SelectedSource))
        {
            Refresh();
        }
    }

    private void OnCatalog(SettingsCatalogChange change)
    {
        if (disposed || Owner is not { } owner || change.Owner != owner)
        {
            return;
        }

        if (change.Kind == SettingsChangeKind.Telemetry)
        {
            return;
        }

        DateTimeOffset now = time.GetUtcNow();
        if (change.Kind == SettingsChangeKind.Values && now < editUntil && change.Keys.All(k => k == GainKey))
        {
            // The user is dragging: let the echo wait, then show what the source settled on.
            settle?.Dispose();
            settle = time.CreateTimer(_ => ui.Post(Refresh), null, editUntil - now + TimeSpan.FromMilliseconds(20), Timeout.InfiniteTimeSpan);
            return;
        }

        Refresh();
    }
}
