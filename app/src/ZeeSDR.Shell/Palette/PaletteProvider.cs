// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Runtime.CompilerServices;
using System.Text;
using System.Text.Json;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Text;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.Palette;

/// <summary>One band of a band plan. Frequencies are in Hz.</summary>
public sealed record Band(string Name, string Type, double StartHz, double EndHz);

/// <summary>A named list of bands (SDR++ band-plan format).</summary>
public sealed record BandPlan(string Name, IReadOnlyList<Band> Bands);

/// <summary>
/// The band plans: the shipped ones (<c>bandplans\*.json</c> next to the app) and the imported ones. The files are untrusted:
/// each is at most 4 MiB, parsed with a depth limit of 64, capped at 2048 bands, and a bad file or entry is skipped with a
/// log line. Nothing here throws. UI thread only.
/// </summary>
public sealed class BandPlanCatalog
{
    /// <summary>The most bands kept per plan.</summary>
    public const int MaxBands = 2048;

    private const int MaxFilesPerDir = 128;
    private const long MaxTotalBytes = 32L << 20;
    private const int MaxNameLength = 100;
    private const int MaxTypeLength = 64;

    private static readonly JsonDocumentOptions ParseOptions = new() { MaxDepth = 64, AllowTrailingCommas = true, CommentHandling = JsonCommentHandling.Skip };

    private readonly string shippedDir;
    private readonly string importedDir;
    private readonly Action<string> log;
    private Snapshot current = new([], new Dictionary<string, Entry>(StringComparer.OrdinalIgnoreCase));

    public BandPlanCatalog(string shippedDir, string importedDir, Action<string> log)
    {
        this.shippedDir = shippedDir ?? throw new ArgumentNullException(nameof(shippedDir));
        this.importedDir = importedDir ?? throw new ArgumentNullException(nameof(importedDir));
        this.log = log ?? throw new ArgumentNullException(nameof(log));
        Reload(raise: false);
    }

    /// <summary>The plan list changed (after <see cref="Reload"/>). The app pushes the names to the display settings and the active plan to the renderer.</summary>
    public event Action? Changed;

    /// <summary>The plan names, sorted.</summary>
    public IReadOnlyList<string> Names => current.Names;

    public BandPlan? Get(string name) => current.Plans.TryGetValue(name ?? "", out Entry? e) ? e.Plan : null;

    /// <summary>The file text of a plan, as <c>IWaterfall.SetBandPlan</c> takes it.</summary>
    public string? RawJson(string name) => current.Plans.TryGetValue(name ?? "", out Entry? e) ? e.Raw : null;

    /// <summary>Reads both folders again (after an import) and raises <see cref="Changed"/>.</summary>
    public void Reload() => Reload(raise: true);

    private static string[] ListJson(string dir)
    {
        try
        {
            return Directory.Exists(dir)
                ? Directory.EnumerateFiles(dir, "*.json").Order(StringComparer.OrdinalIgnoreCase).Take(MaxFilesPerDir).ToArray()
                : [];
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException)
        {
            return [];
        }
    }

    private static string Clip(string s, int max) => s.Length > max ? s[..max] : s;

    private static bool TryNumber(JsonElement o, string key, out double v)
    {
        v = 0;
        return o.TryGetProperty(key, out JsonElement e) && e.ValueKind == JsonValueKind.Number && e.TryGetDouble(out v) && double.IsFinite(v);
    }

