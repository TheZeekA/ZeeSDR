// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Concurrent;
using System.Globalization;
using System.Text.Json;
using System.Text.Json.Nodes;
using ZeeSDR.Shell.Engine;

namespace ZeeSDR.Shell.Tests.Fakes;

/// <summary>
/// An in-memory engine for tests, loaded from <c>Fixtures/schema-v3.json</c> (the engine's own schema dump). Calls
/// complete synchronously unless a delay or gate is set. <see cref="Emit"/> raises <see cref="EventsReceived"/> on the
/// calling thread. Method names in <see cref="Calls"/> and <see cref="FailNext"/> are the <see cref="IEngineClient"/>
/// member names.
/// </summary>
internal sealed class FakeEngine : IEngineClient
{
    private readonly object gate = new();
    private readonly TimeProvider time;
    private readonly List<string> calls = [];
    private readonly Dictionary<string, Queue<(EngineStatus Status, string Message)>> failures = [];
    private readonly Dictionary<string, JsonElement> schemaCache = [];
    private readonly Dictionary<string, Dictionary<string, JsonObject>> descriptors = [];
    private readonly Dictionary<(string Owner, string Key), JsonElement> values = [];
    private readonly Dictionary<(string Owner, string Key), JsonElement> telemetry = [];
    private readonly List<string> owners;
    private readonly List<string> sources = ["File", "RTL-SDR"];
    private string? selectedSource = "File";
    private string sfSignals = "[]";
    private long sfSeq;
    private bool running;
    private JsonArray vfos;

    public FakeEngine(TimeProvider? timeProvider = null)
    {
        time = timeProvider ?? TimeProvider.System;
        using var doc = JsonDocument.Parse(File.ReadAllBytes(Path.Combine(AppContext.BaseDirectory, "Fixtures", "schema-v3.json")));
        owners = doc.RootElement.GetProperty("owners").EnumerateArray().Select(e => e.GetString()!).ToList();
        foreach (JsonProperty p in doc.RootElement.GetProperty("schemas").EnumerateObject())
        {
            schemaCache[p.Name] = p.Value.Clone();
            var byKey = new Dictionary<string, JsonObject>();
            foreach (JsonElement s in p.Value.GetProperty("settings").EnumerateArray())
            {
                var obj = (JsonObject)JsonNode.Parse(s.GetRawText())!;
                string key = obj["key"]!.GetValue<string>();
                byKey[key] = obj;
                if (s.TryGetProperty("value", out JsonElement v) && v.ValueKind != JsonValueKind.Null)
                {
                    values[(p.Name, key)] = v.Clone();
                }
            }

            descriptors[p.Name] = byKey;
        }

        values[("core", "tuning.mode")] = Json("\"free\"");
        vfos = (JsonArray)JsonNode.Parse(
            "[{\"name\":\"Radio\",\"offsetHz\":0,\"bandwidthHz\":200000,\"minBw\":1000,\"maxBw\":250000," +
            "\"snapInterval\":100000,\"reference\":1,\"bandwidthLocked\":false,\"selected\":true}]")!;
    }

    public event Action<IReadOnlyList<EngineEvent>>? EventsReceived;

    public event Action<bool>? BusyChanged;

    public TimeSpan StartDelay { get; set; }

    /// <summary>When set, <see cref="CallAsync"/> runs its method only after this task completes.</summary>
    public Task? CallGate { get; set; }

    /// <summary>When set, <see cref="SetValueAsync"/> applies its value (and echoes it) only after this task completes.</summary>
    public Task? SetValueGate { get; set; }

    /// <summary>
    /// Where asynchronous events go (the rig's UI dispatcher, like the app's event pump). When set, a radio <c>mode</c>
    /// change delivers its SettingChanged and VisibilityChanged here, after the set has returned (R17). When null they are
    /// raised at once, as before.
    /// </summary>
    public Action<Action>? Post { get; set; }

    public TimeSpan SelectDelay { get; set; }

    public double CenterHz { get; set; } = 100_000_000;

    public bool CenterLocked { get; set; }

    public int EffectiveSampleRate { get; set; } = 1_024_000;

    /// <summary>When set, <see cref="ListOwnersAsync"/> completes only after this task does.</summary>
    public Task? ListOwnersGate { get; set; }

    /// <summary>Owners returned by <see cref="ListOwnersAsync"/>; mutate to simulate owners appearing and disappearing.</summary>
    public List<string> Owners => owners;

    /// <summary>The sources <see cref="ListSourcesAsync"/> returns (File and RTL-SDR); add one (for example RTL-TCP) before initialising.</summary>
    public List<string> SourceNames => sources;

    /// <summary>Instances of the module "radio" and whether each is enabled.</summary>
    public Dictionary<string, bool> RadioInstanceStates { get; } = new() { ["Radio"] = true };

    /// <summary>Other module instances (decoders): instance → (module, enabled). Listed by the module list.</summary>
    public Dictionary<string, (string Module, bool Enabled)> Instances { get; } = [];

    /// <summary>As a decoder module does: enabling an <see cref="Instances"/> entry adds its VFO (not selectable), disabling removes it.</summary>
    public double DecoderVfoBandwidth { get; set; } = 12_500;

    /// <summary>When true, the events of <see cref="EnableInstanceAsync"/> (and the VFO moves after them) wait for <see cref="FlushDeferred"/>, in order (as the real engine's arrive after the call returns).</summary>
    public bool DeferEnableEvents { get; set; }

    /// <summary>When true, the events of <see cref="TuneVfoAsync"/> wait for <see cref="FlushDeferred"/> (the real engine's arrive after the call returns).</summary>
    public bool DeferVfoEvents { get; set; }

