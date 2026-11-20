// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Text.Json;
using CommunityToolkit.Mvvm.ComponentModel;
using ZeeSDR.Shell.Connections;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>
/// The settings side panel: sections of groups of setting rows, built from the <see cref="SettingsCatalog"/> and kept
/// in step with it incrementally. UI thread only.
/// </summary>
/// <remarks>
/// <list type="bullet">
/// <item>Value, visibility and readout changes update the existing rows in place: no collection changes.</item>
/// <item>An owner replaced or removed rebuilds only that owner's rows. Rows whose key, section and group survive keep
/// their identity (and an edit in progress).</item>
/// <item>Tier, pin and selected-source changes recompute <c>IsShown</c> everywhere. A source switch also swaps the
/// source rows: only the selected source's settings are in the panel.</item>
/// <item>Shown = <see cref="TierFilter.IsShown"/>. A group is shown when one of its rows is, a section when one of its
/// groups is. The Bookmarks section holds the bookmark list rather than settings, so it is always shown.</item>
/// <item>Section order and collapsed state are persisted in <c>shell.json</c>; sections the saved order does not know
/// are appended.</item>
/// </list>
/// </remarks>
public sealed class SettingsPanelViewModel : ObservableObject, IDisposable
{
    private const string AppOwnerPrefix = "app.";
    private const string SourceOwnerPrefix = "source.";
    private const string TierKey = "ui.tier";

    private readonly SettingsCatalog catalog;
    private readonly SettingsSync sync;
    private readonly AppSettingsStore store;
    private readonly ISettingBackend engineBackend;
    private readonly ISettingBackend appBackend;
    private readonly IFilePicker picker;
    private readonly IUiDispatcher ui;
    private readonly TimeProvider time;
    private readonly Dictionary<string, SectionViewModel> sections = new(StringComparer.Ordinal);
    private readonly Dictionary<SettingId, Row> rows = [];
    private HashSet<string> radioInstances;
    private string? selectedRadio;
    private Tier tier;
    private string? selectedSource;
    private bool disposed;

    /// <summary>The LAN guard in front of the engine backend; the app sets its <see cref="LanGuardBackend.Confirm"/>.</summary>
    public LanGuardBackend Lan { get; }

    /// <summary>The Scanner's guard in front of the LAN guard; the app sets its preset band and range-by-hand hooks.</summary>
    public Scanning.ScannerStartGuard Scanner { get; }

    public SettingsPanelViewModel(SettingsCatalog c, SettingsSync s, AppSettingsStore store, IEngineClient e, ISettingBackend engineBackend,
        ISettingBackend appBackend, IFilePicker picker, IUiDispatcher ui, TimeProvider time)
    {
        catalog = c ?? throw new ArgumentNullException(nameof(c));
        sync = s ?? throw new ArgumentNullException(nameof(s));
        this.store = store ?? throw new ArgumentNullException(nameof(store));
        ArgumentNullException.ThrowIfNull(e);
        Lan = new LanGuardBackend(engineBackend ?? throw new ArgumentNullException(nameof(engineBackend)), c);
        Scanner = new Scanning.ScannerStartGuard(Lan, c);
        this.engineBackend = Scanner; // ruling I2: every row's change passes the LAN guard; a scan never uses a decoder's VFO
        this.appBackend = appBackend ?? throw new ArgumentNullException(nameof(appBackend));
        this.picker = picker ?? throw new ArgumentNullException(nameof(picker));
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        this.time = time ?? throw new ArgumentNullException(nameof(time));

        radioInstances = new HashSet<string>(sync.RadioInstances, StringComparer.Ordinal);
        tier = ReadTier() ?? Tier.Simple;
        foreach (string id in OrderedDefaults())
        {
            AddSection(id);
        }

        foreach (string owner in catalog.Owners)
        {
            RebuildOwner(owner);
        }

        RecomputeShown();
        catalog.Changed += OnCatalogChanged;
        sync.Resynced += OnResynced;
    }

    /// <summary>The view should expand to and scroll the row into view.</summary>
    public event Action<SettingViewModel>? RevealRequested;

