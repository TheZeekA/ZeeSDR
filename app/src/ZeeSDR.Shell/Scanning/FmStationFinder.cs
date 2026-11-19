// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text.Json;
using System.Threading.Channels;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Presets;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Text;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.Scanning;

/// <summary>A station the finder heard: its frequency, name (RDS, or "100.4 MHz FM"), whether the name came by RDS, and its level.</summary>
public sealed record FoundStation(double Hz, string Name, bool FromRds, double PeakDbfs);

/// <summary>How far the sweep is: the frequency being checked, the share of the band done (0–1), and how many stations so far.</summary>
public sealed record FinderProgress(double Hz, double Fraction, int Found);

/// <summary>How a sweep ended: the stations found (merged, by frequency) and a plain sentence when it couldn't run.</summary>
public sealed record FinderResult(IReadOnlyList<FoundStation> Stations, string? Problem);

/// <summary>
/// "Find FM stations" (P5): sweeps the FM band once with the engine's scanner in range mode and builds a named list.
/// It saves the scanner's settings and the radio's mode and RDS switch, applies WFM with RDS on and the FM preset's band
/// and step for the region (ruling I8: 200 kHz in the Americas), automatic level, and starts the scan. On each hit (the
/// <c>hitSeq</c> doorbell; the hits are read with the <c>hits</c> method, ruling B2) it waits up to
/// <see cref="NameWait"/> for an RDS name that arrives after the hit, records the station and sends <c>skip</c>. It ends
/// after one pass, when the scan stops (for example the source stopped), or on cancel; then it stops the scan, puts
/// back what it saved and tunes back to the frequency the user was on. Stations within <see cref="MergeHz"/> of each
/// other merge, the stronger kept. UI thread only.
/// </summary>
public sealed class FmStationFinder
{
    /// <summary>The finder's list.</summary>
    public const string ListName = "FM stations";

    /// <summary>Its colour (Signal cyan).</summary>
    public const string ListColor = "#22D3EE";

    /// <summary>Stations closer than this are one station (ruling I8: 75 kHz).</summary>
    public const double MergeHz = 75_000;

    private const string Scanner = "Scanner";
    private const string FmPresetId = "fm-broadcast";
    private static readonly string[] SavedScannerKeys = ["target", "startHz", "stopHz", "stepHz", "levelMode", "vfo"];

    private readonly IEngineClient engine;
    private readonly MainViewModel main;
    private readonly PresetCatalog presets;
    private readonly string region;
    private readonly TimeProvider time;
    private readonly HelpPack help;

    public FmStationFinder(IEngineClient engine, MainViewModel main, PresetCatalog presets, string region, TimeProvider time, HelpPack? help = null)
    {
        this.engine = engine ?? throw new ArgumentNullException(nameof(engine));
        this.main = main ?? throw new ArgumentNullException(nameof(main));
        this.presets = presets ?? throw new ArgumentNullException(nameof(presets));
        this.region = region ?? "";
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        this.help = help ?? HelpPack.Embedded;
    }

    /// <summary>How long a hit waits for its station's RDS name (the station-name hold, 6 s).</summary>
    public TimeSpan NameWait { get; init; } = MainViewModel.StationNameHold;

    /// <summary>The band and step the sweep uses for the region (the FM broadcast preset's first range).</summary>
    public (double StartHz, double StopHz, double StepHz) Band()
    {
        Preset? fm = presets.Get(FmPresetId);
        HzRange r = fm?.Ranges.For(region) is { Count: > 0 } ranges ? ranges[0] : new HzRange(87_500_000, 108_000_000);
        double step = fm?.StepHz?.For(region) is int s && s > 0 ? s : 100_000;
        return (r.Low, r.High, step);
    }