    private readonly List<EngineEvent> deferred = [];

    /// <summary>Delivers the events <see cref="DeferEnableEvents"/> held back.</summary>
    public void FlushDeferred()
    {
        List<EngineEvent> batch;
        lock (gate)
        {
            batch = [.. deferred];
            deferred.Clear();
        }

        if (batch.Count > 0)
        {
            EventsReceived?.Invoke(batch);
        }
    }

    public string ListVfosJson
    {
        get
        {
            lock (gate)
            {
                return vfos.ToJsonString();
            }
        }
    }

    public IReadOnlyList<string> Calls
    {
        get
        {
            lock (gate)
            {
                return calls.ToArray();
            }
        }
    }

    public int CountCalls(string method)
    {
        lock (gate)
        {
            return calls.Count(c => c == method || c.StartsWith(method + "(", StringComparison.Ordinal));
        }
    }

    public void ClearCalls()
    {
        lock (gate)
        {
            calls.Clear();
        }
    }

    public void FailNext(string method, EngineStatus status, string message)
    {
        lock (gate)
        {
            if (!failures.TryGetValue(method, out Queue<(EngineStatus, string)>? q))
            {
                failures[method] = q = new Queue<(EngineStatus, string)>();
            }

            q.Enqueue((status, message));
        }
    }

    public void Emit(EngineEvent e) => EventsReceived?.Invoke([e]);

    public void Emit(IReadOnlyList<EngineEvent> batch) => EventsReceived?.Invoke(batch);

    public void SetTelemetry(string owner, string key, string jsonValue) => telemetry[(owner, key)] = Json(jsonValue);

    /// <summary>Replaces an owner's schema (for example a different device list); the caller raises SchemaChanged.</summary>
    public void SetSchema(string owner, string schemaJson)
    {
        lock (gate)
        {
            schemaCache[owner] = Json(schemaJson);
            if (!owners.Contains(owner))
            {
                owners.Add(owner);
            }
        }
    }

    public Task<EngineResult> InitAsync(string configDir, string modulesDir) => Task.FromResult(Begin("InitAsync", configDir, modulesDir) ?? EngineResult.Success);

    public Task<EngineResult> ShutdownAsync(TimeSpan timeout) => Task.FromResult(Begin("ShutdownAsync") ?? EngineResult.Success);

    public async Task<EngineResult<IReadOnlyList<string>>> ListOwnersAsync()
    {
        EngineResult? fail = Begin("ListOwnersAsync");
        Task? g = ListOwnersGate;
        if (g is not null)
        {
            await g.ConfigureAwait(false);
        }

        if (fail is { } f)
        {
            return new(f.Status, f.Message, null);
        }

        lock (gate)
        {
            return new(EngineStatus.Ok, "", owners.ToArray());
        }
    }

    /// <summary>
    /// When set, <see cref="GetSchemaJsonAsync"/> takes its snapshot at once but hands the answer back only after this task
    /// completes: a reply that is late through the worker and thread-pool hops while newer events overtake it.
    /// </summary>
    public Task? SchemaReplyGate { get; set; }

    public async Task<EngineResult<string>> GetSchemaJsonAsync(string owner)
    {
        EngineResult<string> answer = SchemaSnapshot(owner);
        if (SchemaReplyGate is { } g)
        {
            await g.ConfigureAwait(false);
        }

        return answer;
    }

    private EngineResult<string> SchemaSnapshot(string owner)
    {
        if (Begin("GetSchemaJsonAsync", owner) is { } f)
        {
            return new EngineResult<string>(f.Status, f.Message, null);
        }

        lock (gate)
        {
            if (!schemaCache.TryGetValue(owner, out JsonElement s) || !owners.Contains(owner))
            {
                return new EngineResult<string>(EngineStatus.NotFound, "no such owner", null);
            }

            // As the engine: each setting's "value" is its current value, not the dump's.
            JsonNode node = JsonNode.Parse(s.GetRawText())!;
            if (node["settings"] is JsonArray settings)
            {
                foreach (JsonNode? item in settings)
                {
                    if (item?["key"]?.GetValue<string>() is { } key && values.TryGetValue((owner, key), out JsonElement v))
                    {
                        item["value"] = JsonNode.Parse(v.GetRawText());
                    }
                }
            }

            return new EngineResult<string>(EngineStatus.Ok, "", node.ToJsonString());
        }
    }

    public Task<EngineResult<string>> GetValueJsonAsync(string owner, string key)
    {
        if (Begin("GetValueJsonAsync", owner, key) is { } f)
        {
            return Task.FromResult(new EngineResult<string>(f.Status, f.Message, null));
        }

        lock (gate)
        {
            if (!descriptors.TryGetValue(owner, out Dictionary<string, JsonObject>? d) || !d.ContainsKey(key))
            {
                return Task.FromResult(new EngineResult<string>(EngineStatus.NotFound, "no such setting", null));
            }

            string json = values.TryGetValue((owner, key), out JsonElement v) ? v.GetRawText() : "null";
            return Task.FromResult(new EngineResult<string>(EngineStatus.Ok, "", json));
        }
    }

    public Task<EngineResult> SetValueAsync(string owner, string key, string jsonValue)
    {
        Task? g = SetValueGate;
        if (g is null)
        {
            return Task.FromResult(SetValueCore("SetValueAsync", owner, key, jsonValue));
        }

        lock (gate)
        {
            calls.Add($"SetValueAsync({owner}, {key}, {jsonValue})");
        }

        return g.ContinueWith(_ => SetValueCore(null, owner, key, jsonValue), CancellationToken.None,
            TaskContinuationOptions.ExecuteSynchronously, TaskScheduler.Default);
    }

