// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Runtime.CompilerServices;
using System.Text;
using System.Text.Json;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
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
/// log line. Nothing here throws. UI thread only, except the file reading of <see cref="ReloadAsync"/>, which runs on the
/// thread pool and hands the result back through the UI dispatcher.
/// </summary>
public sealed class BandPlanCatalog
{
    /// <summary>The most bands kept per plan.</summary>
    public const int MaxBands = 2048;

    private const int MaxFilesPerDir = 128;
    private const int MaxListed = 4096;
    private const long MaxTotalBytes = 32L << 20;
    private const int MaxNameLength = 100;
    private const int MaxTypeLength = 64;
    private const int MaxHintLength = 512;
    private const int RendererMaxBytes = (1 << 20) - 1024;
    private const string NoneName = "None";

    private static readonly JsonDocumentOptions ParseOptions = new() { MaxDepth = 64, AllowTrailingCommas = true, CommentHandling = JsonCommentHandling.Skip };

    private readonly string shippedDir;
    private readonly string importedDir;
    private readonly Action<string> log;
    private readonly IUiDispatcher? ui;
    private Snapshot current = new([], new Dictionary<string, Entry>(StringComparer.OrdinalIgnoreCase), []);
    private int loadsStarted;
    private int applied; // UI thread only

    /// <summary>Reads both folders now, on the calling thread.</summary>
    public BandPlanCatalog(string shippedDir, string importedDir, Action<string> log)
    {
        this.shippedDir = shippedDir ?? throw new ArgumentNullException(nameof(shippedDir));
        this.importedDir = importedDir ?? throw new ArgumentNullException(nameof(importedDir));
        this.log = log ?? throw new ArgumentNullException(nameof(log));
        Reload(raise: false);
    }

    /// <summary>
    /// Starts empty and reads nothing: call <see cref="ReloadAsync"/>, which reads the folders off the UI thread.
    /// <paramref name="log"/> may then be called on a thread-pool thread, so it must be thread-safe.
    /// </summary>
    public BandPlanCatalog(string shippedDir, string importedDir, Action<string> log, IUiDispatcher ui)
    {
        this.shippedDir = shippedDir ?? throw new ArgumentNullException(nameof(shippedDir));
        this.importedDir = importedDir ?? throw new ArgumentNullException(nameof(importedDir));
        this.log = log ?? throw new ArgumentNullException(nameof(log));
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
    }

    /// <summary>The plan list changed (after <see cref="Reload"/>). The app pushes the names to the display settings and the active plan to the renderer.</summary>
    public event Action? Changed;

    /// <summary>The names of the plans read from the shipped folder, sorted (the import keeps them apart from its own).</summary>
    public IReadOnlyList<string> ShippedNames => current.ShippedNames;

    /// <summary>
    /// How long <see cref="ReloadAsync"/> waits for its posted swap before completing anyway (a dispatcher that accepted the
    /// post and then shut down would otherwise leave the task, and an awaiting import, pending forever).
    /// </summary>
    internal TimeSpan PostTimeoutForTests { get; set; } = TimeSpan.FromSeconds(30);

    /// <summary>The plan names, sorted.</summary>
    public IReadOnlyList<string> Names => current.Names;

    public BandPlan? Get(string name) => current.Plans.TryGetValue(name ?? "", out Entry? e) ? e.Plan : null;

    /// <summary>
    /// The plan as <c>IWaterfall.SetBandPlan</c> takes it: rebuilt from the bands that were accepted, so the renderer's
    /// stricter parser (1 MiB, depth 16, the whole plan refused on one bad band) never sees what this catalog dropped.
    /// </summary>
    public string? RawJson(string name) => current.Plans.TryGetValue(name ?? "", out Entry? e) ? e.Json : null;

    /// <summary>Reads both folders again (after an import) and raises <see cref="Changed"/>.</summary>
    public void Reload() => Reload(raise: true);