    /// <summary>Sweeps the band once (see the class remarks). Never throws for engine refusals: they become <see cref="FinderResult.Problem"/>.</summary>
    public async Task<FinderResult> RunAsync(IProgress<FinderProgress>? progress, CancellationToken ct)
    {
        string? vfo = main.SelectedVfo?.Name;
        if (vfo is null || main.RunState != RunState.Running)
        {
            return new FinderResult([], help.Text(HelpKeys.FinderNotRunning));
        }

        (double start, double stop, double step) = Band();
        var events = Channel.CreateUnbounded<(string Owner, string Key, JsonElement Value)>(new UnboundedChannelOptions { SingleReader = true });
        void OnTelemetry(SettingId id, JsonElement v)
        {
            if (id.Owner == Scanner || (id.Owner == vfo && id.Key == "rdsPS"))
            {
                events.Writer.TryWrite((id.Owner, id.Key, v.Clone()));
            }
        }

        Dictionary<string, string> savedScanner = await SaveAsync(Scanner, SavedScannerKeys).ConfigureAwait(true);
        Dictionary<string, string> savedRadio = await SaveAsync(vfo, ["mode", "rds"]).ConfigureAwait(true);
        double tunedBefore = main.TunedHz;
        var found = new List<FoundStation>();
        main.TelemetryUpdated += OnTelemetry;
        try
        {
            string? refused = await ApplyAsync(vfo, start, stop, step).ConfigureAwait(true);
            if (refused is not null)
            {
                return new FinderResult([], refused);
            }

            EngineResult started = await engine.InvokeActionAsync(Scanner, "start").ConfigureAwait(true);
            if (!started.Ok)
            {
                return new FinderResult([], string.IsNullOrEmpty(started.Message) ? help.Text(HelpKeys.FinderCouldNotStart) : started.Message);
            }

            long lastSeq = await LastSeqAsync().ConfigureAwait(true);
            bool sawScanning = false;
            while (!ct.IsCancellationRequested)
            {
                (string owner, string key, JsonElement value)? ev = await NextAsync(events.Reader, null, ct).ConfigureAwait(true);
                if (ev is not { } e || e.owner != Scanner)
                {
                    continue;
                }

                if (e.key == "currentHz" && e.value.ValueKind == JsonValueKind.Number)
                {
                    double hz = e.value.GetDouble();
                    progress?.Report(new FinderProgress(hz, Math.Clamp((hz - start) / Math.Max(1, stop - start), 0, 1), Merge(found).Count));
                }
                else if (e.key == "passes" && e.value.ValueKind == JsonValueKind.Number && e.value.GetDouble() >= 1)
                {
                    break; // one pass over the band
                }
                else if (e.key == "state" && e.value.ValueKind == JsonValueKind.String)
                {
                    string state = e.value.GetString()!;
                    sawScanning |= state != "idle";
                    if (state == "idle" && sawScanning)
                    {
                        break; // the scan ended by itself (the source stopped, the radio was removed)
                    }
                }
                else if (e.key == "hitSeq")
                {
                    foreach ((double hz, double dbfs) in await NewHitsAsync(lastSeq, s => lastSeq = s).ConfigureAwait(true))
                    {
                        string? rds = await WaitForNameAsync(events.Reader, vfo, ct).ConfigureAwait(true);
                        found.Add(new FoundStation(hz, rds ?? FallbackName(hz), rds is not null, dbfs));
                        progress?.Report(new FinderProgress(hz, Math.Clamp((hz - start) / Math.Max(1, stop - start), 0, 1), Merge(found).Count));
                        if (!ct.IsCancellationRequested)
                        {
                            await engine.InvokeActionAsync(Scanner, "skip").ConfigureAwait(true);
                        }
                    }
                }
            }
        }
        finally
        {
            main.TelemetryUpdated -= OnTelemetry;
            await engine.InvokeActionAsync(Scanner, "stop").ConfigureAwait(true);
            await RestoreAsync(Scanner, savedScanner).ConfigureAwait(true);
            await RestoreAsync(vfo, savedRadio).ConfigureAwait(true);
            await main.TuneAsync(tunedBefore).ConfigureAwait(true); // the scan moved the radio: back to where the user was
        }

        return new FinderResult(Merge(found), null);
    }

    /// <summary>Stations within <see cref="MergeHz"/> of each other become one, the stronger kept (an RDS name wins a tie); sorted by frequency.</summary>
    public static IReadOnlyList<FoundStation> Merge(IEnumerable<FoundStation> stations)
    {
        ArgumentNullException.ThrowIfNull(stations);
        var kept = new List<FoundStation>();
        foreach (FoundStation s in stations.OrderBy(x => x.Hz))
        {
            int near = kept.FindIndex(k => Math.Abs(k.Hz - s.Hz) < MergeHz);
            if (near < 0)
            {
                kept.Add(s);
            }
            else if (s.PeakDbfs > kept[near].PeakDbfs || (s.PeakDbfs == kept[near].PeakDbfs && s.FromRds && !kept[near].FromRds))
            {
                kept[near] = s;
            }
        }

        return kept;
    }

    /// <summary>The finder's list as the store takes it ("FM stations", shown, Signal cyan, WFM).</summary>
    public static BookmarkList ToList(IEnumerable<FoundStation> stations) =>
        new(ListName, true, [.. stations.Select(s => new Bookmark(s.Name, s.Hz, 150_000, "WFM", ListName))], ListColor);

    private string FallbackName(double hz) =>
        help.Text(HelpKeys.FinderFallbackName).Replace("{freq}", FrequencyText.Short(hz).Replace(" MHz", "", StringComparison.Ordinal), StringComparison.Ordinal);

    /// <summary>The next event, or null at <paramref name="deadline"/> (no deadline: wait until one comes or cancel).</summary>
    private async Task<(string, string, JsonElement)?> NextAsync(ChannelReader<(string, string, JsonElement)> reader, DateTimeOffset? deadline, CancellationToken ct)
    {
        if (reader.TryRead(out var item))
        {
            return item;
        }

        using var cts = CancellationTokenSource.CreateLinkedTokenSource(ct);
        Task<bool> wait = reader.WaitToReadAsync(cts.Token).AsTask();
        Task delay = deadline is { } d
            ? Task.Delay(d - time.GetUtcNow() > TimeSpan.Zero ? d - time.GetUtcNow() : TimeSpan.Zero, time, cts.Token)
            : Task.Delay(Timeout.InfiniteTimeSpan, time, cts.Token);
        Task done = await Task.WhenAny(wait, delay).ConfigureAwait(true);
        await cts.CancelAsync().ConfigureAwait(true);
        if (done == wait && wait.IsCompletedSuccessfully && wait.Result && reader.TryRead(out item))
        {
            return item;
        }

        return null;
    }

