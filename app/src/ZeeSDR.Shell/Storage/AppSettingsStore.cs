// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.Storage;

/// <summary>
/// Loads and saves <c>shell.json</c>. <see cref="Current"/> is read and changed only on the UI thread. Changes are saved
/// 500 ms after the last one: the timer posts to the UI thread, which serialises a snapshot, and the file is written
/// on the thread pool (temp file then rename). A damaged file is set aside and never crashes the app.
/// </summary>
/// <remarks>
/// <c>Current.Display</c> holds the <c>app.display</c> values, but this store does not own how they are shown. The
/// settings panel (Task 8) rebuilds <see cref="AppDisplaySchema.Build"/> from <c>Current.Display</c>, and its
/// <c>minDb</c>/<c>maxDb</c> visibility (<c>autoLevels==false</c>) is a snapshot taken at build time, so whoever
/// applies a <c>Display</c> change must rebuild the descriptors (or re-evaluate <c>visibleWhen</c>) when
/// <c>AutoLevels</c> changes.
/// </remarks>
public sealed class AppSettingsStore : IDisposable
{
    /// <summary>How long after the last change the file is written.</summary>
    public static readonly TimeSpan SaveDelay = TimeSpan.FromMilliseconds(500);

    private const int MaxPending = 1000;
    private const string SaveFailedMessage = "ZeeSDR could not save your settings. It will try again after your next change.";

    private readonly AppPaths paths;
    private readonly IUiDispatcher ui;
    private readonly TimeProvider time;
    private readonly Action<string> log;
    private ITimer? timer;
    private volatile bool dirty;
    private bool failing;
    private readonly List<Action<AppSettings>> pending = [];
    private bool isLoaded;
    private bool loadFailed;
    private int backupPending;
    private bool disposed;
    private int writeAttempts;
    private Task writeChain = Task.CompletedTask;

    public AppSettingsStore(AppPaths paths, IUiDispatcher ui, TimeProvider time, Action<string> log)
    {
        this.paths = paths ?? throw new ArgumentNullException(nameof(paths));
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        this.log = log ?? throw new ArgumentNullException(nameof(log));
        Current = new AppSettings();
    }

    /// <summary>Raised once per failure streak (until a save succeeds), on the UI thread, with a plain-language message.</summary>
    public event Action<string>? SaveFailed;

    /// <summary>The settings. Read and mutate only on the UI thread, and mutate through <see cref="Update"/>.</summary>
    public AppSettings Current { get; private set; }

    /// <summary>Completes when every queued write has finished. For tests.</summary>
    internal Task IdleTask => writeChain;

    /// <summary>How many times a file write was attempted. For tests.</summary>
    internal int WriteAttempts => Volatile.Read(ref writeAttempts);

    /// <summary>
    /// Reads <c>shell.json</c>. A missing file gives defaults. A damaged one is renamed aside and defaults are used. A file
    /// that cannot be read at all (locked, access denied) is never overwritten: saving is paused and <see cref="Flush"/> and
    /// the save timer retry the read first, then apply the pending changes on top of what the file holds.
    /// </summary>
    public void Load()
    {
        pending.Clear();
        isLoaded = true;
        dirty = false;
        CorruptFile.SweepTemps(paths.ShellJson, time);
        if (TryRead(out AppSettings loaded, out bool lossy))
        {
            Current = loaded;
            loadFailed = false;
            Volatile.Write(ref backupPending, lossy ? 1 : 0);
        }
        else
        {
            Current = new AppSettings();
            loadFailed = true;
        }
    }

    /// <summary>Applies <paramref name="change"/> to <see cref="Current"/> and schedules a save 500 ms after the last change.</summary>
    public void Update(Action<AppSettings> change)
    {
        ArgumentNullException.ThrowIfNull(change);
        change(Current);
        Current.Sanitize();
        if (loadFailed)
        {
            if (pending.Count >= MaxPending)
            {
                pending.RemoveAt(0); // keep the newest changes
            }

            pending.Add(change);
        }

        dirty = true;
        if (disposed || !isLoaded)
        {
            return;
        }

        if (timer is null)
        {
            timer = time.CreateTimer(_ => ui.Post(OnTimer), null, SaveDelay, Timeout.InfiniteTimeSpan);
        }
        else
        {
            timer.Change(SaveDelay, Timeout.InfiniteTimeSpan);
        }
    }