    /// <summary>An advanced setting was chosen while in Simple: the view offers "Pin to Simple" / "Show Advanced".</summary>
    public event Action<SettingViewModel>? AdvancedRevealRequested;

    public ObservableCollection<SectionViewModel> Sections { get; } = [];

    /// <summary>
    /// When true (the default, for a panel on its own) the panel follows the engine's <c>core/ui.tier</c> echoes. The
    /// <see cref="MainViewModel"/> turns it off: it is then the only writer of <see cref="Tier"/>, with its own echo
    /// suppression, so a stale echo can't flip the panel back during a quick double toggle.
    /// </summary>
    public bool FollowsEngineTier { get; set; } = true;

    /// <summary>The Simple/Advanced tier. It follows the engine's <c>core/ui.tier</c> unless <see cref="FollowsEngineTier"/> is off.</summary>
    public Tier Tier
    {
        get => tier;
        set
        {
            if (SetProperty(ref tier, value))
            {
                RecomputeShown();
            }
        }
    }

    /// <summary>The selected receiver (3c): only its settings are in the Radio section. Changing it sends nothing.</summary>
    public string? SelectedRadio
    {
        get => selectedRadio;
        set
        {
            if (SetProperty(ref selectedRadio, value))
            {
                foreach (string owner in catalog.Owners.Where(o => radioInstances.Contains(o)))
                {
                    RebuildOwner(owner);
                }

                RecomputeShown();
            }
        }
    }

    /// <summary>The selected source's bare name (for example <c>RTL-SDR</c>); only its settings are in the panel.</summary>
    public string? SelectedSource
    {
        get => selectedSource;
        set
        {
            if (SetProperty(ref selectedSource, value))
            {
                foreach (string owner in catalog.Owners.Where(o => o.StartsWith(SourceOwnerPrefix, StringComparison.Ordinal)))
                {
                    RebuildOwner(owner);
                }

                RecomputeShown();
            }
        }
    }

    /// <summary>The row of <paramref name="id"/>, or null when it is not in the panel.</summary>
    public SettingViewModel? Find(SettingId id) => rows.TryGetValue(id, out Row? r) ? r.Vm : null;

    /// <summary>Expands the row's section and raises <see cref="RevealRequested"/>.</summary>
    public void Reveal(SettingId id)
    {
        if (!rows.TryGetValue(id, out Row? r))
        {
            return;
        }

        r.Section.IsExpanded = true;
        RevealRequested?.Invoke(r.Vm);
    }

    /// <summary>Raises <see cref="AdvancedRevealRequested"/> for an advanced setting chosen while in Simple.</summary>
    public void RevealAdvanced(SettingId id)
    {
        if (rows.TryGetValue(id, out Row? r))
        {
            AdvancedRevealRequested?.Invoke(r.Vm);
        }
    }

    /// <summary>Moves a section (indexes into <see cref="Sections"/>) and saves the order.</summary>
    public void MoveSection(int from, int to)
    {
        if (from < 0 || from >= Sections.Count || to < 0 || to >= Sections.Count || from == to)
        {
            return;
        }

        Sections.Move(from, to);
        var order = Sections.Select(s => s.Id).ToList();
        foreach (string saved in store.Current.SectionOrder)
        {
            if (!order.Contains(saved))
            {
                order.Add(saved); // an absent owner's section keeps a place for when it comes back
            }
        }

        store.Update(a => a.SectionOrder = order);
    }

    public void Dispose()
    {
        if (disposed)
        {
            return;
        }

        disposed = true;
        catalog.Changed -= OnCatalogChanged;
        sync.Resynced -= OnResynced;
        foreach (SectionViewModel s in sections.Values)
        {
            s.PropertyChanged -= OnSectionPropertyChanged;
        }

        foreach (Row r in rows.Values)
        {
            r.Vm.PinToggled -= OnPinToggled;
            r.Vm.Dispose();
        }

        rows.Clear();
    }

    private static Tier? ParseTier(JsonElement v) =>
        v.ValueKind != JsonValueKind.String ? null
        : v.GetString() switch
        {
            "simple" => Tier.Simple,
            "advanced" => Tier.Advanced,
            _ => null,
        };

