// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text.Json;
using System.Text.Json.Nodes;
using ZeeSDR.Shell.Engine;

namespace ZeeSDR.Shell.Tests.Fakes;

/// <summary>
/// An in-memory engine for tests, loaded from <c>Fixtures/schema-v2.json</c> (the engine's own schema dump). Calls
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
    private bool running;
    private JsonArray vfos;

    public FakeEngine(TimeProvider? timeProvider = null)
    {
        time = timeProvider ?? TimeProvider.System;
        using var doc = JsonDocument.Parse(File.ReadAllBytes(Path.Combine(AppContext.BaseDirectory, "Fixtures", "schema-v2.json")));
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

    /// <summary>When set, <see cref="SetValueAsync"/> applies its value (and echoes it) only after this task completes.</summary>
    public Task? SetValueGate { get; set; }

    public TimeSpan SelectDelay { get; set; }

    public double CenterHz { get; set; } = 100_000_000;

    public bool CenterLocked { get; set; }

    public int EffectiveSampleRate { get; set; } = 1_024_000;

    /// <summary>When set, <see cref="ListOwnersAsync"/> completes only after this task does.</summary>
    public Task? ListOwnersGate { get; set; }

    /// <summary>Owners returned by <see cref="ListOwnersAsync"/>; mutate to simulate owners appearing and disappearing.</summary>
    public List<string> Owners => owners;

    /// <summary>Instances of the module "radio" and whether each is enabled.</summary>
    public Dictionary<string, bool> RadioInstanceStates { get; } = new() { ["Radio"] = true };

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

    public Task<EngineResult<string>> GetSchemaJsonAsync(string owner)
    {
        if (Begin("GetSchemaJsonAsync", owner) is { } f)
        {
            return Task.FromResult(new EngineResult<string>(f.Status, f.Message, null));
        }

        lock (gate)
        {
            if (!schemaCache.TryGetValue(owner, out JsonElement s) || !owners.Contains(owner))
            {
                return Task.FromResult(new EngineResult<string>(EngineStatus.NotFound, "no such owner", null));
            }

            return Task.FromResult(new EngineResult<string>(EngineStatus.Ok, "", s.GetRawText()));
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

    public Task<EngineResult> TuneVfoAsync(string? vfo, double hz)
    {
        if (Begin("TuneVfoAsync", vfo ?? "(selected)", hz.ToString("R", CultureInfo.InvariantCulture)) is { } f)
        {
            return Task.FromResult(f);
        }

        if (!double.IsFinite(hz))
        {
            return Task.FromResult(new EngineResult(EngineStatus.InvalidArg, "hz must be finite"));
        }

        lock (gate)
        {
            foreach (JsonNode? n in vfos)
            {
                var o = (JsonObject)n!;
                if (vfo is null ? o["selected"]!.GetValue<bool>() : o["name"]!.GetValue<string>() == vfo)
                {
                    o["offsetHz"] = hz;
                    EventsReceived?.Invoke([new EngineEvent(EngineEventType.VfoChanged, o["name"]!.GetValue<string>(), o.ToJsonString())]);
                    return Task.FromResult(EngineResult.Success);
                }
            }
        }

        return Task.FromResult(new EngineResult(EngineStatus.NotFound, "no such VFO"));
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
                default:
                    return new EngineResult(EngineStatus.Rejected, "not settable");
            }

            values[(owner, key)] = v;
            evt = new EngineEvent(EngineEventType.SettingChanged, owner, $"{{\"key\":{JsonSerializer.Serialize(key)},\"value\":{v.GetRawText()}}}");
        }

        EventsReceived?.Invoke([evt]);
        return EngineResult.Success;
    }
}