    /// <summary>Raises <see cref="BusyChanged"/> on the calling thread.</summary>
    public void RaiseBusy(bool busy) => BusyChanged?.Invoke(busy);

    public void SetValueCoalesced(string owner, string key, string jsonValue, Action<EngineResult> done)
    {
        ArgumentNullException.ThrowIfNull(done);
        done(SetValueCore("SetValueCoalesced", owner, key, jsonValue));
    }

    public Task<EngineResult> InvokeActionAsync(string owner, string key)
    {
        if (Begin("InvokeActionAsync", owner, key) is { } f)
        {
            return Task.FromResult(f);
        }

        lock (gate)
        {
            bool isAction = descriptors.TryGetValue(owner, out Dictionary<string, JsonObject>? d) && d.TryGetValue(key, out JsonObject? s) && s["type"]?.GetValue<string>() == "action";
            return Task.FromResult(isAction ? EngineResult.Success : new EngineResult(EngineStatus.NotFound, "no such action"));
        }
    }

    public Task<EngineResult<string>> ListModulesJsonAsync()
    {
        if (Begin("ListModulesJsonAsync") is { } f)
        {
            return Task.FromResult(new EngineResult<string>(f.Status, f.Message, null));
        }

        var infos = new JsonArray();
        var names = new JsonArray();
        foreach (KeyValuePair<string, bool> kv in RadioInstanceStates)
        {
            names.Add(kv.Key);
            infos.Add(new JsonObject { ["name"] = kv.Key, ["enabled"] = kv.Value });
        }

        var arr = new JsonArray
        {
            new JsonObject { ["name"] = "radio", ["loaded"] = true, ["instances"] = names, ["instanceInfo"] = infos },
            new JsonObject { ["name"] = "rtl_sdr_source", ["loaded"] = true, ["instances"] = new JsonArray("RTL-SDR"), ["instanceInfo"] = new JsonArray(new JsonObject { ["name"] = "RTL-SDR", ["enabled"] = true }) },
        };
        lock (gate)
        {
            foreach (IGrouping<string, KeyValuePair<string, (string Module, bool Enabled)>> g in Instances.GroupBy(kv => kv.Value.Module))
            {
                var ns = new JsonArray();
                var ii = new JsonArray();
                foreach (KeyValuePair<string, (string Module, bool Enabled)> kv in g)
                {
                    ns.Add(kv.Key);
                    ii.Add(new JsonObject { ["name"] = kv.Key, ["enabled"] = kv.Value.Enabled });
                }

                arr.Add(new JsonObject { ["name"] = g.Key, ["loaded"] = true, ["instances"] = ns, ["instanceInfo"] = ii });
            }
        }
        return Task.FromResult(new EngineResult<string>(EngineStatus.Ok, "", arr.ToJsonString()));
    }

    public Task<EngineResult<IReadOnlyList<string>>> ListSourcesAsync()
    {
        if (Begin("ListSourcesAsync") is { } f)
        {
            return Task.FromResult(new EngineResult<IReadOnlyList<string>>(f.Status, f.Message, null));
        }

        return Task.FromResult(new EngineResult<IReadOnlyList<string>>(EngineStatus.Ok, "", sources.ToArray()));
    }

    public Task<EngineResult<string?>> GetSelectedSourceAsync()
    {
        if (Begin("GetSelectedSourceAsync") is { } f)
        {
            return Task.FromResult(new EngineResult<string?>(f.Status, f.Message, null));
        }

        return Task.FromResult(new EngineResult<string?>(EngineStatus.Ok, "", selectedSource));
    }

    public async Task<EngineResult> SelectSourceAsync(string name)
    {
        EngineResult? fail = Begin("SelectSourceAsync", name);
        if (SelectDelay > TimeSpan.Zero)
        {
            await Task.Delay(SelectDelay, time).ConfigureAwait(false);
        }

        if (fail is { } f)
        {
            return f;
        }

        if (!sources.Contains(name))
        {
            return new EngineResult(EngineStatus.NotFound, "no such source");
        }

        selectedSource = name;
        CenterLocked = name == "File";
        return EngineResult.Success;
    }

    public async Task<EngineResult> StartAsync()
    {
        EngineResult? fail = Begin("StartAsync");
        if (StartDelay > TimeSpan.Zero)
        {
            await Task.Delay(StartDelay, time).ConfigureAwait(false);
        }

        if (fail is { } f)
        {
            return f;
        }

        running = true;
        Emit(new EngineEvent(EngineEventType.SourceStarted, selectedSource ?? "", "{}"));
        return EngineResult.Success;
    }

    public Task<EngineResult> StopAsync()
    {
        if (Begin("StopAsync") is { } f)
        {
            return Task.FromResult(f);
        }

        running = false;
        Emit(new EngineEvent(EngineEventType.SourceStopped, selectedSource ?? "", "{}"));
        return Task.FromResult(EngineResult.Success);
    }

    public Task<EngineResult<bool>> IsRunningAsync()
    {
        if (Begin("IsRunningAsync") is { } f)
        {
            return Task.FromResult(new EngineResult<bool>(f.Status, f.Message, false));
        }

        return Task.FromResult(new EngineResult<bool>(EngineStatus.Ok, "", running));
    }