    private void Reload(bool raise)
    {
        var plans = new Dictionary<string, Entry>(StringComparer.OrdinalIgnoreCase);
        long total = 0;
        foreach (string dir in new[] { shippedDir, importedDir })
        {
            foreach (string path in ListJson(dir))
            {
                Entry? e = LoadFile(path, ref total);
                if (e is not null)
                {
                    if (plans.ContainsKey(e.Plan.Name))
                    {
                        log($"bandplans: {Path.GetFileName(path)} replaces an earlier plan named {e.Plan.Name}");
                    }

                    plans[e.Plan.Name] = e;
                }
            }
        }

        string[] names = [.. plans.Keys.Order(StringComparer.OrdinalIgnoreCase)];
        current = new Snapshot(names, plans);
        if (raise)
        {
            Changed?.Invoke();
        }
    }

#pragma warning disable CA1031 // A band-plan file is untrusted: whatever is wrong with it, skip the file.
    private Entry? LoadFile(string path, ref long total)
    {
        string file = Path.GetFileName(path);
        try
        {
            if ((File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0)
            {
                log($"bandplans: skipped {file} (a link)");
                return null;
            }

            string? raw = AtomicFile.ReadAllTextBounded(path);
            if (raw is null)
            {
                return null;
            }

            total += raw.Length;
            if (total > MaxTotalBytes)
            {
                log($"bandplans: skipped {file} (too many band-plan files)");
                return null;
            }

            using JsonDocument doc = JsonDocument.Parse(raw, ParseOptions);
            JsonElement root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object || !root.TryGetProperty("bands", out JsonElement bands) || bands.ValueKind != JsonValueKind.Array)
            {
                log($"bandplans: skipped {file} (not a band plan)");
                return null;
            }

            string name = root.TryGetProperty("name", out JsonElement n) && n.ValueKind == JsonValueKind.String && !string.IsNullOrWhiteSpace(n.GetString())
                ? Clip(n.GetString()!.Trim(), MaxNameLength)
                : Clip(Path.GetFileNameWithoutExtension(path), MaxNameLength);
            var list = new List<Band>();
            int skipped = 0;
            foreach (JsonElement b in bands.EnumerateArray())
            {
                if (list.Count >= MaxBands)
                {
                    log($"bandplans: {file} has more than {MaxBands} bands; the rest are ignored");
                    break;
                }

                if (!TryBand(b, out Band? band))
                {
                    skipped++;
                    continue;
                }

                list.Add(band);
            }

            if (skipped > 0)
            {
                log($"bandplans: {file}: skipped {skipped} unusable band(s)");
            }

            return new Entry(new BandPlan(name, list), raw);
        }
        catch (Exception e)
        {
            log($"bandplans: skipped {file}: {e.GetType().Name}: {Clip(e.Message, 200)}");
            return null;
        }
    }
#pragma warning restore CA1031

    private static bool TryBand(JsonElement b, out Band band)
    {
        band = null!;
        if (b.ValueKind != JsonValueKind.Object || !b.TryGetProperty("name", out JsonElement n) || n.ValueKind != JsonValueKind.String
            || string.IsNullOrWhiteSpace(n.GetString()) || !TryNumber(b, "start", out double lo) || !TryNumber(b, "end", out double hi)
            || lo < 0 || hi <= lo || hi > FrequencyText.MaxHz)
        {
            return false;
        }

        string type = b.TryGetProperty("type", out JsonElement t) && t.ValueKind == JsonValueKind.String ? Clip(t.GetString() ?? "", MaxTypeLength) : "";
        band = new Band(Clip(n.GetString()!.Trim(), MaxNameLength), type, lo, hi);
        return true;
    }

    private sealed record Entry(BandPlan Plan, string Raw);

    private sealed record Snapshot(string[] Names, Dictionary<string, Entry> Plans);
}

/// <summary>
/// The command palette's search: one fuzzy search over the frequency typed, the modes, the settings, the options of simple
/// enums, the built-in actions, the bookmarks and the bands of the active plan. Runs synchronously on the UI thread.
/// </summary>
public sealed class PaletteProvider
{
    private const int MaxRecent = 8;
    private const string Sep = " · ";
    private const string NoBandPlan = "None";

