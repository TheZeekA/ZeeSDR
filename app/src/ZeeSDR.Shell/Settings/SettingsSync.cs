// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Engine;

namespace ZeeSDR.Shell.Settings;

/// <summary>
/// Keeps a <see cref="SettingsCatalog"/> in step with the engine: loads every owner, refetches a schema on
/// <c>SCHEMA_CHANGED</c>, resyncs everything on <c>MODULES_CHANGED</c> and <c>EVENTS_DROPPED</c>, and forwards the
/// other setting events to the catalog. It only adds, replaces and removes engine owners; owners whose name starts
/// with <c>app.</c> belong to the shell and are never touched. Call it from the UI thread.
/// </summary>
public sealed class SettingsSync : IDisposable
{
    private const string AppOwnerPrefix = "app.";
    private const string RadioModule = "radio";

    private readonly IEngineClient engine;
    private readonly SettingsCatalog catalog;
    private readonly object gate = new();
    private bool running;
    private TaskCompletionSource? queued;
    private volatile bool disposed;
    private IReadOnlySet<string> radioInstances = new HashSet<string>(StringComparer.Ordinal);

    public SettingsSync(IEngineClient engine, SettingsCatalog catalog)
    {
        this.engine = engine ?? throw new ArgumentNullException(nameof(engine));
        this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
        engine.EventsReceived += OnEvents;
    }

    /// <summary>Raised on the UI thread after a full resync finished.</summary>
    public event Action? Resynced;

    /// <summary>Receives a line for each problem worth logging (a failed call, a schema with problems).</summary>
    public Action<string>? Log { get; set; }

    /// <summary>Enabled instances of the module named <c>radio</c>.</summary>
    public IReadOnlySet<string> RadioInstances => Volatile.Read(ref radioInstances);

    public void Dispose()
    {
        disposed = true;
        engine.EventsReceived -= OnEvents;
    }

    /// <summary>
    /// Reloads owners, schemas, readouts and modules. A call made while a resync runs doesn't start a second one at
    /// once: all such calls share one follow-up run, so a burst costs at most two. The task completes when the run
    /// that covers this call has finished.
    /// </summary>
    public Task LoadAllAsync()
    {
        lock (gate)
        {
            if (running)
            {
                queued ??= new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
                return queued.Task;
            }

            running = true;
        }

        return RunLoopAsync();
    }

    private async Task RunLoopAsync()
    {
        TaskCompletionSource? waiter = null;
        while (true)
        {
            Exception? failure = null;
            try
            {
                await LoadCoreAsync().ConfigureAwait(true);
            }
#pragma warning disable CA1031 // A failed run must still release the queue; the error goes to every waiter.
            catch (Exception ex)
#pragma warning restore CA1031
            {
                failure = ex;
            }

            lock (gate)
            {
                if (failure is not null)
                {
                    waiter?.TrySetException(failure);
                }
                else
                {
                    waiter?.TrySetResult();
                }

                if (queued is null)
                {
                    running = false;
                    if (failure is not null)
                    {
                        throw failure;
                    }

                    return;
                }

                waiter = queued;
                queued = null;
            }
        }
    }

    private async Task LoadCoreAsync()
    {
        EngineResult<IReadOnlyList<string>> list = await engine.ListOwnersAsync().ConfigureAwait(true);
        if (!list.Ok || list.Value is null)
        {
            Log?.Invoke($"settings: could not list owners ({list.Status}): {list.Message}");
            return;
        }

        var engineOwners = new List<string>();
        foreach (string owner in list.Value)
        {
            if (owner.StartsWith(AppOwnerPrefix, StringComparison.Ordinal))
            {
                Log?.Invoke($"settings: ignored engine owner '{owner}' (the app. prefix is reserved)");
                continue;
            }

            engineOwners.Add(owner);
        }

        foreach (string owner in engineOwners)
        {
            await FetchOwnerAsync(owner, removeIfMissing: false).ConfigureAwait(true);
        }

        var present = new HashSet<string>(engineOwners, StringComparer.Ordinal);
        foreach (string owner in catalog.Owners)
        {
            if (!owner.StartsWith(AppOwnerPrefix, StringComparison.Ordinal) && !present.Contains(owner))
            {
                catalog.RemoveOwner(owner);
            }
        }

        EngineResult<string> modules = await engine.ListModulesJsonAsync().ConfigureAwait(true);
        if (modules.Ok && modules.Value is not null)
        {
            ReadModules(modules.Value);
        }
        else
        {
            Log?.Invoke($"settings: could not list modules ({modules.Status}): {modules.Message}");
        }

        Resynced?.Invoke();
    }

