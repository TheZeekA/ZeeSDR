// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using System.Text.Json;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Presets;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>
/// The "What are you listening to?" picker (P6): the presets, then Custom. <see cref="Current"/> is the last applied preset
/// while the radio still matches it (its mode, and a frequency inside its ranges; after an apply that could not tune, the
/// frequency it was left at), else Custom. Only
/// <see cref="ChooseCommand"/> (a user's pick) and <see cref="ApplyAsync"/> (the first-run wizard) apply anything:
/// loading, recomputing and a programmatic Custom send nothing. UI thread only.
/// </summary>
public sealed class PresetPickerViewModel : ObservableObject, IDisposable
{
    private readonly PresetCatalog catalog;
    private readonly PresetApplier applier;
    private readonly MainViewModel main;
    private readonly SettingsCatalog settings;
    private readonly AppSettingsStore store;
    private readonly AsyncRelayCommand<PresetItem> choose;
    private readonly Dictionary<string, PresetItem> itemsById;
    private PresetItem current;
    private bool isApplying;
    private PresetItem? applying; // the user's pick being applied
    private PresetItem? queued;   // the latest pick made while another applies: applied next
    private bool disposed;
    private (string Id, double TunedHz)? notTuned;

    public PresetPickerViewModel(PresetCatalog catalog, PresetApplier applier, MainViewModel main, SettingsCatalog settings,
        AppSettingsStore store, HelpPack help)
    {
        this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
        this.applier = applier ?? throw new ArgumentNullException(nameof(applier));
        this.main = main ?? throw new ArgumentNullException(nameof(main));
        this.settings = settings ?? throw new ArgumentNullException(nameof(settings));
        this.store = store ?? throw new ArgumentNullException(nameof(store));
        ArgumentNullException.ThrowIfNull(help);

        Custom = new PresetItem(PresetItem.CustomId, help.Text(HelpKeys.PresetCustom), "", IsCustom: true);
        List<PresetItem> items = [.. catalog.All.Select(p => new PresetItem(p.Id, p.Label, p.Description, IsCustom: false)), Custom];
        Items = items;
        itemsById = items.Where(i => !i.IsCustom).ToDictionary(i => i.Id, StringComparer.Ordinal);
        current = Custom;
        // Concurrent executions: a pick while another applies is queued by ChooseAsync, never refused by the command.
        choose = new AsyncRelayCommand<PresetItem>(ChooseAsync, AsyncRelayCommandOptions.AllowConcurrentExecutions);

        main.PropertyChanged += OnMainChanged;
        settings.Changed += OnSettingsChanged;
        Recompute();
    }

    /// <summary>The result <see cref="ApplyAsync"/> gives while another apply is still running.</summary>
    public const string BusyMessage = "Another preset is still being applied. Please try again in a moment.";

    /// <summary>Raised after a user's pick was applied (any outcome but a Custom pick, which does nothing).</summary>
    public event Action<PresetResult>? Applied;

    /// <summary>The presets in catalog order, then Custom.</summary>
    public IReadOnlyList<PresetItem> Items { get; }

    /// <summary>The built-in Custom item (the last of <see cref="Items"/>).</summary>
    public PresetItem Custom { get; }

    /// <summary>The preset the radio is set up for, or <see cref="Custom"/>. Setting it from the UI sends nothing: use <see cref="ChooseCommand"/>.</summary>
    public PresetItem Current
    {
        get => current;
        private set
        {
            if (SetProperty(ref current, value))
            {
                OnPropertyChanged(nameof(Showing));
            }
        }
    }

    /// <summary>What the list shows: the latest pick still waiting, else the one being applied, else <see cref="Current"/>.</summary>
    public PresetItem Showing => queued ?? applying ?? current;

    /// <summary>True while a pick is being applied.</summary>
    public bool IsApplying
    {
        get => isApplying;
        private set => SetProperty(ref isApplying, value);
    }

    /// <summary>A user's pick: Custom does nothing, anything else is applied.</summary>
    public IAsyncRelayCommand<PresetItem> ChooseCommand => choose;

    /// <summary>Works out <see cref="Current"/> again. Sends nothing.</summary>
    public void Recompute()
    {
        if (disposed)
        {
            return;
        }

        Current = Matching() is { } p && itemsById.TryGetValue(p.Id, out PresetItem? item) ? item : Custom;
    }