    private readonly MainViewModel main;
    private readonly SettingsCatalog catalog;
    private readonly SettingsPanelViewModel panel;
    private readonly BandPlanCatalog bands;
    private readonly IReadOnlyList<PaletteAction> actions;
    private readonly List<PaletteItem> recent = [];
    private readonly ConditionalWeakTable<SettingDescriptor, SearchEntry> searchCache = new();
    private BandPlan? cachedPlan;
    private BandInfo[] cachedBands = [];

    public PaletteProvider(MainViewModel main, SettingsCatalog catalog, SettingsPanelViewModel panel, BandPlanCatalog bands,
        IReadOnlyList<PaletteAction> actions)
    {
        this.main = main ?? throw new ArgumentNullException(nameof(main));
        this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
        this.panel = panel ?? throw new ArgumentNullException(nameof(panel));
        this.bands = bands ?? throw new ArgumentNullException(nameof(bands));
        this.actions = actions ?? throw new ArgumentNullException(nameof(actions));
    }

    /// <summary>Where an action that throws is logged.</summary>
    public Action<string>? Log { get; set; }

    /// <summary>
    /// The best <paramref name="max"/> items for <paramref name="query"/>: by score, then kind rank, then title. A typed
    /// frequency comes first. An empty query gives the recent choices and the actions.
    /// </summary>
    public IReadOnlyList<PaletteItem> Search(string query, int max = 50)
    {
        ArgumentNullException.ThrowIfNull(query);
        max = Math.Clamp(max, 1, 500);
        string q = query.Trim();
        if (q.Length == 0)
        {
            return EmptyQueryItems().Take(max).ToArray();
        }

        FuzzyQuery fq = FuzzyMatcher.Prepare(q);
        var hits = new List<(PaletteItem Item, int Score)>();
        PaletteItem? frequency = null;
        if (FrequencyText.TryParse(q, out double hz))
        {
            frequency = new PaletteItem(PaletteItemKind.Frequency, "Tune to " + FrequencyText.Toolbar(hz), "", "", 0, () => TuneAsync(hz, FrequencyText.Short(hz)));
        }

        AddModes(fq, hits);
        AddSettings(fq, hits);
        AddActions(fq, hits);
        AddBookmarks(fq, hits);
        AddBands(fq, hits);

        hits.Sort(static (a, b) =>
        {
            int c = b.Score.CompareTo(a.Score);
            if (c != 0)
            {
                return c;
            }

            c = a.Item.KindRank.CompareTo(b.Item.KindRank);
            return c != 0 ? c : StringComparer.OrdinalIgnoreCase.Compare(a.Item.Title, b.Item.Title);
        });

        var result = new List<PaletteItem>(Math.Min(max, hits.Count + 1));
        if (frequency is not null)
        {
            result.Add(frequency);
        }

        foreach ((PaletteItem item, _) in hits)
        {
            if (result.Count >= max)
            {
                break;
            }

            result.Add(item);
        }

        return result;
    }

    /// <summary>Remembers a chosen item for the empty-query list (the newest first, 8 kept, one per kind and title).</summary>
    public void Remember(PaletteItem item)
    {
        ArgumentNullException.ThrowIfNull(item);
        recent.RemoveAll(r => r.Kind == item.Kind && r.Title == item.Title);
        recent.Insert(0, item);
        if (recent.Count > MaxRecent)
        {
            recent.RemoveRange(MaxRecent, recent.Count - MaxRecent);
        }
    }

    private static int? ScoreOf(FuzzyQuery q, string title, string searchText) =>
        FuzzyMatcher.Score(q, title) ?? FuzzyMatcher.Score(q, searchText, wholeQueryBonuses: false, wordPrefix: true);

    private static string BandSynonyms(string type)
    {
        string t = type.ToLowerInvariant();
        if (t is "aviation" or "aircraft")
        {
            return "airband aircraft aviation planes";
        }

        if (t == "marine")
        {
            return "marine boats ships";
        }

        if (t.StartsWith("amateur", StringComparison.Ordinal))
        {
            return "ham amateur";
        }

        if (t == "broadcast")
        {
            return "broadcast radio stations music";
        }

        if (t.StartsWith("satellite", StringComparison.Ordinal))
        {
            return "satellite weather";
        }

        return t == "pmr" ? "pmr walkie talkie" : "";
    }

