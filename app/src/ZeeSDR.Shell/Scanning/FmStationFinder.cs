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
public sealed record FinderProgress(double Hz, double Fraction, int Found, string? Activity = null);

/// <summary>
/// How a sweep ended: the stations found so far (merged, by frequency), a plain sentence when it couldn't run, and whether
/// it was cancelled before the end of the band (the stations are then a partial list).
/// </summary>
public sealed record FinderResult(IReadOnlyList<FoundStation> Stations, string? Problem, bool Cancelled = false);

/// <summary>
/// "Find FM stations" (P5): sweeps the FM band once with the engine's scanner in range mode and builds a named list.
/// <para>
/// It refuses while a scan is already running (and then changes nothing). Otherwise it saves, then applies, in this
/// order: the scanned receiver's mode (WFM), RDS on, RDS piece-by-piece off (only complete names), and the scanner's
/// target (range), receiver (this receiver, by name), automatic level, a linger at least as long as
/// <see cref="NameWait"/>, and the FM preset's band and step for the region (ruling I8: 200 kHz in the US and Canada,
/// 100 kHz elsewhere). Then it starts the scan.
/// </para>
/// <para>
/// One event loop handles everything: the receiver's latest RDS name (PS) and code (PI) are tracked all the time; on a
/// <c>hitSeq</c> doorbell it reads the new hits with the <c>hits</c> method (ruling B2; the reset and gap rules of the
/// scanner's header), and a doorbell with no new hit still sends <c>skip</c>, so the scan never waits on a hit nobody
/// read. For the newest hit it takes a name only once a new PI has arrived and the PS has stayed the same for
/// <see cref="StableFor"/> (a station's own name, not the last one's); it gives up after <see cref="NameWait"/> or as
/// soon as the scanner leaves the station, names it after its frequency, and sends <c>skip</c>.
/// </para>
/// <para>
/// It ends after one pass, when the scan stops by itself, or on cancel (keeping what it found). Then it stops the scan
/// it started, puts back what it saved in the reverse order (RDS before the mode, which refuses RDS outside WFM), logs
/// any refusal, and tunes the receiver back to where it was. UI thread only.
/// </para>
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
    private const int MaxLingerMs = 10_000;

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

    /// <summary>How long a PS must stay the same before it is taken as the name (a name being sent changes as it arrives).</summary>
    public TimeSpan StableFor { get; init; } = TimeSpan.FromSeconds(1);

    /// <summary>Where refused restores, gaps in the hits and failed reads are logged.</summary>
    public Action<string>? Log { get; init; }

    /// <summary>The band and step the sweep uses for the region (the FM broadcast preset's first range).</summary>
    public (double StartHz, double StopHz, double StepHz) Band()
    {
        Preset? fm = presets.Get(FmPresetId);
        HzRange r = fm?.Ranges.For(region) is { Count: > 0 } ranges ? ranges[0] : new HzRange(87_500_000, 108_000_000);
        double step = fm?.StepHz?.For(region) is int s && s > 0 ? s : 100_000;
        return (r.Low, r.High, step);
    }

    /// <summary>
    /// The dialog's progress line: the scanner's own sentence ("Checking 87.500–89.500 MHz for signals…") when it has one,
    /// else "Checking 88.0 MHz"; then "· N found". Owner bug (0.2.0-beta.4): the tuned frequency alone made a working scan
    /// look stuck.
    /// </summary>
    public static string ProgressLine(HelpPack help, FinderProgress p)
    {
        ArgumentNullException.ThrowIfNull(help);
        ArgumentNullException.ThrowIfNull(p);
        string doing = p.Activity is { Length: > 0 } a
            ? a
            : help.Text(HelpKeys.FinderChecking).Replace("{freq}", FrequencyText.Short(p.Hz, UiFormat.Culture), StringComparison.Ordinal);
        return doing + " · " + help.Text(HelpKeys.FinderFound).Replace("{n}", p.Found.ToString(CultureInfo.InvariantCulture), StringComparison.Ordinal);
    }

    /// <summary>
    /// Sweeps the band once (see the class remarks). Cancelling ends it early with what was found so far
    /// (<see cref="FinderResult.Cancelled"/>). Never throws for engine refusals: they become <see cref="FinderResult.Problem"/>.
    /// </summary>
    public async Task<FinderResult> RunAsync(IProgress<FinderProgress>? progress, CancellationToken ct)
    {
        string? vfo = main.SelectedVfo?.Name;
        if (vfo is null || main.RunState != RunState.Running)
        {
            return new FinderResult([], help.Text(HelpKeys.FinderNotRunning));
        }

        if (await ScannerStateAsync().ConfigureAwait(true) is "scanning" or "listening")
        {
            return new FinderResult([], help.Text(HelpKeys.FinderScanRunning)); // I6: nothing changed, nothing stopped
        }

        (double start, double stop, double step) = Band();
        var events = Channel.CreateUnbounded<(string Owner, string Key, JsonElement Value)>(new UnboundedChannelOptions { SingleReader = true });
        void OnTelemetry(SettingId id, JsonElement v)
        {
            if (id.Owner == Scanner || (id.Owner == vfo && id.Key is "rdsPS" or "rdsPI"))
            {
                events.Writer.TryWrite((id.Owner, id.Key, v.Clone()));
            }
        }

        double tunedBefore = main.TunedHz;
        main.TelemetryUpdated += OnTelemetry; // from now on no RDS update is missed (I3)
        List<(string Owner, string Key, string Json)> applied = [];
        Dictionary<(string, string), string> saved = [];
        bool started = false;
        var found = new List<FoundStation>();
        try
        {
            string? linger = await GetAsync(Scanner, "lingerMs").ConfigureAwait(true);
            int lingerMs = Math.Min(MaxLingerMs, Math.Max(linger is not null && int.TryParse(linger, NumberStyles.Integer, CultureInfo.InvariantCulture, out int l) ? l : 0,
                (int)NameWait.TotalMilliseconds + 1000));
            List<(string Owner, string Key, string Json)> plan =
            [
                (vfo, "mode", "\"WFM\""), (vfo, "rds", "true"), (vfo, "rdsIncremental", "false"),
                (Scanner, "target", "\"range\""), (Scanner, "vfo", MainViewModel.JsonString(vfo)), (Scanner, "levelMode", "\"auto\""),
                (Scanner, "lingerMs", lingerMs.ToString(CultureInfo.InvariantCulture)),
                (Scanner, "startHz", Num(start)), (Scanner, "stopHz", Num(stop)), (Scanner, "stepHz", Num(step)),
            ];
            foreach ((string owner, string key, _) in plan)
            {
                if (await GetAsync(owner, key).ConfigureAwait(true) is not { } v)
                {
                    // F1: a value that couldn't be read couldn't be put back, so nothing is changed at all.
                    Log?.Invoke($"find stations: {owner}/{key} couldn't be read; nothing was changed");
                    return new FinderResult([], help.Text(HelpKeys.FinderCouldNotStart));
                }

                saved[(owner, key)] = v;
            }

            if (ct.IsCancellationRequested)
            {
                return new FinderResult([], null, true); // F3: cancelled before anything changed
            }

            string? refused = await SetAllAsync(plan, applied).ConfigureAwait(true);
            if (refused is not null)
            {
                return new FinderResult([], refused);
            }

            long lastSeq = await LastSeqAsync().ConfigureAwait(true); // before start: every hit of this sweep is new (I2)
            if (ct.IsCancellationRequested)
            {
                return new FinderResult([], null, true); // F3: no scan is started for a sweep already cancelled
            }

            EngineResult go = await engine.InvokeActionAsync(Scanner, "start").ConfigureAwait(true);
            if (!go.Ok)
            {
                return new FinderResult([], string.IsNullOrEmpty(go.Message) ? help.Text(HelpKeys.FinderCouldNotStart) : go.Message);
            }

            started = true;
            var sweep = new Sweep(this, events.Reader, vfo, start, stop, progress, found, lastSeq);
            await sweep.RunAsync(ct).ConfigureAwait(true);
        }
        finally
        {
            // F4: every step of the clean-up runs even when one fails (each is guarded on its own). When the app closes
            // mid-sweep, the window gives this clean-up a short window (MainWindow.CloseAsync: 10 s) before the engine
            // shuts down; whatever hasn't been put back by then stays as the sweep left it, and is logged.
            main.TelemetryUpdated -= OnTelemetry;
            if (started)
            {
                await GuardAsync("stopping the scan", () => engine.InvokeActionAsync(Scanner, "stop")).ConfigureAwait(true);
            }

            // I4: the reverse of the apply order (RDS before the mode: the radio refuses RDS settings outside WFM).
            List<(string Owner, string Key, string Json)> restore = [];
            for (int i = applied.Count - 1; i >= 0; i--)
            {
                (string owner, string key, _) = applied[i];
                if (saved.TryGetValue((owner, key), out string? json))
                {
                    restore.Add((owner, key, json));
                }
            }

            if (await SetAllAsync(restore, null).ConfigureAwait(true) is { } problem)
            {
                Log?.Invoke("find stations: a setting could not be put back: " + problem);
            }

            if (applied.Count > 0)
            {
                // M1: the same receiver the scan moved, back to where it was.
                await GuardAsync("tuning back", () => engine.TuneVfoAsync(vfo, tunedBefore)).ConfigureAwait(true);
            }
        }

        return new FinderResult(Merge(found), null, ct.IsCancellationRequested);
    }

    /// <summary>
    /// Stations within <see cref="MergeHz"/> of each other become one, the stronger kept (an RDS name wins a tie); sorted
    /// by frequency. Each station is compared with the stations kept so far, in frequency order, so a kept station that is
    /// replaced by a stronger neighbour moves the anchor with it: a chain of stations each within 75 kHz of the kept one
    /// can merge across more than 75 kHz (FM stations are 100 kHz apart or more, so a chain is one station seen at
    /// several steps).
    /// </summary>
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
        help.Text(HelpKeys.FinderFallbackName).Replace("{freq}", FrequencyText.Short(hz, CultureInfo.InvariantCulture).Replace(" MHz", "", StringComparison.Ordinal), StringComparison.Ordinal);

    private static string Num(double x) => x.ToString("R", CultureInfo.InvariantCulture);

    private async Task<string?> ScannerStateAsync()
    {
        EngineResult<string> t = await engine.GetTelemetryJsonAsync(Scanner).ConfigureAwait(true);
        if (!t.Ok || string.IsNullOrEmpty(t.Value))
        {
            return null;
        }

        try
        {
            using JsonDocument doc = JsonDocument.Parse(t.Value);
            return doc.RootElement.TryGetProperty("state", out JsonElement s) && s.ValueKind == JsonValueKind.String ? s.GetString() : null;
        }
        catch (JsonException)
        {
            return null;
        }
    }

    /// <summary>Runs one clean-up call; a refusal or an exception is logged and the clean-up goes on (F4).</summary>
    private async Task GuardAsync(string what, Func<Task<EngineResult>> call)
    {
        try
        {
            EngineResult r = await call().ConfigureAwait(true);
            if (!r.Ok)
            {
                Log?.Invoke($"find stations: {what} was refused: {r.Message}");
            }
        }
#pragma warning disable CA1031 // The clean-up must reach its end; a failure is logged.
        catch (Exception e)
#pragma warning restore CA1031
        {
            Log?.Invoke($"find stations: {what} failed: {e.Message}");
        }
    }

    private async Task<string?> GetAsync(string owner, string key)
    {
        EngineResult<string> v = await engine.GetValueJsonAsync(owner, key).ConfigureAwait(true);
        return v.Ok && !string.IsNullOrEmpty(v.Value) ? v.Value : null;
    }

    /// <summary>
    /// Sets each value in order (recording the applied ones in <paramref name="applied"/>); what was refused is tried
    /// once more after the rest (a range's start must stay below its stop, so the right order depends on the old range).
    /// Returns the sentence of a refusal that stayed, or null.
    /// </summary>
    private async Task<string?> SetAllAsync(IReadOnlyList<(string Owner, string Key, string Json)> sets, List<(string, string, string)>? applied)
    {
        var refused = new List<(string Owner, string Key, string Json)>();
        foreach (var s in sets)
        {
            if ((await SetGuardedAsync(s).ConfigureAwait(true)).Ok)
            {
                applied?.Add(s);
            }
            else
            {
                refused.Add(s);
            }
        }

        string? problem = null;
        foreach (var s in refused)
        {
            EngineResult r = await SetGuardedAsync(s).ConfigureAwait(true);
            if (r.Ok)
            {
                applied?.Add(s);
            }
            else
            {
                Log?.Invoke($"find stations: {s.Owner}/{s.Key} refused: {r.Message}");
                problem ??= string.IsNullOrEmpty(r.Message) ? help.Text(HelpKeys.FinderCouldNotStart) : r.Message;
            }
        }

        return problem;
    }

    /// <summary>One set; an exception becomes a refusal (F4: a restore goes on past a failing call).</summary>
    private async Task<EngineResult> SetGuardedAsync((string Owner, string Key, string Json) s)
    {
        try
        {
            return await engine.SetValueAsync(s.Owner, s.Key, s.Json).ConfigureAwait(true);
        }
#pragma warning disable CA1031 // A failed call is a refusal here; it is logged by the caller.
        catch (Exception e)
#pragma warning restore CA1031
        {
            return new EngineResult(EngineStatus.Internal, e.Message);
        }
    }

    private async Task<long> LastSeqAsync()
    {
        (_, long last, _) = await ReadHitsAsync(0).ConfigureAwait(true);
        return last;
    }

    /// <summary>The hits after <paramref name="sinceSeq"/> (hz, dBFS) oldest first, the last seq and the first seq kept; empty on any failure (M2).</summary>
    private async Task<(IReadOnlyList<(double Hz, double Dbfs)> Hits, long LastSeq, long FirstSeq)> ReadHitsAsync(long sinceSeq)
    {
        EngineResult<string> r = await engine.CallAsync(Scanner, "hits", "{\"sinceSeq\":" + sinceSeq.ToString(CultureInfo.InvariantCulture) + "}")
            .ConfigureAwait(true);
        if (!r.Ok || string.IsNullOrEmpty(r.Value))
        {
            Log?.Invoke("find stations: reading the hits failed: " + r.Message);
            return ([], sinceSeq, 0);
        }

        try
        {
            using JsonDocument doc = JsonDocument.Parse(r.Value);
            JsonElement root = doc.RootElement;
            var list = new List<(double, double)>();
            if (root.TryGetProperty("hits", out JsonElement hits) && hits.ValueKind == JsonValueKind.Array)
            {
                foreach (JsonElement h in hits.EnumerateArray())
                {
                    if (h.ValueKind == JsonValueKind.Object && h.TryGetProperty("hz", out JsonElement hz) && hz.ValueKind == JsonValueKind.Number
                        && hz.TryGetDouble(out double f) && double.IsFinite(f))
                    {
                        double db = h.TryGetProperty("dbfs", out JsonElement d) && d.ValueKind == JsonValueKind.Number && d.TryGetDouble(out double x) ? x : double.NaN;
                        list.Add((f, db));
                    }
                }
            }

            long last = root.TryGetProperty("lastSeq", out JsonElement ls) && ls.ValueKind == JsonValueKind.Number && ls.TryGetInt64(out long lv) ? lv : sinceSeq;
            long first = root.TryGetProperty("firstSeq", out JsonElement fs) && fs.ValueKind == JsonValueKind.Number && fs.TryGetInt64(out long fv) ? fv : 0;
            return (list, last, first);
        }
        catch (JsonException e)
        {
            Log?.Invoke("find stations: the hits were not readable: " + e.Message);
            return ([], sinceSeq, 0);
        }
    }

    /// <summary>The event loop of one sweep (see the class remarks).</summary>
    private sealed class Sweep(FmStationFinder f, ChannelReader<(string Owner, string Key, JsonElement Value)> reader, string vfo, double start, double stop,
        IProgress<FinderProgress>? progress, List<FoundStation> found, long lastSeq)
    {
        private string? ps;
        private string? pi;
        private DateTimeOffset psSince;
        private DateTimeOffset piSince;
        private DateTimeOffset resetAt = DateTimeOffset.MinValue; // when RDS last went empty (the engine clears it on every retune)
        private DateTimeOffset lastRecordAt = DateTimeOffset.MinValue; // when the last station was recorded
        private string? state;
        private bool sawScanning;
        private bool ended;
        private bool doorbell;
        private Naming? naming;
        private string? activity; // the scanner's own sentence ("Checking 87.500–89.500 MHz for signals…"), or null
        private double lastHz = double.NaN; // the last frequency reported (NaN: none yet, the band start is used)

        public async Task RunAsync(CancellationToken ct)
        {
            while (!ct.IsCancellationRequested && !ended)
            {
                (string Owner, string Key, JsonElement Value)? e = await NextAsync(Wake(), ct).ConfigureAwait(true);
                if (e is { } ev)
                {
                    Apply(ev);
                }

                if (naming is not null)
                {
                    await CheckNamingAsync(ct).ConfigureAwait(true);
                }

                if (naming is null && doorbell && !ended && !ct.IsCancellationRequested)
                {
                    doorbell = false;
                    await DoorbellAsync().ConfigureAwait(true);
                }
            }

            if (naming is { } n)
            {
                Record(n, null); // ended or cancelled while naming: the station still counts
            }
        }

        /// <summary>When the loop must look again without an event: the name deadline, or when the PS will have been stable long enough.</summary>
        private DateTimeOffset? Wake()
        {
            if (naming is not { } n)
            {
                return null;
            }

            DateTimeOffset wake = n.Deadline;
            if (Fresh())
            {
                DateTimeOffset stableAt = psSince + f.StableFor;
                if (stableAt < wake)
                {
                    wake = stableAt;
                }
            }

            return wake;
        }

        private void Apply((string Owner, string Key, JsonElement Value) e)
        {
            DateTimeOffset now = f.time.GetUtcNow();
            string? text = e.Value.ValueKind switch
            {
                JsonValueKind.String => e.Value.GetString()?.Trim(),
                JsonValueKind.Number => e.Value.GetRawText(),
                _ => null,
            };
            if (e.Owner == vfo)
            {
                if (string.IsNullOrEmpty(text))
                {
                    resetAt = now; // a retune: the engine publishes empty RDS, then the new station's (if it sends any)
                }

                if (e.Key == "rdsPS" && !string.Equals(text, ps, StringComparison.Ordinal))
                {
                    ps = RdsStationName.Clean(text); // noise decoded as a one-letter name is no name
                    psSince = now;
                }
                else if (e.Key == "rdsPI" && !string.Equals(text, pi, StringComparison.Ordinal))
                {
                    pi = text;
                    piSince = now;
                }

                return;
            }

            switch (e.Key)
            {
                case "currentHz" when e.Value.ValueKind == JsonValueKind.Number:
                    Report(e.Value.GetDouble());
                    break;
                case "activity":
                    activity = string.IsNullOrEmpty(text) ? null : text; // owner bug (0.2.0-beta.4): what it is doing, not only where
                    Report(double.IsNaN(lastHz) ? start : lastHz);
                    break;
                case "passes" when e.Value.ValueKind == JsonValueKind.Number && e.Value.GetDouble() >= 1:
                    ended = true; // one pass over the band
                    break;
                case "state" when text is not null:
                    state = text;
                    sawScanning |= text != "idle";
                    if (text == "idle" && sawScanning)
                    {
                        ended = true; // the scan ended by itself (the source stopped, the receiver was removed)
                    }

                    break;
                case "hitSeq":
                    doorbell = true;
                    break;
            }
        }

        private async Task CheckNamingAsync(CancellationToken ct)
        {
            Naming n = naming!;
            DateTimeOffset now = f.time.GetUtcNow();
            // I3, F2: the station's own name: a PI and a PS that both arrived after the last RDS reset (a retune) and after
            // the last station was recorded, the PS unchanged for StableFor. Two stations with the same PI are told
            // apart by the reset between them; a name left over from the last station is older than its record.
            if (Fresh() && now - psSince >= f.StableFor)
            {
                Record(n, ps);
                await SkipAsync(ct).ConfigureAwait(true);
                return;
            }

            if (state is not null && state != "listening")
            {
                Record(n, null); // I1: the scanner left the station: no skip, it has moved on
                return;
            }

            if (now >= n.Deadline)
            {
                Record(n, null);
                await SkipAsync(ct).ConfigureAwait(true);
            }
        }

        /// <summary>True when a PI and a PS have come since the last reset and the last station (see <see cref="CheckNamingAsync"/>).</summary>
        private bool Fresh()
        {
            DateTimeOffset since = resetAt > lastRecordAt ? resetAt : lastRecordAt;
            return !string.IsNullOrEmpty(pi) && !string.IsNullOrWhiteSpace(ps) && piSince >= since && psSince >= since;
        }

        private void Record(Naming n, string? name)
        {
            naming = null;
            lastRecordAt = f.time.GetUtcNow();
            found.Add(new FoundStation(n.Hz, name ?? f.FallbackName(n.Hz), name is not null, n.Dbfs));
            Report(n.Hz);
        }

        private async Task SkipAsync(CancellationToken ct)
        {
            if (!ct.IsCancellationRequested && !ended)
            {
                await f.engine.InvokeActionAsync(Scanner, "skip").ConfigureAwait(true);
            }
        }

        /// <summary>
        /// Reads the new hits (ruling B2): the reset rule (a last seq below ours: the scanner was created again, read from
        /// 0) and the gap rule (a first seq past ours + 1: hits were dropped, logged). Older new hits are recorded with
        /// their frequency's name; the newest is named. No new hit (or a failed read) still sends skip (I2).
        /// </summary>
        private async Task DoorbellAsync()
        {
            var (hits, last, first) = await f.ReadHitsAsync(lastSeq).ConfigureAwait(true);
            if (last < lastSeq)
            {
                f.Log?.Invoke("find stations: the scanner restarted its hits; reading them again");
                (hits, last, _) = await f.ReadHitsAsync(0).ConfigureAwait(true);
                lastSeq = last;
            }
            else
            {
                if (first > lastSeq + 1 && lastSeq > 0)
                {
                    f.Log?.Invoke($"find stations: {first - lastSeq - 1} hit(s) were dropped before they were read");
                }

                lastSeq = Math.Max(lastSeq, last);
            }

            if (hits.Count == 0)
            {
                await f.engine.InvokeActionAsync(Scanner, "skip").ConfigureAwait(true);
                return;
            }

            foreach ((double hz, double dbfs) in hits.Take(hits.Count - 1))
            {
                found.Add(new FoundStation(hz, f.FallbackName(hz), false, dbfs));
            }

            (double h, double d) = hits[^1];
            naming = new Naming(h, d, f.time.GetUtcNow() + f.NameWait);
            state = "listening"; // a hit means the scanner listens there until it says otherwise (its state may come just after)
        }

        private void Report(double hz)
        {
            lastHz = hz;
            progress?.Report(new FinderProgress(hz, Math.Clamp((hz - start) / Math.Max(1, stop - start), 0, 1), Merge(found).Count, activity));
        }

        /// <summary>The next event, or null at <paramref name="deadline"/> (none: wait until one comes or cancel).</summary>
        private async Task<(string, string, JsonElement)?> NextAsync(DateTimeOffset? deadline, CancellationToken ct)
        {
            if (reader.TryRead(out var item))
            {
                return item;
            }

            using var cts = CancellationTokenSource.CreateLinkedTokenSource(ct);
            Task<bool> wait = reader.WaitToReadAsync(cts.Token).AsTask();
            TimeSpan left = deadline is { } d ? d - f.time.GetUtcNow() : Timeout.InfiniteTimeSpan;
            Task delay = Task.Delay(deadline is null ? Timeout.InfiniteTimeSpan : (left > TimeSpan.Zero ? left : TimeSpan.Zero), f.time, cts.Token);
            Task done = await Task.WhenAny(wait, delay).ConfigureAwait(true);
            await cts.CancelAsync().ConfigureAwait(true);
            return done == wait && wait.IsCompletedSuccessfully && wait.Result && reader.TryRead(out item) ? item : null;
        }

        /// <summary>A station being named: where, how strong, and until when.</summary>
        private sealed record Naming(double Hz, double Dbfs, DateTimeOffset Deadline);
    }
}