    private Tier? ReadTier() => ParseTier(catalog.ValueOf(new SettingId("core", TierKey)));

    private List<string> OrderedDefaults()
    {
        var order = new List<string>();
        foreach (string id in store.Current.SectionOrder)
        {
            if (SectionIds.DefaultOrder.Contains(id))
            {
                order.Add(id);
            }
        }

        order.AddRange(SectionIds.DefaultOrder.Where(id => !order.Contains(id)));
        return order;
    }

    private SectionContext Context() => new(selectedSource, radioInstances, selectedRadio);

    private void OnResynced()
    {
        if (disposed)
        {
            return;
        }

        IReadOnlySet<string> now = sync.RadioInstances;
        if (radioInstances.SetEquals(now))
        {
            return;
        }

        // Which owners are radios decides their section: map every owner again.
        radioInstances = new HashSet<string>(now, StringComparer.Ordinal);
        foreach (string owner in catalog.Owners)
        {
            RebuildOwner(owner);
        }

        RecomputeShown();
    }

    private void OnCatalogChanged(SettingsCatalogChange change)
    {
        if (disposed)
        {
            return;
        }

        switch (change.Kind)
        {
            case SettingsChangeKind.Values:
                foreach (string key in change.Keys)
                {
                    var id = new SettingId(change.Owner, key);
                    if (FollowsEngineTier && change.Owner == "core" && key == TierKey && ReadTier() is { } t)
                    {
                        Tier = t;
                    }

                    if (rows.TryGetValue(id, out Row? r))
                    {
                        r.Vm.OnEngineValue(catalog.ValueOf(id));
                    }
                }

                break;
            case SettingsChangeKind.Telemetry:
                foreach (string key in change.Keys)
                {
                    var id = new SettingId(change.Owner, key);
                    if (rows.TryGetValue(id, out Row? r))
                    {
                        r.Vm.OnTelemetry(catalog.TelemetryOf(id));
                    }
                }

                break;
            case SettingsChangeKind.Visibility:
                var touched = new List<Row>();
                foreach (string key in change.Keys)
                {
                    var id = new SettingId(change.Owner, key);
                    if (rows.TryGetValue(id, out Row? r) && catalog.TryGet(id, out SettingDescriptor d))
                    {
                        r.Vm.UpdateDescriptor(d);
                        touched.Add(r);
                    }
                }

                RecomputeShown(touched);
                break;
            case SettingsChangeKind.OwnerReplaced:
                if (FollowsEngineTier && change.Owner == "core" && ReadTier() is { } tierNow)
                {
                    Tier = tierNow;
                }

                RebuildOwner(change.Owner);
                RecomputeShown();
                break;
            case SettingsChangeKind.OwnerRemoved:
                foreach (SettingId id in rows.Keys.Where(k => k.Owner == change.Owner).ToArray())
                {
                    RemoveRow(id);
                }

                RecomputeShown();
                break;
        }
    }

    /// <summary>Brings one owner's rows in line with the catalog, keeping the rows that stay in the same place.</summary>
    private void RebuildOwner(string owner)
    {
        IReadOnlyList<SettingDescriptor> list = catalog.SettingsOf(owner);
        SectionContext ctx = Context();
        bool hasRefresh = list.Any(d => d.Id.Key == "refresh" && d.Type == SettingType.Action);
        var placed = new List<(SettingDescriptor D, string Section, string Group)>();
        foreach (SettingDescriptor d in list)
        {
            if (SectionMapper.Map(d, ctx) is { } sectionId)
            {
                placed.Add((d, sectionId, GroupTitle(sectionId, d.Group)));
            }
        }

        // Rows that left the panel or moved go first, so the insertions below see only rows that stay.
        var keep = new Dictionary<SettingId, (string Section, string Group)>();
        foreach ((SettingDescriptor d, string sectionId, string title) in placed)
        {
            keep[d.Id] = (sectionId, title);
        }

        foreach (SettingId id in rows.Keys.Where(k => k.Owner == owner).ToArray())
        {
            Row r = rows[id];
            if (!keep.TryGetValue(id, out (string Section, string Group) to) || to.Section != r.Section.Id || to.Group != r.Group.Title)
            {
                RemoveRow(id);
            }
        }

        foreach ((SettingDescriptor d, string sectionId, string title) in placed)
        {
            if (rows.TryGetValue(d.Id, out Row? existing))
            {
                existing.Vm.UpdateDescriptor(d);
                existing.Vm.OwnerHasRefresh = hasRefresh;
                JsonElement value = catalog.ValueOf(d.Id);
                if (!SameJson(existing.Vm.EngineValue, value))
                {
                    existing.Vm.OnEngineValue(value); // an unchanged value is no echo: it must not end an edit early
                }

                existing.Vm.OnTelemetry(catalog.TelemetryOf(d.Id));
                continue;
            }

            AddRow(d, sectionId, title, hasRefresh);
        }
    }