    private IEnumerable<PaletteItem> EmptyQueryItems()
    {
        foreach (PaletteItem r in recent)
        {
            yield return r;
        }

        foreach (PaletteAction a in actions)
        {
            if (!recent.Any(r => r.Kind == PaletteItemKind.Action && r.Title == a.Title))
            {
                yield return ActionItem(a);
            }
        }
    }

    private static PaletteItem ActionItem(PaletteAction a) =>
        new(PaletteItemKind.Action, a.Title, "", a.Title + " " + a.Keywords, 4, a.Execute);

    private async Task TuneAsync(double hz, string what)
    {
        EngineResult r = await main.TuneAsync(hz).ConfigureAwait(true);
        if (!r.Ok)
        {
            main.Status.PostMessage($"ZeeSDR couldn't tune to {what}: {main.TuneFailureText(r)}", StatusPriority.Warning, TimeSpan.FromSeconds(8));
        }
    }

    private void AddModes(FuzzyQuery q, List<(PaletteItem, int)> hits)
    {
        SettingViewModel? mode = main.Mode;
        if (mode is null)
        {
            return;
        }

        SettingId id = mode.Id;
        foreach (OptionViewModel o in mode.Options)
        {
            string title = "Mode: " + o.Label;
            string search = title + " " + o.Value + " " + o.Help;
            if (ScoreOf(q, title, search) is int s)
            {
                string value = o.Value;
                hits.Add((new PaletteItem(PaletteItemKind.Mode, title, o.Help, search, 1, () => SetOption(id, value), id), s));
            }
        }
    }

    private Task SetOption(SettingId id, string value)
    {
        SettingViewModel? row = panel.Find(id) ?? (main.Mode?.Id == id ? main.Mode : null);
        OptionViewModel? o = row?.Options.FirstOrDefault(x => x.Value == value);
        if (row is not null && o is not null)
        {
            row.SelectedOption = o;
        }

        return Task.CompletedTask;
    }

    private void AddSettings(FuzzyQuery q, List<(PaletteItem, int)> hits)
    {
        foreach (SectionViewModel section in panel.Sections)
        {
            foreach (SettingGroupViewModel group in section.Groups)
            {
                foreach (SettingViewModel row in group.Settings)
                {
                    SettingDescriptor d = row.Descriptor;
                    if (!d.Visible || d.ReadOnly)
                    {
                        continue;
                    }

                    SearchEntry entry = SearchOf(row, section.Title, group.Title);
                    SettingId id = d.Id;
                    if (ScoreOf(q, row.Label, entry.Text) is int s)
                    {
                        hits.Add((new PaletteItem(PaletteItemKind.Setting, row.Label, SettingSubtitle(row, section.Title, group.Title), entry.Text, 2,
                            () => RevealAsync(id), id), s));
                    }

                    if (d.Tier == Tier.Simple && d.Type == SettingType.Enum && row.Kind is ControlKind.Choice or ControlKind.Segmented)
                    {
                        AddOptions(q, hits, row, section.Title, group.Title, entry.Text);
                    }
                }
            }
        }
    }

    private void AddOptions(FuzzyQuery q, List<(PaletteItem, int)> hits, SettingViewModel row, string section, string group, string settingSearch)
    {
        SettingId id = row.Id;
        foreach (OptionViewModel o in row.Options)
        {
            string title = row.Label + ": " + o.Label;
            if (ScoreOf(q, title, settingSearch) is int s)
            {
                string value = o.Value;
                hits.Add((new PaletteItem(PaletteItemKind.Option, title, Join(section, group), settingSearch, 3, () => SetOption(id, value), id), s));
            }
        }
    }