    public void Dispose()
    {
        if (disposed)
        {
            return;
        }

        disposed = true;
        main.PropertyChanged -= OnMainChanged;
        settings.Changed -= OnSettingsChanged;
    }

    private Preset? Matching()
    {
        if (store.Current.LastPreset is not { } last || catalog.Get(last) is not { } p || p.InfoOnly)
        {
            return null;
        }

        if (p.Mode is { } mode)
        {
            string? radio = RadioOwner();
            if (radio is null)
            {
                return null;
            }

            JsonElement now = settings.ValueOf(new SettingId(radio, "mode"));
            if (now.ValueKind != JsonValueKind.String || !string.Equals(now.GetString(), mode, StringComparison.Ordinal))
            {
                return null;
            }
        }

        // A preset applied without its tune (a recording with a fixed centre, R9) stays current until the frequency moves.
        bool stayed = notTuned is { } n && n.Id == p.Id && n.TunedHz == main.TunedHz;
        return stayed || p.Covers(main.TunedHz, applier.Region) ? p : null;
    }

    private string? RadioOwner() => main.SelectedVfo?.Name ?? main.Sync.RadioInstances.Order(StringComparer.Ordinal).FirstOrDefault();

    /// <summary>
    /// Applies <paramref name="preset"/> and records it as what the radio is set up for: the one path every apply takes
    /// (a user's pick and the first-run wizard's Finish), so <see cref="Current"/> always follows. <c>LastPreset</c> is
    /// saved for <see cref="PresetOutcome.Applied"/> and <see cref="PresetOutcome.AppliedNotTuned"/> (R9). It does not
    /// raise <see cref="Applied"/>, which is for a user's pick.
    /// </summary>
    public async Task<PresetResult> ApplyAsync(Preset preset)
    {
        ArgumentNullException.ThrowIfNull(preset);
        if (isApplying)
        {
            // Never two applies at once (their tunes and mode changes would interleave): the one running decides.
            return new PresetResult(PresetOutcome.Failed, BusyMessage);
        }

        IsApplying = true;
        PresetResult result;
        try
        {
            result = await applier.ApplyAsync(preset).ConfigureAwait(true);
            if (result.Outcome is PresetOutcome.Applied or PresetOutcome.AppliedNotTuned)
            {
                // Saved even when not tuned (R9): Airband on a recording is still what the radio is set up for.
                store.Update(a => a.LastPreset = preset.Id);
                notTuned = result.Outcome == PresetOutcome.AppliedNotTuned ? (preset.Id, main.TunedHz) : null;
                main.Decoders.Offer(result.OfferDecoder); // a decoder is offered, never turned on (P10)
                await main.Decoders.TurnOffAllExceptAsync(preset.Decoder).ConfigureAwait(true); // a decoder of another band goes off (owner bug, beta.5)
            }
        }
        finally
        {
            IsApplying = false;
        }

        Recompute();
        return result;
    }

    /// <summary>
    /// A user's pick. Owner bug (0.2.0-beta.5): a pick while another is still applying was dropped and the list went back.
    /// Now it waits and is applied next; only the latest waiting pick is kept. Two applies never overlap.
    /// </summary>
    private async Task ChooseAsync(PresetItem? item)
    {
        if (disposed || item is null || item.IsCustom || catalog.Get(item.Id) is null)
        {
            return;
        }

        if (applying is not null || isApplying)
        {
            queued = item; // the latest wins
            OnPropertyChanged(nameof(Showing));
            return;
        }

        PresetItem? next = item;
        while (next is not null && !disposed && catalog.Get(next.Id) is { } preset)
        {
            applying = next;
            queued = null;
            OnPropertyChanged(nameof(Showing));
            PresetResult result;
            try
            {
                result = await ApplyAsync(preset).ConfigureAwait(true);
            }
            finally
            {
                applying = null;
            }

            if (!disposed)
            {
                Applied?.Invoke(result);
            }

            next = queued;
        }

        queued = null;
        OnPropertyChanged(nameof(Showing));
    }

    private void OnMainChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName is nameof(MainViewModel.TunedHz) or nameof(MainViewModel.SelectedVfo) or null)
        {
            Recompute();
        }
    }

    private void OnSettingsChanged(SettingsCatalogChange c)
    {
        if (c.Kind == SettingsChangeKind.OwnerReplaced || (c.Kind == SettingsChangeKind.Values && c.Keys.Contains("mode")))
        {
            Recompute();
        }
    }
}