    /// <summary>Fetches one owner's schema, then its readouts if it has any.</summary>
    private async Task FetchOwnerAsync(string owner, bool removeIfMissing)
    {
        EngineResult<string> schema = await engine.GetSchemaJsonAsync(owner).ConfigureAwait(true);
        if (!schema.Ok || schema.Value is null)
        {
            if (schema.Status == EngineStatus.NotFound && removeIfMissing)
            {
                catalog.RemoveOwner(owner);
            }
            else
            {
                Log?.Invoke($"settings: could not read the schema of '{owner}' ({schema.Status}): {schema.Message}");
            }

            return;
        }

        ParsedSchema parsed = SchemaParser.Parse(schema.Value);
        foreach (string problem in parsed.Problems)
        {
            Log?.Invoke($"settings: schema of '{owner}': {problem}");
        }

        // Readouts are fetched before the owner is replaced: the catalog carries the old ones over a rebuild, then
        // they are updated in place, so a resync never blinks them.
        Dictionary<string, JsonElement>? readouts = null;
        if (parsed.Settings.Any(s => s.ReadOnly))
        {
            EngineResult<string> tel = await engine.GetTelemetryJsonAsync(owner).ConfigureAwait(true);
            if (tel.Ok && tel.Value is not null)
            {
                readouts = ReadTelemetry(owner, tel.Value);
            }
        }

        // The requested name wins over whatever the JSON claims, so a bad schema can't create or overwrite another owner.
        catalog.ReplaceOwner(owner, parsed.Settings, parsed.Values);

        if (readouts is null)
        {
            return;
        }

        foreach (SettingDescriptor d in parsed.Settings)
        {
            if (!d.ReadOnly)
            {
                continue;
            }

            // A readout the engine does not list is unavailable.
            JsonElement now = readouts.TryGetValue(d.Id.Key, out JsonElement v) ? v : JsonSerializer.Deserialize("null", ShellJsonContext.Bounded.JsonElement);
            JsonElement before = catalog.TelemetryOf(d.Id);
            if (before.ValueKind != now.ValueKind || (now.ValueKind != JsonValueKind.Null && !JsonElement.DeepEquals(before, now)))
            {
                catalog.SetTelemetry(d.Id, now);
            }
        }
    }

    private Dictionary<string, JsonElement>? ReadTelemetry(string owner, string json)
    {
        if (json.Length > SchemaParser.MaxBytes)
        {
            return null;
        }

        try
        {
            Dictionary<string, JsonElement>? map = JsonSerializer.Deserialize(json, ShellJsonContext.Bounded.DictionaryStringJsonElement);
            return map;
        }
        catch (JsonException ex)
        {
            Log?.Invoke($"settings: telemetry of '{owner}' is not valid: {ex.Message}");
            return null;
        }
    }

    private void ReadModules(string json)
    {
        if (json.Length > SchemaParser.MaxBytes)
        {
            Log?.Invoke("settings: module list is too large");
            return;
        }

        List<ModuleDto>? modules;
        try
        {
            modules = JsonSerializer.Deserialize(json, ShellJsonContext.Bounded.ListModuleDto);
        }
        catch (JsonException ex)
        {
            Log?.Invoke($"settings: module list is not valid: {ex.Message}");
            return;
        }

        var found = new HashSet<string>(StringComparer.Ordinal);
        foreach (ModuleDto m in modules ?? [])
        {
            if (!string.Equals(m?.Name, RadioModule, StringComparison.OrdinalIgnoreCase))
            {
                continue;
            }

            if (m!.InstanceInfo is { } info)
            {
                foreach (InstanceInfoDto? i in info)
                {
                    if (i is { Name: { Length: > 0 } name, Enabled: true })
                    {
                        found.Add(name);
                    }
                }
            }
            else
            {
                // No instanceInfo (ABI v1 shape): every listed instance is enabled.
                foreach (string? name in m.Instances ?? [])
                {
                    if (!string.IsNullOrEmpty(name))
                    {
                        found.Add(name);
                    }
                }
            }
        }

        Volatile.Write(ref radioInstances, found);
    }

    private void OnEvents(IReadOnlyList<EngineEvent> batch)
    {
        if (disposed)
        {
            return;
        }

        bool resync = false;
        foreach (EngineEvent e in batch)
        {
            if (e.Type is EngineEventType.ModulesChanged or EngineEventType.EventsDropped)
            {
                resync = true;
                break;
            }
        }

        // A resync refetches every schema, so it makes the per-owner refetches of the same batch redundant.
        var refetched = new HashSet<string>(StringComparer.Ordinal);
        foreach (EngineEvent e in batch)
        {
            switch (e.Type)
            {
                case EngineEventType.ModulesChanged:
                case EngineEventType.EventsDropped:
                    break;
                case EngineEventType.SchemaChanged:
                    if (!resync && !e.Owner.StartsWith(AppOwnerPrefix, StringComparison.Ordinal) && refetched.Add(e.Owner))
                    {
                        Observe(FetchOwnerAsync(e.Owner, removeIfMissing: true));
                    }

                    break;
                default:
                    catalog.Apply(e);
                    break;
            }
        }

        if (resync)
        {
            Observe(LoadAllAsync());
        }
    }

    private void Observe(Task task)
    {
        _ = task.ContinueWith(
            t => Log?.Invoke("settings: sync failed: " + t.Exception?.GetBaseException().Message),
            CancellationToken.None,
            TaskContinuationOptions.OnlyOnFaulted | TaskContinuationOptions.ExecuteSynchronously,
            TaskScheduler.Default);
    }
}