    /// <summary>
    /// Reads both folders again. With a dispatcher (the app) the files are read on the thread pool (up to 32 MiB and 4096
    /// file stats), then the new plans replace the old ones and <see cref="Changed"/> is raised on the UI thread, where the
    /// task completes. Without one it is <see cref="Reload()"/>. When reloads overlap, the one started last wins. If the
    /// dispatcher has shut down the task completes and nothing changes. Never faults.
    /// </summary>
    public Task ReloadAsync()
    {
        if (ui is null)
        {
            Reload();
            return Task.CompletedTask;
        }

        int seq = Interlocked.Increment(ref loadsStarted);
        var done = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        _ = Task.Run(() =>
        {
            Snapshot loaded;
            try
            {
                loaded = Load();
            }
#pragma warning disable CA1031 // Load catches per file; anything else leaves the plans as they are.
            catch (Exception e)
#pragma warning restore CA1031
            {
                log($"bandplans: reading the band-plan folders failed: {e.GetType().Name}: {Clip(e.Message, 200)}");
                done.TrySetResult();
                return;
            }

            bool posted;
            try
            {
                posted = ui.Post(() =>
                {
                    try
                    {
                        if (seq > applied)
                        {
                            applied = seq;
                            current = loaded;
                            Changed?.Invoke();
                        }
                    }
#pragma warning disable CA1031 // A subscriber's failure must not escape onto the dispatcher; it is logged.
                    catch (Exception e)
#pragma warning restore CA1031
                    {
                        log($"bandplans: a Changed handler failed: {e.GetType().Name}: {Clip(e.Message, 200)}");
                    }
                    finally
                    {
                        done.TrySetResult();
                    }
                });
            }
#pragma warning disable CA1031 // A dispatcher that has gone away: nothing to update.
            catch (Exception)
#pragma warning restore CA1031
            {
                posted = false;
            }

            if (!posted)
            {
                done.TrySetResult();
                return;
            }

            // The post was accepted; if the dispatcher shuts down before running it, give up after a while.
            _ = Task.Delay(PostTimeoutForTests).ContinueWith(_ => done.TrySetResult(), TaskScheduler.Default);
        });
        return done.Task;
    }

    /// <summary>
    /// The folder's <c>*.json</c> files in load order. Shipped plans load by name (a later file replaces an earlier plan of
    /// the same name). Imported plans load newest first, and the first plan of a name wins: a re-import is saved as
    /// <c>Name (2).json</c> (never over the old file), so the newest copy is the one used. At most 4096 entries are listed,
    /// and the newest 128 are loaded, so the file and byte limits always drop the oldest copies. Equal times (FAT keeps
    /// 2-second steps) go to the higher <c>(n)</c>, which is the later import.
    /// </summary>
    private static string[] ListJson(string dir, bool newestFirst)
    {
        try
        {
            if (!Directory.Exists(dir))
            {
                return [];
            }

            IEnumerable<string> found = Directory.EnumerateFiles(dir, "*.json");
            if (!newestFirst)
            {
                return found.Take(MaxFilesPerDir * 4).Order(StringComparer.OrdinalIgnoreCase).Take(MaxFilesPerDir).ToArray();
            }

            return found.Take(MaxListed).Select(f => (Path: f, Time: File.GetLastWriteTimeUtc(f), Copy: CopyNumber(f)))
                .OrderByDescending(f => f.Time).ThenByDescending(f => f.Copy).ThenByDescending(f => f.Path, StringComparer.OrdinalIgnoreCase)
                .Take(MaxFilesPerDir).Select(f => f.Path).ToArray();
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException)
        {
            return [];
        }
    }

    /// <summary>The <c>n</c> of <c>Name (n).json</c>; 1 for <c>Name.json</c>.</summary>
    private static int CopyNumber(string path)
    {
        string stem = Path.GetFileNameWithoutExtension(path);
        if (!stem.EndsWith(')'))
        {
            return 1;
        }

        int open = stem.LastIndexOf(" (", StringComparison.Ordinal);
        return open >= 0 && int.TryParse(stem.AsSpan(open + 2, stem.Length - open - 3), NumberStyles.None, CultureInfo.InvariantCulture, out int n) ? n : 1;
    }

    /// <summary>The string value, or null when it is not valid text (a JSON string with a lone surrogate escape throws).</summary>
    private static string? Str(JsonElement e)
    {
        try
        {
            return e.GetString();
        }
        catch (InvalidOperationException)
        {
            return null;
        }
    }

    private static string Clip(string s, int max) => FuzzyMatcher.Sanitize(FuzzyMatcher.Cut(s, max));

    private static bool TryNumber(JsonElement o, string key, out double v)
    {
        v = 0;
        return o.TryGetProperty(key, out JsonElement e) && e.ValueKind == JsonValueKind.Number && e.TryGetDouble(out v) && double.IsFinite(v);
    }