    /// <summary>The station's RDS name: the first non-blank <c>rdsPS</c> of the scanned radio after the hit, within <see cref="NameWait"/>.</summary>
    private async Task<string?> WaitForNameAsync(ChannelReader<(string, string, JsonElement)> reader, string vfo, CancellationToken ct)
    {
        DateTimeOffset deadline = time.GetUtcNow() + NameWait;
        while (!ct.IsCancellationRequested && time.GetUtcNow() < deadline)
        {
            if (await NextAsync(reader, deadline, ct).ConfigureAwait(true) is not { } e)
            {
                break;
            }

            if (e.Item1 == vfo && e.Item2 == "rdsPS" && e.Item3.ValueKind == JsonValueKind.String && e.Item3.GetString()!.Trim() is { Length: > 0 } name)
            {
                return name;
            }
        }

        return null;
    }

    private async Task<long> LastSeqAsync()
    {
        EngineResult<string> r = await engine.CallAsync(Scanner, "hits", "{\"sinceSeq\":0}").ConfigureAwait(true);
        if (!r.Ok)
        {
            return 0;
        }

        using JsonDocument doc = JsonDocument.Parse(r.Value!);
        return doc.RootElement.TryGetProperty("lastSeq", out JsonElement l) && l.TryGetInt64(out long v) ? v : 0;
    }

    /// <summary>The hits after <paramref name="sinceSeq"/> (hz, dBFS), oldest first; reports the new last seq.</summary>
    private async Task<IReadOnlyList<(double Hz, double Dbfs)>> NewHitsAsync(long sinceSeq, Action<long> setLast)
    {
        EngineResult<string> r = await engine.CallAsync(Scanner, "hits", "{\"sinceSeq\":" + sinceSeq.ToString(CultureInfo.InvariantCulture) + "}")
            .ConfigureAwait(true);
        if (!r.Ok)
        {
            return [];
        }

        var list = new List<(double, double)>();
        using JsonDocument doc = JsonDocument.Parse(r.Value!);
        foreach (JsonElement h in doc.RootElement.GetProperty("hits").EnumerateArray())
        {
            if (h.TryGetProperty("hz", out JsonElement hz) && hz.TryGetDouble(out double f) && double.IsFinite(f))
            {
                double db = h.TryGetProperty("dbfs", out JsonElement d) && d.TryGetDouble(out double x) ? x : double.NaN;
                list.Add((f, db));
            }
        }

        if (doc.RootElement.TryGetProperty("lastSeq", out JsonElement last) && last.TryGetInt64(out long l))
        {
            setLast(l);
        }

        return list;
    }

    private async Task<Dictionary<string, string>> SaveAsync(string owner, IEnumerable<string> keys)
    {
        var saved = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach (string k in keys)
        {
            EngineResult<string> v = await engine.GetValueJsonAsync(owner, k).ConfigureAwait(true);
            if (v.Ok && !string.IsNullOrEmpty(v.Value))
            {
                saved[k] = v.Value;
            }
        }

        return saved;
    }

    private Task<string?> RestoreAsync(string owner, Dictionary<string, string> saved) =>
        SetAllAsync([.. saved.Select(kv => (owner, kv.Key, kv.Value))]);

    /// <summary>WFM with RDS on the scanned radio, the band and step on the scanner. A refusal's sentence, or null.</summary>
    private Task<string?> ApplyAsync(string vfo, double start, double stop, double step) => SetAllAsync(
    [
        (vfo, "mode", "\"WFM\""), (vfo, "rds", "true"),
        (Scanner, "target", "\"range\""), (Scanner, "vfo", "\"\""), (Scanner, "levelMode", "\"auto\""),
        (Scanner, "startHz", Num(start)), (Scanner, "stopHz", Num(stop)), (Scanner, "stepHz", Num(step)),
    ]);

    /// <summary>
    /// Sets each value; what was refused is tried once more after the rest (a range's start must stay below its stop, so
    /// the right order depends on the old range). Returns the sentence of a refusal that stayed, or null.
    /// </summary>
    private async Task<string?> SetAllAsync(IReadOnlyList<(string Owner, string Key, string Json)> sets)
    {
        var refused = new List<(string Owner, string Key, string Json)>();
        foreach (var s in sets)
        {
            if (!(await engine.SetValueAsync(s.Owner, s.Key, s.Json).ConfigureAwait(true)).Ok)
            {
                refused.Add(s);
            }
        }

        foreach (var s in refused)
        {
            EngineResult r = await engine.SetValueAsync(s.Owner, s.Key, s.Json).ConfigureAwait(true);
            if (!r.Ok)
            {
                return string.IsNullOrEmpty(r.Message) ? help.Text(HelpKeys.FinderCouldNotStart) : r.Message;
            }
        }

        return null;
    }

    private static string Num(double x) => x.ToString("R", CultureInfo.InvariantCulture);
}