    public Task<EngineResult<(double Hz, bool Locked)>> GetCenterFrequencyAsync()
    {
        if (Begin("GetCenterFrequencyAsync") is { } f)
        {
            return Task.FromResult(new EngineResult<(double, bool)>(f.Status, f.Message, default));
        }

        return Task.FromResult(new EngineResult<(double, bool)>(EngineStatus.Ok, "", (CenterHz, CenterLocked)));
    }

    public Task<EngineResult<string>> ListVfosJsonAsync()
    {
        if (Begin("ListVfosJsonAsync") is { } f)
        {
            return Task.FromResult(new EngineResult<string>(f.Status, f.Message, null));
        }

        return Task.FromResult(new EngineResult<string>(EngineStatus.Ok, "", ListVfosJson));
    }

    /// <summary>When set, <see cref="TuneVfoAsync"/> answers only once it completes (a busy engine); complete it from the test thread.</summary>
    public Task? TuneGate { get; set; }

    public Task<EngineResult> TuneVfoAsync(string? vfo, double hz) =>
        TuneGate is { } g
            ? g.ContinueWith(_ => TuneVfoNow(vfo, hz), CancellationToken.None, TaskContinuationOptions.ExecuteSynchronously, TaskScheduler.Default).Unwrap()
            : TuneVfoNow(vfo, hz);

    /// <summary>Like zse_tune_vfo_exact: the same move without snapping to the VFO's step; recorded as <c>TuneVfoExactAsync</c>.</summary>
    public Task<EngineResult> TuneVfoExactAsync(string? vfo, double hz) => TuneVfoNow(vfo, hz, exact: true);

    private Task<EngineResult> TuneVfoNow(string? vfo, double hz, bool exact = false)
    {
        if (Begin(exact ? "TuneVfoExactAsync" : "TuneVfoAsync", vfo ?? "(selected)", hz.ToString("R", CultureInfo.InvariantCulture)) is { } f)
        {
            return Task.FromResult(f);
        }

        if (!double.IsFinite(hz))
        {
            return Task.FromResult(new EngineResult(EngineStatus.InvalidArg, "hz must be finite"));
        }

        // Like zse_tune_vfo: hz is absolute and snapped to the VFO's snap interval. Inside the band only the VFO moves;
        // outside it a free centre follows (FREQUENCY_CHANGED, VFO on the centre) and a locked centre refuses.
        var batch = new List<EngineEvent>();
        lock (gate)
        {
            JsonObject? found = null;
            foreach (JsonNode? n in vfos)
            {
                var o = (JsonObject)n!;
                if (vfo is null ? o["selected"]!.GetValue<bool>() : o["name"]!.GetValue<string>() == vfo)
                {
                    found = o;
                    break;
                }
            }

            if (found is null)
            {
                return Task.FromResult(new EngineResult(EngineStatus.NotFound, "no such VFO"));
            }

            double snap = found["snapInterval"]?.GetValue<double>() ?? 0;
            double target = snap > 0 && !exact ? Math.Round(hz / snap) * snap : hz;
            double offset = target - CenterHz;
            if (Math.Abs(offset) > EffectiveSampleRate / 2.0)
            {
                if (CenterLocked)
                {
                    return Task.FromResult(new EngineResult(EngineStatus.Rejected, "the centre is fixed and the frequency is outside the band"));
                }

                CenterHz = target;
                offset = 0;
                batch.Add(new EngineEvent(EngineEventType.FrequencyChanged, "core",
                    $"{{\"hz\":{target.ToString("R", CultureInfo.InvariantCulture)},\"locked\":false}}"));
            }

            found["offsetHz"] = offset;
            batch.Add(new EngineEvent(EngineEventType.VfoChanged, found["name"]!.GetValue<string>(), found.ToJsonString()));
        }

        if (DeferVfoEvents)
        {
            lock (gate)
            {
                deferred.AddRange(batch);
            }

            return Task.FromResult(EngineResult.Success);
        }

        EventsReceived?.Invoke(batch);
        return Task.FromResult(EngineResult.Success);
    }

    public Task<EngineResult> SetVfoOffsetAsync(string vfo, double offsetHz)
    {
        if (Begin("SetVfoOffsetAsync", vfo, offsetHz.ToString("R", CultureInfo.InvariantCulture)) is { } f)
        {
            return Task.FromResult(f);
        }

        if (!double.IsFinite(offsetHz))
        {
            return Task.FromResult(new EngineResult(EngineStatus.InvalidArg, "offset must be finite"));
        }

        EngineEvent e;
        lock (gate)
        {
            JsonObject? found = vfos.OfType<JsonObject>().FirstOrDefault(o => o["name"]!.GetValue<string>() == vfo);
            if (found is null)
            {
                return Task.FromResult(new EngineResult(EngineStatus.NotFound, "no such VFO"));
            }

            // Like zse_vfo_set_offset: clamped to the band, never retunes the centre.
            double half = EffectiveSampleRate / 2.0;
            found["offsetHz"] = Math.Clamp(offsetHz, -half, half);
            e = new EngineEvent(EngineEventType.VfoChanged, vfo, found.ToJsonString());
            if (DeferEnableEvents)
            {
                deferred.Add(e); // after the held-back enable events, in order
                return Task.FromResult(EngineResult.Success);
            }
        }

        EventsReceived?.Invoke([e]);
        return Task.FromResult(EngineResult.Success);
    }