    /// <summary>Writes any pending change now and waits for it. Call on shutdown (<see cref="Dispose"/> does not flush).</summary>
    public void Flush()
    {
        if (!isLoaded)
        {
            return;
        }

        timer?.Change(Timeout.InfiniteTimeSpan, Timeout.InfiniteTimeSpan);
        bool idle = true;
        try
        {
            idle = writeChain.Wait(TimeSpan.FromSeconds(10));
        }
        catch (Exception e) when (e is AggregateException or ObjectDisposedException)
        {
            // Earlier failures were already reported by the write itself.
        }

        // This must stay after the chain wait above: a failed chained write sets dirty again from the thread pool, so
        // dirty is read (and cleared below) only once that write has finished, or is known to be still running (!idle).
        if (!dirty)
        {
            return;
        }

        if (loadFailed && !TryRecover())
        {
            Report(false);
            return;
        }

        string? json = Serialize();
        if (json is null)
        {
            return;
        }

        dirty = false;
        if (!idle)
        {
            // An earlier write is still running: queue behind it so it cannot land after this one.
            Enqueue(json);
            return;
        }

        Report(Write(json));
    }

    /// <summary>True when <paramref name="id"/> is pinned. Whether a setting may be pinned (<c>TierFilter.CanPin</c>) is the caller's check; the store does not enforce it.</summary>
    public bool IsPinned(SettingId id) => Current.Pins.Contains(new PinnedSetting(id.Owner, id.Key));

    /// <summary>Pins or unpins <paramref name="id"/>. The caller checks <c>TierFilter.CanPin</c> first; the store stays neutral.</summary>
    public void SetPinned(SettingId id, bool pinned)
    {
        var pin = new PinnedSetting(id.Owner, id.Key);
        if (Current.Pins.Contains(pin) == pinned)
        {
            return;
        }

        Update(a =>
        {
            if (pinned)
            {
                if (!a.Pins.Contains(pin))
                {
                    a.Pins.Add(pin);
                }
            }
            else
            {
                a.Pins.Remove(pin);
            }
        });
    }

    /// <summary>Stops the save timer. It does not save: call <see cref="Flush"/> first on shutdown.</summary>
    public void Dispose()
    {
        disposed = true;
        timer?.Dispose();
        timer = null;
    }

    /// <summary>Reads and parses the file. False means it could not be read (or set aside), so it must not be overwritten.</summary>
    private bool TryRead(out AppSettings settings, out bool lossy)
    {
        settings = new AppSettings();
        lossy = false;
        try
        {
            string? text = AtomicFile.ReadAllTextBounded(paths.ShellJson);
            if (text is not null)
            {
                settings = Parse(text, out lossy);
            }

            lossy |= Finish(settings);
            return true;
        }
        catch (Exception e) when (e is InvalidDataException or JsonException)
        {
            log($"shell.json is damaged ({e.Message}); starting with default settings.");
            settings = new AppSettings();
            settings.Sanitize();
            lossy = false;
            return CorruptFile.MoveAside(paths.ShellJson, time, log) is not null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            log($"shell.json could not be read ({e.Message}); settings are kept in memory and the file is left alone.");
            return false;
        }
    }

    /// <summary>Sanitises <paramref name="s"/>; true when that changed anything that would be written back.</summary>
    private static bool Finish(AppSettings s)
    {
        string? before = null;
        try
        {
            before = JsonSerializer.Serialize(s, StorageJsonContext.Default.AppSettings);
        }
        catch (Exception e) when (e is JsonException or ArgumentException or InvalidOperationException)
        {
            // Unserialisable raw values: Sanitize repairs them, and that counts as lossy.
        }

        s.Sanitize();
        return before is null || before != JsonSerializer.Serialize(s, StorageJsonContext.Default.AppSettings);
    }

    /// <summary>Retries a failed load. On success the changes made meanwhile are applied on top of the loaded values.</summary>
    private bool TryRecover()
    {
        if (!TryRead(out AppSettings loaded, out bool lossy))
        {
            return false;
        }

        foreach (Action<AppSettings> change in pending)
        {
            try
            {
                change(loaded);
            }
            catch (Exception e)
            {
                log($"A pending settings change failed to apply: {e.Message}");
            }
        }

        loaded.Sanitize();
        pending.Clear();
        Current = loaded;
        loadFailed = false;
        dirty = true;
        Volatile.Write(ref backupPending, lossy ? 1 : 0);
        return true;
    }

    private static AppSettings Parse(string text, out bool fieldByField)
    {
        using JsonDocument doc = JsonDocument.Parse(text, new JsonDocumentOptions { MaxDepth = SchemaParser.MaxDepth });
        JsonElement root = doc.RootElement;
        if (root.ValueKind != JsonValueKind.Object)
        {
            throw new JsonException("The top level is not an object.");
        }

        try
        {
            fieldByField = false;
            return root.Deserialize(StorageJsonContext.Default.AppSettings) ?? new AppSettings();
        }
        catch (JsonException)
        {
            fieldByField = true;
            return ParseFieldByField(root);
        }
    }