    private static string Join(params string[] parts) => string.Join(Sep, parts.Where(p => p.Length > 0));

    private static string SettingSubtitle(SettingViewModel row, string section, string group)
    {
        string s = Join(section, group, row.ValueText);
        return row.Descriptor.Tier == Tier.Advanced ? s + Sep + "Advanced" : s;
    }

    private Task RevealAsync(SettingId id)
    {
        SettingViewModel? row = panel.Find(id);
        if (row is null)
        {
            return Task.CompletedTask;
        }

        if (row.Descriptor.Tier == Tier.Advanced && !row.IsShown)
        {
            panel.RevealAdvanced(id);
        }
        else
        {
            panel.Reveal(id);
        }

        return Task.CompletedTask;
    }

    private SearchEntry SearchOf(SettingViewModel row, string section, string group)
    {
        SettingDescriptor d = row.Descriptor;
        if (searchCache.TryGetValue(d, out SearchEntry? cached) && cached.Section == section && cached.Group == group)
        {
            return cached;
        }

        var sb = new StringBuilder();
        sb.Append(d.Label).Append(' ').Append(group).Append(' ').Append(section).Append(' ').Append(d.Help.Short).Append(' ').Append(d.Unit);
        foreach (SettingOption o in d.Options)
        {
            sb.Append(' ').Append(o.Label);
        }

        var made = new SearchEntry(section, group, sb.ToString());
        searchCache.AddOrUpdate(d, made);
        return made;
    }

    private void AddActions(FuzzyQuery q, List<(PaletteItem, int)> hits)
    {
        foreach (PaletteAction a in actions)
        {
            string search = a.Title + " " + a.Keywords;
            if (ScoreOf(q, a.Title, search) is int s)
            {
                hits.Add((ActionItem(a), s));
            }
        }
    }

    private void AddBookmarks(FuzzyQuery q, List<(PaletteItem, int)> hits)
    {
        foreach (Bookmark b in main.Bookmarks.Items)
        {
            string title = "Tune to " + b.Name;
            string search = title + " " + b.List + " " + (b.Mode ?? "");
            if (ScoreOf(q, title, search) is int s)
            {
                Bookmark bm = b;
                hits.Add((new PaletteItem(PaletteItemKind.Bookmark, title, FrequencyText.Short(b.FrequencyHz), search, 5,
                    () => main.Bookmarks.TuneCommand.ExecuteAsync(bm)), s));
            }
        }
    }

    private void AddBands(FuzzyQuery q, List<(PaletteItem, int)> hits)
    {
        JsonElement v = catalog.ValueOf(new SettingId(AppDisplaySchema.Owner, "bandPlan"));
        string? name = v.ValueKind == JsonValueKind.String ? v.GetString() : null;
        BandPlan? plan = name is null || name == NoBandPlan ? null : bands.Get(name);
        if (plan is null)
        {
            return;
        }

        if (!ReferenceEquals(plan, cachedPlan))
        {
            cachedPlan = plan;
            cachedBands = [.. plan.Bands.Select(b => new BandInfo(b,
                Join(b.Type, FrequencyText.Short(b.StartHz) + "–" + FrequencyText.Short(b.EndHz)),
                b.Name + " " + b.Type + " " + BandSynonyms(b.Type)))];
        }

        foreach (BandInfo info in cachedBands)
        {
            if (ScoreOf(q, info.Band.Name, info.Search) is int s)
            {
                double centre = (info.Band.StartHz + info.Band.EndHz) / 2;
                string label = info.Band.Name;
                hits.Add((new PaletteItem(PaletteItemKind.Band, info.Band.Name, info.Subtitle, info.Search, 6, () => TuneAsync(centre, label)), s));
            }
        }
    }

    private sealed record SearchEntry(string Section, string Group, string Text);

    private sealed record BandInfo(Band Band, string Subtitle, string Search);
}