    private static string? Serialize(string name, List<Band> list, List<string> hints, bool withHints)
    {
        var buffer = new System.Buffers.ArrayBufferWriter<byte>(4096);
        using (var w = new Utf8JsonWriter(buffer))
        {
            w.WriteStartObject();
            w.WriteString("name", name);
            w.WriteStartArray("bands");
            for (int i = 0; i < list.Count; i++)
            {
                Band b = list[i];
                w.WriteStartObject();
                w.WriteString("name", b.Name);
                if (b.Type.Length > 0)
                {
                    w.WriteString("type", b.Type);
                }

                w.WriteNumber("start", b.StartHz);
                w.WriteNumber("end", b.EndHz);
                if (withHints && hints[i].Length > 0)
                {
                    w.WriteString("hint", hints[i]);
                }

                w.WriteEndObject();
            }

            w.WriteEndArray();
            w.WriteEndObject();
        }

        return buffer.WrittenCount <= RendererMaxBytes ? Encoding.UTF8.GetString(buffer.WrittenSpan) : null;
    }

    private void Reload(bool raise)
    {
        applied = Interlocked.Increment(ref loadsStarted); // a slower ReloadAsync started earlier must not overwrite this
        current = Load();
        if (raise)
        {
            Changed?.Invoke();
        }
    }

    /// <summary>Reads both folders into a new snapshot. Touches no state, so it may run on any thread.</summary>
    private Snapshot Load()
    {
        var plans = new Dictionary<string, Entry>(StringComparer.OrdinalIgnoreCase);
        long total = 0;
        bool exhausted = false;
        var importedNames = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var shipped = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach ((string dir, bool imported) in new[] { (shippedDir, false), (importedDir, true) })
        {
            foreach (string path in ListJson(dir, newestFirst: imported))
            {
                Entry? e = LoadFile(path, ref total, ref exhausted);
                if (exhausted)
                {
                    break;
                }

                if (e is not null)
                {
                    if (imported && !importedNames.Add(e.Plan.Name))
                    {
                        log($"bandplans: {Path.GetFileName(path)} is an older copy of {e.Plan.Name}; the newer one is used");
                        continue;
                    }

                    if (plans.ContainsKey(e.Plan.Name))
                    {
                        log($"bandplans: {Path.GetFileName(path)} replaces an earlier plan named {e.Plan.Name}");
                    }

                    plans[e.Plan.Name] = e;
                    if (!imported)
                    {
                        shipped.Add(e.Plan.Name);
                    }
                }
            }

            if (exhausted)
            {
                break;
            }
        }

        string[] names = [.. plans.Keys.Order(StringComparer.OrdinalIgnoreCase)];
        return new Snapshot(names, plans, [.. shipped.Order(StringComparer.OrdinalIgnoreCase)]);
    }

#pragma warning disable CA1031 // A band-plan file is untrusted: whatever is wrong with it, skip the file.
    private Entry? LoadFile(string path, ref long total, ref bool exhausted)
    {
        string file = Path.GetFileName(path);
        try
        {
            if ((File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0)
            {
                log($"bandplans: skipped {file} (a link)");
                return null;
            }

            long length = new FileInfo(path).Length;
            if (total + length > MaxTotalBytes)
            {
                log($"bandplans: skipped {file} and the rest (too many band-plan files)");
                exhausted = true;
                return null;
            }

            total += length;
            string? raw = AtomicFile.ReadAllTextBounded(path);
            if (raw is null)
            {
                return null;
            }

            return TryNormalize(raw, file, m => log("bandplans: " + m), out BandPlan? plan, out string? json) ? new Entry(plan!, json!) : null;
        }
        catch (Exception e)
        {
            log($"bandplans: skipped {file}: {e.GetType().Name}: {Clip(e.Message, 200)}");
            return null;
        }
    }

    /// <summary>
    /// Checks and normalises one band-plan file's text (the same rules for the shipped, imported and SDR++ plans): the name
    /// (or the file name), at most 2048 usable bands, and JSON the renderer accepts. False (with a line to
    /// <paramref name="log"/>) when nothing usable is left. Never throws.
    /// </summary>
    internal static bool TryNormalize(string raw, string file, Action<string> log, out BandPlan? plan, out string? json)
    {
        ArgumentNullException.ThrowIfNull(raw);
        ArgumentNullException.ThrowIfNull(log);
        plan = null;
        json = null;
        try
        {
            using JsonDocument doc = JsonDocument.Parse(raw, ParseOptions);
            JsonElement root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object || !root.TryGetProperty("bands", out JsonElement bands) || bands.ValueKind != JsonValueKind.Array)
            {
                log($"skipped {file} (not a band plan)");
                return false;
            }

            string name = root.TryGetProperty("name", out JsonElement n) && n.ValueKind == JsonValueKind.String && !string.IsNullOrWhiteSpace(Str(n))
                ? Clip(Str(n)!.Trim(), MaxNameLength)
                : Clip(Path.GetFileNameWithoutExtension(file), MaxNameLength);
            if (name.Equals(NoneName, StringComparison.OrdinalIgnoreCase))
            {
                log($"skipped {file} (a plan can't be called {NoneName})");
                return false;
            }

            var list = new List<Band>();
            var hints = new List<string>();
            int skipped = 0;
            foreach (JsonElement b in bands.EnumerateArray())
            {
                if (list.Count >= MaxBands)
                {
                    log($"{file} has more than {MaxBands} bands; the rest are ignored");
                    break;
                }

                if (!TryBand(b, out Band? band, out string hint))
                {
                    skipped++;
                    continue;
                }

                list.Add(band);
                hints.Add(hint);
            }

            if (skipped > 0)
            {
                log($"{file}: skipped {skipped} unusable band(s)");
            }

            if (list.Count == 0)
            {
                log($"skipped {file} (no usable bands)");
                return false;
            }

            json = Serialize(name, list, hints, withHints: true) ?? Serialize(name, list, hints, withHints: false);
            if (json is null)
            {
                log($"skipped {file} (too large for the display)");
                return false;
            }

            plan = new BandPlan(name, list);
            return true;
        }
        catch (Exception e)
        {
            log($"skipped {file}: {e.GetType().Name}: {Clip(e.Message, 200)}");
            json = null;
            return false;
        }
    }
#pragma warning restore CA1031