    /// <summary>A wrong-typed field costs only that field: every other key is still loaded.</summary>
    private static AppSettings ParseFieldByField(JsonElement root)
    {
        var result = new AppSettings();
        foreach (JsonProperty p in root.EnumerateObject())
        {
            AppSettings? one;
            try
            {
                string single = "{" + JsonSerializer.Serialize(p.Name, StorageJsonContext.Default.String) + ":" + p.Value.GetRawText() + "}";
                one = JsonSerializer.Deserialize(single, StorageJsonContext.Default.AppSettings);
            }
            catch (JsonException)
            {
                continue;
            }

            if (one is null)
            {
                continue;
            }

            switch (p.Name)
            {
                case "version": result.Version = one.Version; break;
                case "window": result.Window = one.Window; break;
                case "sidePanelWidth": result.SidePanelWidth = one.SidePanelWidth; break;
                case "sidePanelOpen": result.SidePanelOpen = one.SidePanelOpen; break;
                case "sectionOrder": result.SectionOrder = one.SectionOrder; break;
                case "sectionExpanded": result.SectionExpanded = one.SectionExpanded; break;
                case "pins": result.Pins = one.Pins; break;
                case "display": result.Display = one.Display; break;
                case "firstRunCompleted": result.FirstRunCompleted = one.FirstRunCompleted; break;
                case "tipsSeen": result.TipsSeen = one.TipsSeen; break;
                case "lastPreset": result.LastPreset = one.LastPreset; break;
                case "coaching": result.Coaching = one.Coaching; break;
                case "scannerRangeByHand": result.ScannerRangeByHand = one.ScannerRangeByHand; break;
                case "coachingMuted": result.CoachingMuted = one.CoachingMuted; break;
                case "starterListsOffered": result.StarterListsOffered = one.StarterListsOffered; break;
                default:
                    if (one.Extra is { } extra)
                    {
                        result.Extra ??= [];
                        foreach (KeyValuePair<string, JsonElement> kv in extra)
                        {
                            result.Extra[kv.Key] = kv.Value;
                        }
                    }

                    break;
            }
        }

        return result;
    }

    private void OnTimer()
    {
        if (disposed || !isLoaded || !dirty)
        {
            return;
        }

        if (loadFailed && !TryRecover())
        {
            Report(false);
            return;
        }

        string? json = Serialize();
        if (json is null)
        {
            return;
        }

        dirty = false;
        Enqueue(json);
    }

    private void Enqueue(string json) =>
        writeChain = writeChain.ContinueWith(
            _ =>
            {
                bool ok = Write(json);
                if (!ok)
                {
                    dirty = true; // visible to a Flush that runs before the posted report
                }

                ui.Post(() => Report(ok));
            },
            CancellationToken.None,
            TaskContinuationOptions.None,
            TaskScheduler.Default);

    private string? Serialize()
    {
        try
        {
            return JsonSerializer.Serialize(Current, StorageJsonContext.Default.AppSettings);
        }
        catch (Exception e) when (e is JsonException or ArgumentException or InvalidOperationException)
        {
            log($"shell.json could not be serialised: {e.Message}");
            return null;
        }
    }

    /// <summary>Writes the file. Never throws. Runs on the thread pool (or the caller's thread in <see cref="Flush"/>).</summary>
    private bool Write(string json)
    {
        Interlocked.Increment(ref writeAttempts);
        if (Volatile.Read(ref backupPending) == 1 && File.Exists(paths.ShellJson))
        {
            if (CorruptFile.CopyAside(paths.ShellJson, time, log) is null)
            {
                return false;
            }

            Volatile.Write(ref backupPending, 0);
        }

        try
        {
            AtomicFile.WriteAllText(paths.ShellJson, json);
            return true;
        }
        catch (Exception e)
        {
            log($"shell.json could not be saved: {e.Message}");
            return false;
        }
    }

    private void Report(bool ok)
    {
        if (ok)
        {
            failing = false;
            return;
        }

        dirty = true; // the final Flush retries
        if (failing)
        {
            return;
        }

        failing = true;
        try
        {
            SaveFailed?.Invoke(SaveFailedMessage);
        }
        catch (Exception e)
        {
            log($"SaveFailed handler threw: {e.Message}");
        }
    }
}