    /// <summary>
    /// As the engine (3c receivers): a <c>radio</c> instance gets a settings owner cloned from "Radio" (its values copied),
    /// a VFO at the centre (not selected) and an enabled instanceInfo entry; MODULES_CHANGED and VFO_CHANGED follow.
    /// </summary>
    public Task<EngineResult> CreateInstanceAsync(string moduleName, string instance)
    {
        if (Begin("CreateInstanceAsync", moduleName, instance) is { } f)
        {
            return Task.FromResult(f);
        }

        var batch = new List<EngineEvent>();
        lock (gate)
        {
            if (moduleName != "radio")
            {
                return Task.FromResult(new EngineResult(EngineStatus.NotFound, "no such module"));
            }

            if (RadioInstanceStates.ContainsKey(instance) || owners.Contains(instance))
            {
                return Task.FromResult(new EngineResult(EngineStatus.Rejected, "an instance with that name exists"));
            }

            JsonNode schema = JsonNode.Parse(schemaCache["Radio"].GetRawText())!;
            schema["owner"] = instance;
            schemaCache[instance] = Json(schema.ToJsonString());
            descriptors[instance] = descriptors["Radio"].ToDictionary(kv => kv.Key, kv => (JsonObject)kv.Value.DeepClone());
            foreach (KeyValuePair<(string Owner, string Key), JsonElement> kv in values.Where(kv => kv.Key.Owner == "Radio").ToList())
            {
                values[(instance, kv.Key.Key)] = kv.Value;
            }

            owners.Add(instance);
            RadioInstanceStates[instance] = true;
            var o = new JsonObject
            {
                ["name"] = instance, ["offsetHz"] = 0.0, ["bandwidthHz"] = 200000.0, ["minBw"] = 1000.0, ["maxBw"] = 250000.0,
                ["snapInterval"] = 100000.0, ["reference"] = 1, ["bandwidthLocked"] = false, ["selected"] = false,
            };
            vfos.Add(o);
            batch.Add(new EngineEvent(EngineEventType.ModulesChanged, "", "{}"));
            batch.Add(new EngineEvent(EngineEventType.VfoChanged, instance, o.ToJsonString()));
        }

        EventsReceived?.Invoke(batch);
        return Task.FromResult(EngineResult.Success);
    }

    /// <summary>As the engine: the owner, VFO and instance go; a removed selected VFO hands the selection to the first selectable VFO left.</summary>
    public Task<EngineResult> DeleteInstanceAsync(string instance)
    {
        if (Begin("DeleteInstanceAsync", instance) is { } f)
        {
            return Task.FromResult(f);
        }

        var batch = new List<EngineEvent>();
        lock (gate)
        {
            if (!RadioInstanceStates.Remove(instance) && !Instances.Remove(instance))
            {
                return Task.FromResult(new EngineResult(EngineStatus.NotFound, "no such instance"));
            }

            owners.Remove(instance);
            schemaCache.Remove(instance);
            descriptors.Remove(instance);
            foreach ((string Owner, string Key) k in values.Keys.Where(k => k.Owner == instance).ToList())
            {
                values.Remove(k);
            }

            JsonObject? vfo = vfos.OfType<JsonObject>().FirstOrDefault(o => o["name"]!.GetValue<string>() == instance);
            bool wasSelected = vfo?["selected"]?.GetValue<bool>() == true;
            if (vfo is not null)
            {
                vfos.Remove(vfo);
                batch.Add(new EngineEvent(EngineEventType.VfoChanged, instance, $"{{\"name\":\"{instance}\",\"removed\":true}}"));
            }

            if (wasSelected && vfos.OfType<JsonObject>().FirstOrDefault(o => o["selectable"]?.GetValue<bool>() != false) is { } next)
            {
                next["selected"] = true;
                batch.Add(new EngineEvent(EngineEventType.VfoChanged, next["name"]!.GetValue<string>(), next.ToJsonString()));
            }

            batch.Add(new EngineEvent(EngineEventType.ModulesChanged, "", "{}"));
        }

        EventsReceived?.Invoke(batch);
        return Task.FromResult(EngineResult.Success);
    }

    /// <summary>As <c>zse_select_vfo</c>: the old and the new selected VFO are both sent; a decoder VFO is refused.</summary>
    public Task<EngineResult> SelectVfoAsync(string vfo)
    {
        if (Begin("SelectVfoAsync", vfo) is { } f)
        {
            return Task.FromResult(f);
        }

        var batch = new List<EngineEvent>();
        lock (gate)
        {
            JsonObject? target = vfos.OfType<JsonObject>().FirstOrDefault(o => o["name"]!.GetValue<string>() == vfo);
            if (target is null)
            {
                return Task.FromResult(new EngineResult(EngineStatus.NotFound, "no such VFO"));
            }

            if (target["selectable"]?.GetValue<bool>() == false)
            {
                return Task.FromResult(new EngineResult(EngineStatus.Rejected, "that VFO can't be selected"));
            }

            foreach (JsonObject o in vfos.OfType<JsonObject>())
            {
                bool now = ReferenceEquals(o, target);
                if (o["selected"]!.GetValue<bool>() != now)
                {
                    o["selected"] = now;
                    batch.Add(new EngineEvent(EngineEventType.VfoChanged, o["name"]!.GetValue<string>(), o.ToJsonString()));
                }
            }
        }

        EventsReceived?.Invoke(batch);
        return Task.FromResult(EngineResult.Success);
    }

