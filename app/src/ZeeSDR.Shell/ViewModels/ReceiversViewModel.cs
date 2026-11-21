// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Globalization;
using System.Text.Json;
using CommunityToolkit.Mvvm.ComponentModel;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Text;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>One receiver as the receivers bar shows it: its name, accent colour (0–3), frequency, mode, mute and selection.</summary>
public sealed record ReceiverItem(string Name, int ColorIndex, string FrequencyText, string Mode, bool Muted, bool Selected);

/// <summary>
/// The receivers (3c, the 3a Task 16 contract): at most four radio instances, "Radio", "Radio 2" … "Radio 4". Only radio
/// instances are receivers; a decoder's VFO (not selectable) or a tool's isn't. Add places the new receiver one channel
/// step above the selected one inside the band (else the band centre); Remove is refused for the last receiver and asks
/// first when the recorder or scanner uses it; Select goes through <c>zse_select_vfo</c>, and the Radio section, mode
/// picker, station label and the recorder's "selected receiver" follow the engine's <c>selected</c> flag. UI thread only.
/// </summary>
public sealed class ReceiversViewModel : ObservableObject, IDisposable
{
    public const int MaxReceivers = 4;
    public const string RadioModule = "radio";
    public const string FirstName = "Radio";

    private readonly IEngineClient engine;
    private readonly MainViewModel main;
    private readonly SettingsCatalog catalog;
    private readonly HelpPack help;
    private bool disposed;
    private string? error;

    public ReceiversViewModel(IEngineClient engine, MainViewModel main, SettingsCatalog catalog)
    {
        this.engine = engine ?? throw new ArgumentNullException(nameof(engine));
        this.main = main ?? throw new ArgumentNullException(nameof(main));
        this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
        help = main.Help;
        main.VfoUpdated += OnVfo;
        main.PropertyChanged += OnMain;
        catalog.Changed += OnCatalog;
        main.Sync.Resynced += Refresh; // the radio instances are known only after the resync reads the module list
        Refresh();
    }

    public ObservableCollection<ReceiverItem> Items { get; } = [];

    /// <summary>Fewer than four receivers.</summary>
    public bool CanAdd => Items.Count < MaxReceivers;

    /// <summary>What Add does, or why it can't ("Up to 4 receivers at once").</summary>
    public string AddTooltip => help.Text(CanAdd ? HelpKeys.ReceiversAdd : HelpKeys.ReceiversAtMost);

    /// <summary>True while there is more than one receiver (the bar shows; with one it stays out of the way).</summary>
    public bool HasSeveral => Items.Count > 1;

    /// <summary>The last refusal in words, or null.</summary>
    public string? Error
    {
        get => error;
        private set => SetProperty(ref error, value);
    }

    /// <summary>Asks before removing a receiver the recorder or scanner uses; null refuses such a removal.</summary>
    public IDialogs? Dialogs { get; set; }

    /// <summary>The name "Radio N" a new receiver gets: the lowest free one from 2 up.</summary>
    public string NextName()
    {
        for (int n = 2; n <= MaxReceivers; n++)
        {
            string name = FirstName + " " + n.ToString(CultureInfo.InvariantCulture);
            if (!main.Sync.RadioInstances.Contains(name))
            {
                return name;
            }
        }

        return "";
    }

    /// <summary>Adds a receiver one channel step above the selected one (inside the band), else at the band centre.</summary>
    public async Task<bool> AddAsync()
    {
        if (!CanAdd || NextName() is not { Length: > 0 } name)
        {
            Error = help.Text(HelpKeys.ReceiversAtMost);
            return false;
        }

        EngineResult r = await engine.CreateInstanceAsync(RadioModule, name).ConfigureAwait(true);
        if (!r.Ok)
        {
            Error = string.IsNullOrEmpty(r.Message) ? help.Text(HelpKeys.ReceiversCouldNotAdd) : r.Message;
            return false;
        }

        Error = null;
        await engine.TuneVfoAsync(name, PlaceFor()).ConfigureAwait(true);
        return true;
    }

    /// <summary>Where a new receiver goes: the selected one's frequency plus one channel step, inside the band; else the centre.</summary>
    public double PlaceFor()
    {
        double centre = main.CentreHz;
        double half = main.BandHz / 2;
        if (main.SelectedVfo is { } sel)
        {
            double step = sel.SnapInterval > 0 ? sel.SnapInterval : Math.Max(sel.BandwidthHz, 12_500);
            double hz = centre + sel.OffsetHz + step;
            if (half <= 0 || Math.Abs(hz - centre) + (sel.BandwidthHz / 2) <= half)
            {
                return hz;
            }

            hz = centre + sel.OffsetHz - step; // above leaves the band: below
            if (half <= 0 || Math.Abs(hz - centre) + (sel.BandwidthHz / 2) <= half)
            {
                return hz;
            }
        }

        return centre;
    }