    private void AddRow(SettingDescriptor d, string sectionId, string groupTitle, bool hasRefresh)
    {
        d = Scanning.ScannerStartGuard.Offered(d); // never a decoder's receiver in the Scanner's list
        ISettingBackend backend = d.Id.Owner.StartsWith(AppOwnerPrefix, StringComparison.Ordinal) ? appBackend : engineBackend;
        var vm = new SettingViewModel(d, catalog.ValueOf(d.Id), backend, picker, ui, time)
        {
            OwnerHasRefresh = hasRefresh,
            IsPinned = store.IsPinned(d.Id) && TierFilter.CanPin(d), // a stored pin of a setting that can't be pinned (allowLan) is ignored
        };
        vm.OnTelemetry(catalog.TelemetryOf(d.Id));
        vm.PinToggled += OnPinToggled;

        // Rows and groups go where a cold start would put them: catalog owner order, then schema order.
        string[] owners = [.. catalog.Owners];
        (int, int) key = OrderKey(owners, d.Id);
        SectionViewModel section = sections.TryGetValue(sectionId, out SectionViewModel? s) ? s : AddSection(sectionId);
        SettingGroupViewModel? group = section.Groups.FirstOrDefault(g => g.Title == groupTitle);
        if (group is null)
        {
            group = new SettingGroupViewModel(groupTitle);
            int gAt = section.Groups.Count;
            for (int i = 0; i < section.Groups.Count; i++)
            {
                if (FirstKey(owners, section.Groups[i]).CompareTo(key) > 0)
                {
                    gAt = i;
                    break;
                }
            }

            section.Groups.Insert(gAt, group);
        }

        int at = group.Settings.Count;
        for (int i = 0; i < group.Settings.Count; i++)
        {
            if (OrderKey(owners, group.Settings[i].Id).CompareTo(key) > 0)
            {
                at = i;
                break;
            }
        }

        group.Settings.Insert(at, vm);
        rows[d.Id] = new Row(vm, section, group);
    }

    /// <summary>A row's cold-start position: its owner's place in the catalog, then its place in the owner's schema.</summary>
    private (int Owner, int Index) OrderKey(string[] owners, SettingId id)
    {
        IReadOnlyList<SettingDescriptor> list = catalog.SettingsOf(id.Owner);
        int index = list.Count;
        for (int i = 0; i < list.Count; i++)
        {
            if (list[i].Id.Key == id.Key)
            {
                index = i;
                break;
            }
        }

        int owner = Array.IndexOf(owners, id.Owner);
        return (owner < 0 ? int.MaxValue : owner, index);
    }

    private static bool SameJson(JsonElement a, JsonElement b) =>
        a.ValueKind == b.ValueKind && (a.ValueKind == JsonValueKind.Undefined || JsonElement.DeepEquals(a, b));

    /// <summary>A group's cold-start position: that of its earliest row.</summary>
    private (int Owner, int Index) FirstKey(string[] owners, SettingGroupViewModel g)
    {
        (int, int) min = (int.MaxValue, int.MaxValue);
        foreach (SettingViewModel r in g.Settings)
        {
            (int, int) k = OrderKey(owners, r.Id);
            if (k.CompareTo(min) < 0)
            {
                min = k;
            }
        }

        return min;
    }