    public Task<EngineResult> EnableInstanceAsync(string instance, bool enabled)
    {
        if (Begin("EnableInstanceAsync", instance, enabled ? "1" : "0") is { } f)
        {
            return Task.FromResult(f);
        }

        var batch = new List<EngineEvent>();
        lock (gate)
        {
            if (RadioInstanceStates.ContainsKey(instance))
            {
                RadioInstanceStates[instance] = enabled;
            }
            else if (instance == SignalFinderOwner && Instances.TryGetValue(instance, out (string Module, bool Enabled) sf))
            {
                // The Signal Finder has no VFO. Disabling empties its list, and the doorbell rings (I8: seq + 1).
                if (sf.Enabled == enabled)
                {
                    return Task.FromResult(EngineResult.Success); // idempotent
                }

                Instances[instance] = (sf.Module, enabled);
                if (!enabled)
                {
                    sfSignals = "[]";
                }

                sfSeq++;
                batch.Add(new EngineEvent(EngineEventType.Telemetry, SignalFinderOwner, $"{{\"key\":\"state\",\"value\":\"{(enabled ? "waiting" : "off")}\"}}"));
                batch.Add(new EngineEvent(EngineEventType.Telemetry, SignalFinderOwner, $"{{\"key\":\"seq\",\"value\":{sfSeq}}}"));
            }
            else if (Instances.TryGetValue(instance, out (string Module, bool Enabled) info))
            {
                if (info.Enabled == enabled)
                {
                    return Task.FromResult(EngineResult.Success); // idempotent (ruling B2)
                }

                Instances[instance] = (info.Module, enabled);
                JsonObject? vfo = vfos.OfType<JsonObject>().FirstOrDefault(o => o["name"]!.GetValue<string>() == instance);
                if (enabled && vfo is null)
                {
                    var o = new JsonObject
                    {
                        ["name"] = instance, ["offsetHz"] = 0, ["bandwidthHz"] = DecoderVfoBandwidth, ["minBw"] = DecoderVfoBandwidth,
                        ["maxBw"] = DecoderVfoBandwidth, ["snapInterval"] = 1, ["reference"] = 1, ["bandwidthLocked"] = true,
                        ["selected"] = false, ["selectable"] = false,
                    };
                    vfos.Add(o);
                    batch.Add(new EngineEvent(EngineEventType.VfoChanged, instance, o.ToJsonString()));
                }
                else if (!enabled && vfo is not null)
                {
                    vfos.Remove(vfo);
                    batch.Add(new EngineEvent(EngineEventType.VfoChanged, instance, $"{{\"name\":\"{instance}\",\"removed\":true}}"));
                }
            }
            else
            {
                return Task.FromResult(new EngineResult(EngineStatus.NotFound, "no such instance"));
            }
        }

        if (batch.Count > 0)
        {
            if (DeferEnableEvents)
            {
                lock (gate)
                {
                    deferred.AddRange(batch);
                }
            }
            else
            {
                EventsReceived?.Invoke(batch);
            }
        }

        return Task.FromResult(EngineResult.Success);
    }

    public async Task<EngineResult<IReadOnlyList<ModuleInstanceInfo>>> ListInstancesAsync()
    {
        EngineResult<string> json = await ListModulesJsonAsync().ConfigureAwait(false);
        if (!json.Ok)
        {
            return new EngineResult<IReadOnlyList<ModuleInstanceInfo>>(json.Status, json.Message, null);
        }

        return ModuleInstanceInfo.Parse(json.Value, out string? problem) is { } list
            ? new EngineResult<IReadOnlyList<ModuleInstanceInfo>>(EngineStatus.Ok, "", list)
            : new EngineResult<IReadOnlyList<ModuleInstanceInfo>>(EngineStatus.Internal, problem ?? "", null);
    }

    public Task<EngineResult<string>> GetTelemetryJsonAsync(string owner)
    {
        if (Begin("GetTelemetryJsonAsync", owner) is { } f)
        {
            return Task.FromResult(new EngineResult<string>(f.Status, f.Message, null));
        }

        var o = new JsonObject();
        lock (gate)
        {
            if (descriptors.TryGetValue(owner, out Dictionary<string, JsonObject>? d))
            {
                foreach (KeyValuePair<string, JsonObject> kv in d)
                {
                    if (kv.Value["readOnly"]?.GetValue<bool>() == true)
                    {
                        o[kv.Key] = telemetry.TryGetValue((owner, kv.Key), out JsonElement v) ? JsonNode.Parse(v.GetRawText()) : null;
                    }
                }
            }
        }

        return Task.FromResult(new EngineResult<string>(EngineStatus.Ok, "", o.ToJsonString()));
    }

    private static JsonElement Json(string text)
    {
        using var doc = JsonDocument.Parse(text);
        return doc.RootElement.Clone();
    }

    /// <summary>
    /// Module methods for <see cref="CallAsync"/>, keyed by (owner, method): each gets the params JSON (null = JSON
    /// null) and returns its result. An unregistered one is NotFound, as in the engine.
    /// </summary>
    public ConcurrentDictionary<(string Owner, string Method), Func<string?, EngineResult<string>>> Methods { get; } = new();

    public Task<EngineResult<string>> CallAsync(string owner, string method, string? paramsJson)
    {
        if (Begin("CallAsync", owner, method, paramsJson ?? "null") is { } f)
        {
            return Task.FromResult(new EngineResult<string>(f.Status, f.Message, null));
        }

        EngineResult<string> Run() => Methods.TryGetValue((owner, method), out Func<string?, EngineResult<string>>? m)
            ? m(paramsJson)
            : new EngineResult<string>(EngineStatus.NotFound, $"no method {owner}.{method}", null);
        return CallGate is { } g ? g.ContinueWith(_ => Run(), TaskScheduler.Default) : Task.FromResult(Run());
    }

    public const string SignalFinderOwner = "Signal Finder";

    /// <summary>The finder's doorbell (<c>seq</c>) as the fake last published it.</summary>
    public long SignalSeq
    {
        get
        {
            lock (gate)
            {
                return sfSeq;
            }
        }
    }