    private static bool TryBand(JsonElement b, out Band band, out string hint)
    {
        band = null!;
        hint = "";
        if (b.ValueKind != JsonValueKind.Object || !b.TryGetProperty("name", out JsonElement n) || n.ValueKind != JsonValueKind.String
            || string.IsNullOrWhiteSpace(Str(n)) || !TryNumber(b, "start", out double lo) || !TryNumber(b, "end", out double hi)
            || lo < 0 || hi <= lo || hi > FrequencyText.MaxHz)
        {
            return false;
        }

        string type = b.TryGetProperty("type", out JsonElement t) && t.ValueKind == JsonValueKind.String ? Clip(Str(t) ?? "", MaxTypeLength) : "";
        if (b.TryGetProperty("hint", out JsonElement h) && h.ValueKind == JsonValueKind.String)
        {
            hint = Clip(Str(h) ?? "", MaxHintLength);
        }

        band = new Band(Clip(Str(n)!.Trim(), MaxNameLength), type, lo, hi);
        if (string.IsNullOrWhiteSpace(hint))
        {
            hint = BandHints.For(type, band.Name) ?? ""; // a plan's own hint always wins (3a P4)
        }

        return true;
    }

    private sealed record Entry(BandPlan Plan, string Json);

    private sealed record Snapshot(string[] Names, Dictionary<string, Entry> Plans, string[] ShippedNames);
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

    /// <summary>Actions that change with the state (the decoders' "Turn on the pager decoder"), asked for at every search.</summary>
    public Func<IEnumerable<PaletteAction>>? DynamicActions { get; set; }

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
        var hits = new List<(PaletteItem Item, int Score, double Hz)>();
        PaletteItem? frequency = null;
        if (FrequencyText.TryParse(q, out double hz))
        {
            frequency = new PaletteItem(PaletteItemKind.Frequency, "Tune to " + FrequencyText.Toolbar(hz, UiFormat.Culture), "", "", 0, () => TuneAsync(hz, FrequencyText.Short(hz, UiFormat.Culture)));
        }

        AddModes(fq, hits);
        AddSettings(fq, hits);
        AddActions(fq, hits);
        AddBookmarks(fq, hits);
        AddBands(fq, hits);