    /// <summary>Removes a receiver. The last one can't go; one the recorder or scanner uses is removed only after a yes.</summary>
    public async Task<bool> RemoveAsync(string name)
    {
        ArgumentNullException.ThrowIfNull(name);
        if (Items.Count <= 1 || !Items.Any(i => i.Name == name))
        {
            Error = help.Text(HelpKeys.ReceiversLastOne);
            return false;
        }

        if (UsedBy(name) is { } user)
        {
            if (Dialogs is not { } d || !await d.ConfirmRemoveReceiverAsync(name, user).ConfigureAwait(true))
            {
                return false;
            }
        }

        EngineResult r = await engine.DeleteInstanceAsync(name).ConfigureAwait(true);
        Error = r.Ok ? null : r.Message;
        return r.Ok;
    }

    /// <summary>
    /// What a removal would stop, in words ("the recording", "the scan"), or null: the recorder while it records that
    /// receiver's sound, the scanner while it scans with it ("" means the selected receiver for both).
    /// </summary>
    public string? UsedBy(string name)
    {
        bool selected = main.SelectedVfo?.Name == name;
        bool Uses(string owner, string key) => catalog.ValueOf(new SettingId(owner, key)) is { ValueKind: JsonValueKind.String } v
            && (v.GetString() == name || (v.GetString() == "" && selected));
        var users = new List<string>();
        if (catalog.TelemetryOf(new SettingId("Recorder", "recording")).ValueKind == JsonValueKind.True
            && Str(catalog.ValueOf(new SettingId("Recorder", "mode"))) != "baseband" && Uses("Recorder", "audioStream"))
        {
            users.Add(help.Text(HelpKeys.ReceiversUsedByRecorder));
        }

        if (Str(catalog.TelemetryOf(new SettingId("Scanner", "state"))) is "scanning" or "listening" && Uses("Scanner", "vfo"))
        {
            users.Add(help.Text(HelpKeys.ReceiversUsedByScanner));
        }

        return users.Count == 0 ? null : string.Join(" " + help.Text(HelpKeys.ReceiversAnd) + " ", users);
    }

    public Task<EngineResult> SelectAsync(string name)
    {
        ArgumentNullException.ThrowIfNull(name);
        return engine.SelectVfoAsync(name);
    }

    /// <summary>Mutes or unmutes a receiver's sound (<c>core/stream.&lt;name&gt;.muted</c>).</summary>
    public async Task ToggleMuteAsync(string name)
    {
        ArgumentNullException.ThrowIfNull(name);
        bool muted = catalog.ValueOf(new SettingId("core", $"stream.{name}.muted")).ValueKind == JsonValueKind.True;
        EngineResult r = await engine.SetValueAsync("core", $"stream.{name}.muted", muted ? "false" : "true").ConfigureAwait(true);
        Error = r.Ok ? null : r.Message;
    }

    public void Dispose()
    {
        if (disposed)
        {
            return;
        }

        disposed = true;
        main.VfoUpdated -= OnVfo;
        main.PropertyChanged -= OnMain;
        catalog.Changed -= OnCatalog;
        main.Sync.Resynced -= Refresh;
    }

    private static string? Str(JsonElement v) => v.ValueKind == JsonValueKind.String ? v.GetString() : null;

    /// <summary>The receivers in name order ("Radio" first), from the VFOs that are radio instances and selectable.</summary>
    private void Refresh()
    {
        if (disposed)
        {
            return;
        }

        IReadOnlySet<string> radios = main.Sync.RadioInstances;
        var list = main.AllVfos.Values
            .Where(v => v.Selectable && radios.Contains(v.Name))
            .OrderBy(v => v.Name == FirstName ? 0 : 1).ThenBy(v => v.Name, StringComparer.Ordinal)
            .Take(MaxReceivers)
            .Select((v, i) => new ReceiverItem(v.Name, ColorOf(v.Name), FrequencyText.Short(main.CentreHz + v.OffsetHz, UiFormat.Culture),
                Str(catalog.ValueOf(new SettingId(v.Name, "mode"))) ?? "",
                catalog.ValueOf(new SettingId("core", $"stream.{v.Name}.muted")).ValueKind == JsonValueKind.True, v.Selected))
            .ToList();
        if (list.SequenceEqual(Items))
        {
            return;
        }

        Items.Clear();
        foreach (ReceiverItem i in list)
        {
            Items.Add(i);
        }

        OnPropertyChanged(nameof(CanAdd));
        OnPropertyChanged(nameof(AddTooltip));
        OnPropertyChanged(nameof(HasSeveral));
    }

    /// <summary>The accent colour of a receiver: "Radio" 0, "Radio N" N − 1 (so a receiver keeps its colour when another goes).</summary>
    public static int ColorOf(string name)
    {
        ArgumentNullException.ThrowIfNull(name);
        int space = name.LastIndexOf(' ');
        return space > 0 && int.TryParse(name.AsSpan(space + 1), NumberStyles.None, CultureInfo.InvariantCulture, out int n) && n is >= 2 and <= MaxReceivers
            ? n - 1
            : 0;
    }

    private void OnVfo(string name, VfoState? state) => Refresh();

    private void OnMain(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName is nameof(MainViewModel.SelectedVfo) or nameof(MainViewModel.TunedHz))
        {
            Refresh();
        }
    }

    private void OnCatalog(SettingsCatalogChange c)
    {
        if (c.Owner == "core" || main.Sync.RadioInstances.Contains(c.Owner))
        {
            Refresh();
        }
    }
}