    private void RemoveRow(SettingId id)
    {
        if (!rows.Remove(id, out Row? r))
        {
            return;
        }

        r.Vm.PinToggled -= OnPinToggled;
        r.Vm.Dispose();
        r.Group.Settings.Remove(r.Vm);
        if (r.Group.Settings.Count == 0)
        {
            r.Section.Groups.Remove(r.Group);
        }

        if (r.Section.Groups.Count == 0 && r.Section.Id.StartsWith(SectionIds.OwnerPrefix, StringComparison.Ordinal))
        {
            sections.Remove(r.Section.Id);
            r.Section.PropertyChanged -= OnSectionPropertyChanged;
            Sections.Remove(r.Section);
        }
    }

    private SectionViewModel AddSection(string id)
    {
        var section = new SectionViewModel(id, SectionMapper.TitleOf(id), SectionViewModel.GlyphOf(id))
        {
            IsExpanded = store.Current.SectionExpanded.TryGetValue(id, out bool expanded) ? expanded : id is not (SectionIds.Decoders or SectionIds.Signals), // Decoders (4a P8) and Signals (off until asked for) start collapsed
            IsShown = SectionIds.AlwaysShown(id),
        };
        section.PropertyChanged += OnSectionPropertyChanged;
        sections[id] = section;

        // Saved order first; a section the saved order does not know goes last.
        int rank = Rank(id);
        int at = Sections.Count;
        if (rank != int.MaxValue)
        {
            for (int i = 0; i < Sections.Count; i++)
            {
                if (Rank(Sections[i].Id) > rank)
                {
                    at = i;
                    break;
                }
            }
        }

        Sections.Insert(at, section);
        return section;
    }

    private int Rank(string id)
    {
        int i = store.Current.SectionOrder.IndexOf(id);
        return i < 0 ? int.MaxValue : i;
    }

    private static string GroupTitle(string sectionId, string group) =>
        string.Equals(group, SectionMapper.TitleOf(sectionId), StringComparison.Ordinal) ? "" : group;

    private void OnSectionPropertyChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (sender is SectionViewModel s && e.PropertyName == nameof(SectionViewModel.IsExpanded))
        {
            bool expanded = s.IsExpanded;
            if (!store.Current.SectionExpanded.TryGetValue(s.Id, out bool saved) || saved != expanded)
            {
                store.Update(a => a.SectionExpanded[s.Id] = expanded);
            }
        }
    }

    private void OnPinToggled(SettingViewModel vm, bool pin)
    {
        if (pin && !TierFilter.CanPin(vm.Descriptor))
        {
            return;
        }

        store.SetPinned(vm.Id, pin);
        vm.IsPinned = pin;
        if (rows.TryGetValue(vm.Id, out Row? r))
        {
            RecomputeShown([r]);
        }
    }

    private void RecomputeShown() => RecomputeShown(rows.Values, all: true);

    /// <summary>Recomputes the given rows, then their groups and sections.</summary>
    private void RecomputeShown(IEnumerable<Row> changed, bool all = false)
    {
        var groups = new HashSet<SettingGroupViewModel>();
        var touched = new HashSet<SectionViewModel>();
        foreach (Row r in changed)
        {
            r.Vm.IsShown = TierFilter.IsShown(r.Vm.Descriptor, tier, r.Vm.IsPinned);
            groups.Add(r.Group);
            touched.Add(r.Section);
        }

        foreach (SettingGroupViewModel g in groups)
        {
            g.IsShown = g.Settings.Any(v => v.IsShown);
        }

        // A full pass also covers sections that lost their last row.
        IEnumerable<SectionViewModel> sectionsToCheck = all ? sections.Values : touched;
        foreach (SectionViewModel s in sectionsToCheck)
        {
            s.IsShown = SectionIds.AlwaysShown(s.Id) || s.Groups.Any(g => g.IsShown);
        }
    }

    private sealed record Row(SettingViewModel Vm, SectionViewModel Section, SettingGroupViewModel Group);
}