    /// <summary>How many times the shell asked the finder for its <c>signals</c>.</summary>
    public int SignalsCalls
    {
        get
        {
            lock (gate)
            {
                return calls.Count(c => c.StartsWith("CallAsync(Signal Finder, signals", StringComparison.Ordinal));
            }
        }
    }

    /// <summary>
    /// A scriptable Signal Finder (Phase 5a contract): an instance <c>Signal Finder</c> of module <c>signal_finder</c>, on or
    /// off, and a <c>signals</c> method that answers the list set by <see cref="SetSignals"/> (empty while it is off).
    /// </summary>
    public void ScriptSignalFinder(bool enabled = false)
    {
        lock (gate)
        {
            Instances[SignalFinderOwner] = ("signal_finder", enabled);
        }

        Methods[(SignalFinderOwner, "signals")] = _ =>
        {
            lock (gate)
            {
                bool on = Instances.TryGetValue(SignalFinderOwner, out (string Module, bool Enabled) i) && i.Enabled;
                return new EngineResult<string>(EngineStatus.Ok, "", on
                    ? $"{{\"seq\":{sfSeq},\"centerHz\":{CenterHz.ToString("R", CultureInfo.InvariantCulture)},\"sampleRate\":{EffectiveSampleRate},\"noiseFloorDb\":-92.5,\"signals\":{sfSignals}}}"
                    : $"{{\"seq\":{sfSeq},\"signals\":[]}}");
            }
        };
    }

    /// <summary>Sets the finder's list (a JSON array of signal objects) and, unless <paramref name="ring"/> is false, bumps <c>seq</c> and emits it as telemetry.</summary>
    public void SetSignals(string signalsJson, bool ring = true)
    {
        long seq;
        lock (gate)
        {
            sfSignals = signalsJson;
            seq = ring ? ++sfSeq : sfSeq;
        }

        if (ring)
        {
            Emit(new EngineEvent(EngineEventType.Telemetry, SignalFinderOwner, $"{{\"key\":\"seq\",\"value\":{seq}}}"));
        }
    }

    /// <summary>One signal of a <see cref="SetSignals"/> list.</summary>
    public static string SignalJson(uint id, double hz, double bandwidthHz, double snrDb = 30, bool active = true) =>
        $"{{\"id\":{id},\"hz\":{hz.ToString("R", CultureInfo.InvariantCulture)},\"bandwidthHz\":{bandwidthHz.ToString("R", CultureInfo.InvariantCulture)},"
        + $"\"peakDb\":-40,\"snrDb\":{snrDb.ToString("R", CultureInfo.InvariantCulture)},\"active\":{(active ? "true" : "false")},\"ageMs\":1000}}";

    /// <summary>Logs the call and returns an injected failure if one is queued for it.</summary>
    private EngineResult? Begin(string method, params string[] args)
    {
        lock (gate)
        {
            calls.Add(args.Length == 0 ? method : $"{method}({string.Join(", ", args)})");
            if (failures.TryGetValue(method, out Queue<(EngineStatus Status, string Message)>? q) && q.Count > 0)
            {
                (EngineStatus st, string msg) = q.Dequeue();
                return new EngineResult(st, msg);
            }

            return null;
        }
    }

