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
/// The squelch control on the toolbar, next to <see cref="GainToolbarViewModel"/>: an on/off switch and, while it is on, a slider
/// with the level in dB. It has no state of its own: it reads the selected radio's <c>squelchEnabled</c> and <c>squelchLevel</c>
/// from the settings catalog (the values the side panel's Radio rows show) and writes them to the engine, so the toolbar, the panel
/// and the presets (which switch the squelch on or off through the engine) always agree. The range comes from the radio's own
/// <c>squelchLevel</c> descriptor. The control shows only where the Radio section shows the squelch (<see cref="IsAvailable"/>
/// follows the descriptor's visibility, so it goes away in CW, for example). The slider shows only while the radio's level row is
/// visible (the "Power" squelch type). UI thread only.
/// </summary>
public sealed class SquelchToolbarViewModel : ObservableObject, IDisposable
{
    public const string EnabledKey = "squelchEnabled";
    public const string LevelKey = "squelchLevel";
    private const int Positions = 50;

    /// <summary>After the user moves the slider, the engine's echoes are ignored this long, so a drag doesn't jump.</summary>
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
    private bool isOn;
    private bool levelVisible;
    private double levelDb = -100;
    private double minimum = -100;
    private double maximum;
    private double step = 1;

    public SquelchToolbarViewModel(IEngineClient engine, SettingsCatalog catalog, MainViewModel main, IUiDispatcher ui, TimeProvider time)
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

    /// <summary>The selected radio shows a squelch (its mode uses one).</summary>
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

    /// <summary>The squelch is on. Off by default.</summary>
    public bool IsOn
    {
        get => isOn;
        set
        {
            if (!IsAvailable || value == isOn)
            {
                return;
            }

            SetOn(value);
            Send(EnabledKey, value ? "true" : "false");
        }
    }

    /// <summary>The slider shows only while the squelch is on and the radio's level row is shown.</summary>
    public bool ShowSlider => IsAvailable && IsOn && levelVisible;

    /// <summary>The squelch level in dB.</summary>
    public double LevelDb
    {
        get => levelDb;
        set
        {
            if (!ShowSlider || !double.IsFinite(value))
            {
                return;
            }

            value = Math.Clamp(value, Minimum, Maximum);
            if (Math.Abs(value - levelDb) < Step / 2)
            {
                return; // the slider echoing a value back
            }

            SetLevel(value);
            editUntil = time.GetUtcNow() + EditWindow;
            Send(LevelKey, value.ToString("0.###", CultureInfo.InvariantCulture));
        }
    }

    /// <summary>The lowest level the radio reports.</summary>
    public double Minimum
    {
        get => minimum;
        private set => SetProperty(ref minimum, value);
    }

    /// <summary>The highest level the radio reports.</summary>
    public double Maximum
    {
        get => maximum;
        private set => SetProperty(ref maximum, value);
    }

    /// <summary>What one arrow key moves: a fiftieth of the range (at least the radio's own step), 2 dB for the usual -100 to 0.</summary>
    public double Step
    {
        get => step;
        private set => SetProperty(ref step, value);
    }

    /// <summary>"-85 dB".</summary>
    public string ValueText => TextTemplate.Fill(help.Text(HelpKeys.SquelchValue), ("db", levelDb.ToString("0", CultureInfo.InvariantCulture)));

    /// <summary>The switch's text: "On" or "Off".</summary>
    public string SwitchText => help.Text(isOn ? HelpKeys.SquelchOn : HelpKeys.SquelchOff);

    /// <summary>The plain-language tooltip.</summary>
    public string Tooltip => help.Text(HelpKeys.SquelchTip);

    /// <summary>Why there is no squelch control for this radio.</summary>
    public string UnavailableText => help.Text(HelpKeys.SquelchUnavailable);

    /// <summary>Re-reads everything from the catalog (the radio, its mode or its descriptors changed).</summary>
    public void Refresh()
    {
        if (disposed)
        {
            return;
        }

        if (!TryRead(out bool on, out double db, out SettingDescriptor level, out bool levelShown))
        {
            levelVisible = false;
            IsAvailable = false;
            return;
        }

        Minimum = level.Min;
        Maximum = level.Max;
        Step = Math.Max(level.Step, Math.Round((level.Max - level.Min) / Positions));
        if (Step <= 0)
        {
            Step = 1;
        }

        levelVisible = levelShown;
        IsAvailable = true;
        SetOn(on);
        SetLevel(Math.Clamp(db, level.Min, level.Max));
        OnPropertyChanged(nameof(ShowSlider));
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

    private string? Owner => main.SelectedVfo?.Name ?? main.Sync.RadioInstances.Order(StringComparer.Ordinal).FirstOrDefault();

    private bool TryRead(out bool on, out double db, out SettingDescriptor level, out bool levelShown)
    {
        on = false;
        db = 0;
        level = null!;
        levelShown = false;
        if (Owner is not { } owner)
        {
            return false;
        }

        var enabledId = new SettingId(owner, EnabledKey);
        var levelId = new SettingId(owner, LevelKey);
        if (!catalog.TryGet(enabledId, out SettingDescriptor enabled) || !catalog.TryGet(levelId, out level) ||
            enabled.Type != SettingType.Bool || !enabled.Visible || enabled.ReadOnly ||
            level.Type != SettingType.Float && level.Type != SettingType.Int || !(level.Max > level.Min))
        {
            return false;
        }

        levelShown = level.Visible && !level.ReadOnly;
        on = catalog.ValueOf(enabledId).ValueKind == JsonValueKind.True;
        JsonElement g = catalog.ValueOf(levelId);
        db = g.ValueKind == JsonValueKind.Number && g.TryGetDouble(out double d) && double.IsFinite(d) ? d : level.Min;
        return true;
    }

    private void SetOn(bool value)
    {
        if (SetProperty(ref isOn, value, nameof(IsOn)))
        {
            OnPropertyChanged(nameof(ShowSlider));
            OnPropertyChanged(nameof(SwitchText));
        }
    }

    private void SetLevel(double value)
    {
        if (SetProperty(ref levelDb, value, nameof(LevelDb)))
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
                Refresh(); // refused: show what the radio really has
            }
        });
    }

    private void OnMain(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(MainViewModel.SelectedVfo))
        {
            Refresh();
        }
    }

    private void OnCatalog(SettingsCatalogChange change)
    {
        if (disposed || change.Kind == SettingsChangeKind.Telemetry)
        {
            return;
        }

        if (IsAvailable && Owner is { } owner && change.Owner != owner)
        {
            return;
        }

        DateTimeOffset now = time.GetUtcNow();
        if (change.Kind == SettingsChangeKind.Values && now < editUntil && change.Keys.All(k => k == LevelKey))
        {
            settle?.Dispose();
            settle = time.CreateTimer(_ => ui.Post(Refresh), null, editUntil - now + TimeSpan.FromMilliseconds(20), Timeout.InfiniteTimeSpan);
            return;
        }

        Refresh();
    }
}