        // Score, then kind rank, then title, then frequency, then the order found: a stable, repeatable list.
        int[] order = [.. Enumerable.Range(0, hits.Count)];
        Array.Sort(order, (x, y) =>
        {
            (PaletteItem Item, int Score, double Hz) a = hits[x], b = hits[y];
            int c = b.Score.CompareTo(a.Score);
            if (c == 0)
            {
                c = a.Item.KindRank.CompareTo(b.Item.KindRank);
            }

            if (c == 0)
            {
                c = StringComparer.OrdinalIgnoreCase.Compare(a.Item.Title, b.Item.Title);
            }

            if (c == 0)
            {
                c = a.Hz.CompareTo(b.Hz);
            }

            return c != 0 ? c : x.CompareTo(y);
        });
        var result = new List<PaletteItem>(Math.Min(max, hits.Count + 1));
        if (frequency is not null)
        {
            result.Add(frequency);
        }

        foreach (int index in order)
        {
            if (result.Count >= max)
            {
                break;
            }

            result.Add(hits[index].Item);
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
            if (Refreshed(r) is { } live)
            {
                yield return live;
            }
        }

        foreach (PaletteAction a in actions)
        {
            if (!recent.Any(r => r.Kind == PaletteItemKind.Action && r.Title == a.Title))
            {
                yield return ActionItem(a);
            }
        }
    }

    /// <summary>A recent item as it is now: a setting or option whose row is gone, hidden or read-only is dropped (null), and its subtitle is rebuilt from the live row.</summary>
    private PaletteItem? Refreshed(PaletteItem r)
    {
        if (r.Kind is not (PaletteItemKind.Setting or PaletteItemKind.Option) || r.Setting is not { } id)
        {
            return r;
        }

        foreach (SectionViewModel section in panel.Sections)
        {
            foreach (SettingGroupViewModel group in section.Groups)
            {
                foreach (SettingViewModel row in group.Settings)
                {
                    if (row.Id != id)
                    {
                        continue;
                    }

                    if (!row.Descriptor.Visible || row.Descriptor.ReadOnly || Connections.LanGuard.IsLanSwitch(row.Descriptor))
                    {
                        return null;
                    }

                    return r with { Subtitle = r.Kind == PaletteItemKind.Setting ? SettingSubtitle(row, section.Title, group.Title) : Join(section.Title, group.Title) };
                }
            }
        }

        return null;
    }
    private static PaletteItem ActionItem(PaletteAction a) =>
        new(PaletteItemKind.Action, a.Title, "", a.Title + " " + a.Keywords, 4, a.Execute);

    private async Task TuneAsync(double hz, string what)
    {
        EngineResult r = await main.TuneAsync(hz).ConfigureAwait(true);
        if (!r.Ok)
        {
            main.Status.PostMessage(ShellText.Fill(HelpKeys.MsgCantTuneTo, ("what", what), ("reason", main.TuneFailureText(r))), StatusPriority.Warning, TimeSpan.FromSeconds(8));
        }
    }

    private void AddModes(FuzzyQuery q, List<(PaletteItem, int, double)> hits)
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
                hits.Add((new PaletteItem(PaletteItemKind.Mode, title, o.Help, search, 1, () => SetOption(id, value), id), s, 0));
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

    private void AddSettings(FuzzyQuery q, List<(PaletteItem, int, double)> hits)
    {
        foreach (SectionViewModel section in panel.Sections)
        {
            foreach (SettingGroupViewModel group in section.Groups)
            {
                foreach (SettingViewModel row in group.Settings)
                {
                    SettingDescriptor d = row.Descriptor;
                    if (!d.Visible || d.ReadOnly || Connections.LanGuard.IsLanSwitch(d)) // "Allow other computers" is never offered here (ruling I2)
                    {
                        continue;
                    }

                    // An action setting that a palette action of the same name does (app.help "Show the tips again") is
                    // listed once, as the action: choosing it does the thing instead of only showing its row.
                    if (d.Type == SettingType.Action && actions.Any(a => string.Equals(a.Title, row.Label, StringComparison.Ordinal)))
                    {
                        continue;
                    }

                    SearchEntry entry = SearchOf(row, section.Title, group.Title);
                    SettingId id = d.Id;
                    if (ScoreOf(q, row.Label, entry.Text) is int s)
                    {
                        hits.Add((new PaletteItem(PaletteItemKind.Setting, row.Label, SettingSubtitle(row, section.Title, group.Title), entry.Text, 2,
                            () => RevealAsync(id), id), s, 0));
                    }

                    if (d.Tier == Tier.Simple && d.Type == SettingType.Enum && row.Kind is ControlKind.Choice or ControlKind.Segmented)
                    {
                        AddOptions(q, hits, row, section.Title, group.Title);
                    }
                }
            }
        }
    }

    private void AddOptions(FuzzyQuery q, List<(PaletteItem, int, double)> hits, SettingViewModel row, string section, string group)
    {
        SettingId id = row.Id;
        foreach (OptionViewModel o in row.Options)
        {
            string title = row.Label + ": " + o.Label;
            string search = title + " " + o.Value + " " + o.Help;
            if (ScoreOf(q, title, search) is int s)
            {
                string value = o.Value;
                hits.Add((new PaletteItem(PaletteItemKind.Option, title, Join(section, group), search, 3, () => SetOption(id, value), id), s, 0));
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

    private void AddActions(FuzzyQuery q, List<(PaletteItem, int, double)> hits)
    {
        foreach (PaletteAction a in actions.Concat(DynamicActions?.Invoke() ?? []).Concat(main.Signals.PaletteActions()))
        {
            string search = a.Title + " " + a.Keywords;
            if (ScoreOf(q, a.Title, search) is int s)
            {
                hits.Add((ActionItem(a), s, 0));
            }
        }

        foreach (PaletteAction a in BookmarkActions())
        {
            if (ScoreOf(q, a.Title, a.Title + " " + a.Keywords) is int s)
            {
                hits.Add((ActionItem(a), s, 0));
            }
        }
    }

    /// <summary>The bookmark list commands (Task 7): import, export, starter lists, and show or hide each list.</summary>
    private IEnumerable<PaletteAction> BookmarkActions()
    {
        BookmarksViewModel b = main.Bookmarks;
        Help.HelpPack h = b.Help;
        yield return new(h.Text(Help.HelpKeys.BookmarksPaletteImport), "bookmarks list import open csv sdr++ frequency manager stations channels",
            () => Run(b.RequestImport));
        yield return new(h.Text(Help.HelpKeys.BookmarksPaletteExport), "bookmarks list export save csv sdr++ backup share",
            () => Run(b.RequestExport));
        yield return new(h.Text(Help.HelpKeys.BookmarksPaletteStarter), "bookmarks starter list channels marine cb walkie ready-made",
            () => Run(b.RequestStarterLists));
        yield return new(h.Text(Help.HelpKeys.BookmarksPaletteFindStations), "find fm stations scan search radio names rds list sweep",
            () => Run(b.RequestFindStations));
        foreach (BookmarkListItem l in b.Lists)
        {
            string name = l.Name;
            string title = h.Text(l.Shown ? Help.HelpKeys.BookmarksPaletteHideList : Help.HelpKeys.BookmarksPaletteShowList)
                .Replace("{list}", name, StringComparison.Ordinal);
            yield return new(title, "bookmarks list waterfall labels chips show hide " + name, () => Run(() => b.ToggleShownCommand.Execute(name)));
        }

        static Task Run(Action a)
        {
            a();
            return Task.CompletedTask;
        }
    }

    private void AddBookmarks(FuzzyQuery q, List<(PaletteItem, int, double)> hits)
    {
        foreach (Bookmark b in main.Bookmarks.All) // every list, as the side panel shows them
        {
            string title = "Tune to " + b.Name;
            string search = title + " " + b.List + " " + (b.Mode ?? "");
            if (ScoreOf(q, title, search) is int s)
            {
                Bookmark bm = b;
                hits.Add((new PaletteItem(PaletteItemKind.Bookmark, title, FrequencyText.Short(b.FrequencyHz, UiFormat.Culture), search, 5,
                    () => main.Bookmarks.TuneCommand.ExecuteAsync(bm)), s, 0));
            }
        }
    }

    private void AddBands(FuzzyQuery q, List<(PaletteItem, int, double)> hits)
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
                Join(b.Type, FrequencyText.Short(b.StartHz, UiFormat.Culture) + "–" + FrequencyText.Short(b.EndHz, UiFormat.Culture)),
                b.Name + " " + b.Type + " " + BandSynonyms(b.Type)))];
        }

        foreach (BandInfo info in cachedBands)
        {
            if (ScoreOf(q, info.Band.Name, info.Search) is int s)
            {
                double centre = (info.Band.StartHz + info.Band.EndHz) / 2;
                string label = info.Band.Name;
                hits.Add((new PaletteItem(PaletteItemKind.Band, info.Band.Name, info.Subtitle, info.Search, 6, () => TuneAsync(centre, label)), s, info.Band.StartHz));
            }
        }
    }

    private sealed record SearchEntry(string Section, string Group, string Text);

    private sealed record BandInfo(Band Band, string Subtitle, string Search);
}