    private EngineResult SetValueCore(string? method, string owner, string key, string jsonValue)
    {
        if (method is not null && Begin(method, owner, key, jsonValue) is { } f)
        {
            return f;
        }

        JsonElement v;
        try
        {
            v = Json(jsonValue);
        }
        catch (JsonException)
        {
            return new EngineResult(EngineStatus.TypeMismatch, "value is not valid JSON");
        }

        EngineEvent evt;
        EngineEvent[]? deferred = null;
        lock (gate)
        {
            if (!descriptors.TryGetValue(owner, out Dictionary<string, JsonObject>? d) || !d.TryGetValue(key, out JsonObject? s))
            {
                return new EngineResult(EngineStatus.NotFound, $"'{owner}'/'{key}' not found");
            }

            if (s["readOnly"]?.GetValue<bool>() == true)
            {
                return new EngineResult(EngineStatus.Rejected, $"'{owner}'/'{key}' is read-only");
            }

            // As the radio: its RDS settings exist only in WFM (visibleWhen mode=='WFM'), so they are refused in any other mode.
            if (key.StartsWith("rds", StringComparison.Ordinal) && values.TryGetValue((owner, "mode"), out JsonElement m)
                && m.ValueKind == JsonValueKind.String && m.GetString() != "WFM")
            {
                return new EngineResult(EngineStatus.Rejected, "RDS settings are only for WFM.");
            }

            string type = s["type"]!.GetValue<string>();
            switch (type)
            {
                case "bool":
                    if (v.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
                    {
                        return new EngineResult(EngineStatus.TypeMismatch, "expected a boolean");
                    }

                    break;
                case "int":
                case "float":
                case "frequency":
                    if (v.ValueKind != JsonValueKind.Number || !v.TryGetDouble(out double n) || !double.IsFinite(n))
                    {
                        return new EngineResult(EngineStatus.TypeMismatch, "expected a number");
                    }

                    if (type == "int" && n != Math.Floor(n))
                    {
                        return new EngineResult(EngineStatus.TypeMismatch, "expected an integer");
                    }

                    double min = s["min"]?.GetValue<double>() ?? 0;
                    double max = s["max"]?.GetValue<double>() ?? 0;
                    if (min < max && (n < min || n > max))
                    {
                        return new EngineResult(EngineStatus.OutOfRange, $"{n} is outside {min}..{max}");
                    }

                    break;
                case "enum":
                    if (v.ValueKind != JsonValueKind.String)
                    {
                        return new EngineResult(EngineStatus.TypeMismatch, "expected a string");
                    }

                    if (!(s["options"] as JsonArray ?? []).Any(o => o?["value"]?.GetValue<string>() == v.GetString()))
                    {
                        return new EngineResult(EngineStatus.OutOfRange, "not one of the options");
                    }

                    break;
                case "string":
                case "file":
                case "color":
                    if (v.ValueKind != JsonValueKind.String)
                    {
                        return new EngineResult(EngineStatus.TypeMismatch, "expected a string");
                    }

                    break;
                case "folder": // as the engine's folderPathProblem (the shell's FolderPath mirrors it)
                    if (v.ValueKind != JsonValueKind.String)
                    {
                        return new EngineResult(EngineStatus.TypeMismatch, "expected a string");
                    }

                    if (ZeeSDR.Shell.Settings.FolderPath.Problem(v.GetString()) is { } problem)
                    {
                        return new EngineResult(EngineStatus.OutOfRange, problem);
                    }

                    break;
                default:
                    return new EngineResult(EngineStatus.Rejected, "not settable");
            }

            values[(owner, key)] = v;
            evt = new EngineEvent(EngineEventType.SettingChanged, owner, $"{{\"key\":{JsonSerializer.Serialize(key)},\"value\":{v.GetRawText()}}}");
            if (key == "snapInterval")
            {
                foreach (JsonNode? n in vfos)
                {
                    if (n!["name"]!.GetValue<string>() == owner)
                    {
                        n["snapInterval"] = v.GetDouble();
                    }
                }
            }

            if (key is "mode" or "squelchEnabled" or "squelchMode") // the keys whose change shows or hides other rows
            {
                // The engine re-evaluates visibleWhen with the value change and sends both events together; they reach
                // the shell later, through the event pump (R17).
                var flips = new JsonObject();
                foreach (KeyValuePair<string, JsonObject> kv in d)
                {
                    string when = kv.Value["visibleWhen"]?.GetValue<string>() ?? "";
                    if (when.Contains(key, StringComparison.Ordinal))
                    {
                        flips[kv.Key] = VisibleWhen.Evaluate(when, k => values.TryGetValue((owner, k), out JsonElement x) ? x : null);
                    }
                }

                EngineEvent[] both = [evt, new EngineEvent(EngineEventType.VisibilityChanged, owner, new JsonObject { ["visible"] = flips }.ToJsonString())];
                Action<Action>? post = Post;
                if (post is not null)
                {
                    post(() => EventsReceived?.Invoke(both));
                    return EngineResult.Success;
                }

                deferred = both;
            }
        }

        EventsReceived?.Invoke(deferred ?? [evt]);
        return EngineResult.Success;
    }

    /// <summary>A minimal evaluator of the engine's <c>visibleWhen</c> grammar: <c>||</c>, <c>&amp;&amp;</c>, <c>!</c>, parentheses, <c>key=='text'</c>, <c>key!='text'</c> and bare boolean keys.</summary>
    internal static class VisibleWhen
    {
        public static bool Evaluate(string expr, Func<string, JsonElement?> value)
        {
            int i = 0;
            bool r = Or(expr, ref i, value);
            Skip(expr, ref i);
            return i == expr.Length ? r : throw new FormatException($"unexpected text at {i} in '{expr}'");
        }

        private static bool Or(string s, ref int i, Func<string, JsonElement?> value)
        {
            bool r = And(s, ref i, value);
            while (Eat(s, ref i, "||"))
            {
                r |= And(s, ref i, value);
            }

            return r;
        }

        private static bool And(string s, ref int i, Func<string, JsonElement?> value)
        {
            bool r = Atom(s, ref i, value);
            while (Eat(s, ref i, "&&"))
            {
                r &= Atom(s, ref i, value);
            }

            return r;
        }

        private static bool Atom(string s, ref int i, Func<string, JsonElement?> value)
        {
            if (Eat(s, ref i, "!"))
            {
                return !Atom(s, ref i, value);
            }

            if (Eat(s, ref i, "("))
            {
                bool r = Or(s, ref i, value);
                return Eat(s, ref i, ")") ? r : throw new FormatException($"missing ')' in '{s}'");
            }

            Skip(s, ref i);
            int start = i;
            while (i < s.Length && (char.IsLetterOrDigit(s[i]) || s[i] is '_' or '.'))
            {
                i++;
            }

            string key = s[start..i];
            JsonElement? v = value(key);
            bool negate = false;
            if (Eat(s, ref i, "==") || (negate = Eat(s, ref i, "!=")))
            {
                Skip(s, ref i);
                if (i >= s.Length || s[i] != '\'')
                {
                    throw new FormatException($"expected a quoted value in '{s}'");
                }

                int end = s.IndexOf('\'', i + 1);
                string text = s[(i + 1)..end];
                i = end + 1;
                return (v is { ValueKind: JsonValueKind.String } str && str.GetString() == text) != negate;
            }

            return v is { ValueKind: JsonValueKind.True };
        }

        private static bool Eat(string s, ref int i, string token)
        {
            Skip(s, ref i);
            if (string.CompareOrdinal(s, i, token, 0, token.Length) == 0)
            {
                i += token.Length;
                return true;
            }

            return false;
        }

        private static void Skip(string s, ref int i)
        {
            while (i < s.Length && s[i] == ' ')
            {
                i++;
            }
        }
    }
}
