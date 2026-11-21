// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Engine;

namespace ZeeSDR.Shell.Settings;

/// <summary>What a <see cref="SettingsCatalog"/> change touched.</summary>
public enum SettingsChangeKind { OwnerReplaced, OwnerRemoved, Values, Visibility, Telemetry }

/// <summary>A change to the catalog: its kind, the owner, and the keys involved (all keys for an owner replace or removal).</summary>
public sealed record SettingsCatalogChange(SettingsChangeKind Kind, string Owner, IReadOnlyList<string> Keys);

/// <summary>
/// The shell's mirror of every settings owner: descriptors, values and telemetry (kept separately), updated in place
/// from engine events. Owners come and go (for example <c>sink.Radio.Audio</c> exists only while the stream's sink is
/// "Audio"). UI thread only.
/// </summary>
public sealed class SettingsCatalog
{
    private static readonly JsonElement NullValue = ParseConstant("null");

    private readonly Dictionary<string, OwnerState> owners = new(StringComparer.Ordinal);
    private readonly Dictionary<string, long> revisions = new(StringComparer.Ordinal);

    /// <summary>
    /// Counts the values and visibility flips the engine's events have changed for <paramref name="owner"/>. A schema read
    /// that started at one revision and ends at another may be older than an event applied meanwhile: the reply and the
    /// event travel different ways, so the reply can be the late one, and replacing the owner with it would undo that event.
    /// </summary>
    public long RevisionOf(string owner) => revisions.TryGetValue(owner, out long r) ? r : 0;

    private void Bump(string owner) => revisions[owner] = RevisionOf(owner) + 1;

    /// <summary>Raised after every change, on the UI thread, once the catalog is consistent.</summary>
    public event Action<SettingsCatalogChange>? Changed;

    /// <summary>Receives a line for each event that was refused (unknown owner or key, malformed payload).</summary>
    public Action<string>? Log { get; set; }

    /// <summary>A snapshot of the owner names.</summary>
    public IReadOnlyCollection<string> Owners => owners.Keys.ToArray();

    public bool TryGet(SettingId id, out SettingDescriptor d)
    {
        if (owners.TryGetValue(id.Owner, out OwnerState? o) && o.ByKey.TryGetValue(id.Key, out SettingDescriptor? found))
        {
            d = found;
            return true;
        }

        d = null!;
        return false;
    }

    /// <summary>The owner's descriptors in schema order (empty for an unknown owner).</summary>
    public IReadOnlyList<SettingDescriptor> SettingsOf(string owner) =>
        owners.TryGetValue(owner, out OwnerState? o) ? o.Ordered : [];

    /// <summary>The current value: <c>Undefined</c> for an unknown setting, <c>Null</c> for a known one without a value (action, readout).</summary>
    public JsonElement ValueOf(SettingId id)
    {
        if (!owners.TryGetValue(id.Owner, out OwnerState? o) || !o.ByKey.ContainsKey(id.Key))
        {
            return default;
        }

        return o.Values.TryGetValue(id.Key, out JsonElement v) ? v : NullValue;
    }

    /// <summary>The live readout: <c>Null</c> when unavailable or unknown.</summary>
    public JsonElement TelemetryOf(SettingId id) =>
        owners.TryGetValue(id.Owner, out OwnerState? o) && o.Telemetry.TryGetValue(id.Key, out JsonElement v) ? v : NullValue;

    public void ReplaceOwner(ParsedSchema s)
    {
        ArgumentNullException.ThrowIfNull(s);
        ReplaceOwner(s.Owner, s.Settings, s.Values);
    }

    /// <summary>
    /// Adds or replaces an owner. If its descriptors and values are deep-equal to the current ones, nothing happens and
    /// nothing is raised. Otherwise readouts of keys that still exist carry over until new ones arrive.
    /// </summary>
    public void ReplaceOwner(string owner, IReadOnlyList<SettingDescriptor> d, IReadOnlyDictionary<string, JsonElement> values)
    {
        ArgumentNullException.ThrowIfNull(owner);
        ArgumentNullException.ThrowIfNull(d);
        ArgumentNullException.ThrowIfNull(values);
        var seen = new HashSet<string>(StringComparer.Ordinal);
        var state = new OwnerState(d.Where(x => seen.Add(x.Id.Key)).ToArray());
        foreach (KeyValuePair<string, JsonElement> kv in values)
        {
            if (state.ByKey.ContainsKey(kv.Key))
            {
                state.Values[kv.Key] = kv.Value.Clone();
            }
        }

        if (owners.TryGetValue(owner, out OwnerState? old))
        {
            if (SameContent(old, state))
            {
                return; // nothing a view could show differs: no rebuild, and readouts stay as they are
            }

            // Readouts carry over until the new ones arrive, so a rebuild does not blink them.
            foreach (KeyValuePair<string, JsonElement> kv in old.Telemetry)
            {
                if (state.ByKey.ContainsKey(kv.Key))
                {
                    state.Telemetry[kv.Key] = kv.Value;
                }
            }
        }

        owners[owner] = state;
        Raise(new SettingsCatalogChange(SettingsChangeKind.OwnerReplaced, owner, state.Ordered.Select(x => x.Id.Key).ToArray()));
    }

    public void RemoveOwner(string owner)
    {
        if (owners.Remove(owner))
        {
            Raise(new SettingsCatalogChange(SettingsChangeKind.OwnerRemoved, owner, []));
        }
    }

    /// <summary>Stores a value (cloned) for a known setting and raises <see cref="Changed"/>, even if the value is unchanged. False if unknown.</summary>
    public bool SetValue(SettingId id, JsonElement v)
    {
        if (!owners.TryGetValue(id.Owner, out OwnerState? o) || !o.ByKey.ContainsKey(id.Key))
        {
            return false;
        }

        o.Values[id.Key] = v.Clone();
        Bump(id.Owner);
        Raise(new SettingsCatalogChange(SettingsChangeKind.Values, id.Owner, [id.Key]));
        return true;
    }

    /// <summary>Stores a readout (cloned) for a known setting and raises <see cref="Changed"/>. False if unknown.</summary>
    public bool SetTelemetry(SettingId id, JsonElement v)
    {
        if (!owners.TryGetValue(id.Owner, out OwnerState? o) || !o.ByKey.ContainsKey(id.Key))
        {
            return false;
        }

        o.Telemetry[id.Key] = v.ValueKind == JsonValueKind.Undefined ? NullValue : v.Clone();
        Raise(new SettingsCatalogChange(SettingsChangeKind.Telemetry, id.Owner, [id.Key]));
        return true;
    }

    /// <summary>Applies visibility flips: only the named, known keys change. Raises one event listing the keys that exist.</summary>
    public void SetVisibility(string owner, IReadOnlyDictionary<string, bool> flips)
    {
        ArgumentNullException.ThrowIfNull(flips);
        if (!owners.TryGetValue(owner, out OwnerState? o))
        {
            return;
        }

        var keys = new List<string>();
        SettingDescriptor[]? ordered = null;
        foreach (KeyValuePair<string, bool> kv in flips)
        {
            if (o.ByKey.TryGetValue(kv.Key, out SettingDescriptor? d))
            {
                SettingDescriptor updated = d with { Visible = kv.Value };
                o.ByKey[kv.Key] = updated;
                ordered ??= (SettingDescriptor[])o.Ordered.Clone();
                ordered[o.IndexOf[kv.Key]] = updated;
                keys.Add(kv.Key);
            }
        }

        if (ordered is not null)
        {
            o.Ordered = ordered; // copy on write: lists handed out earlier stay stable
        }

        if (keys.Count > 0)
        {
            Bump(owner);
            Raise(new SettingsCatalogChange(SettingsChangeKind.Visibility, owner, keys));
        }
    }

    /// <summary>
    /// Applies a SettingChanged, VisibilityChanged or Telemetry event. False (logged, nothing changed) for an unknown
    /// owner or key, a malformed payload, or any other event type.
    /// </summary>
    public bool Apply(EngineEvent e)
    {
        ArgumentNullException.ThrowIfNull(e);
        switch (e.Type)
        {
            case EngineEventType.SettingChanged:
            case EngineEventType.VisibilityChanged:
            case EngineEventType.Telemetry:
                break;
            default:
                return false;
        }

        if (!owners.ContainsKey(e.Owner))
        {
            Refuse(e, "unknown owner");
            return false;
        }

        JsonDocument doc;
        try
        {
            doc = JsonDocument.Parse(e.PayloadJson, new JsonDocumentOptions { MaxDepth = SchemaParser.MaxDepth });
        }
        catch (JsonException)
        {
            Refuse(e, "payload is not valid JSON");
            return false;
        }

        using (doc)
        {
            JsonElement root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object)
            {
                Refuse(e, "payload is not an object");
                return false;
            }

            return e.Type switch
            {
                EngineEventType.SettingChanged => ApplyValue(e, root, telemetry: false),
                EngineEventType.Telemetry => ApplyValue(e, root, telemetry: true),
                _ => ApplyVisibility(e, root),
            };
        }
    }

    private static bool SameContent(OwnerState a, OwnerState b)
    {
        if (a.Ordered.Length != b.Ordered.Length || a.Values.Count != b.Values.Count)
        {
            return false;
        }

        for (int i = 0; i < a.Ordered.Length; i++)
        {
            if (!SameDescriptor(a.Ordered[i], b.Ordered[i]))
            {
                return false;
            }
        }

        foreach (KeyValuePair<string, JsonElement> kv in a.Values)
        {
            if (!b.Values.TryGetValue(kv.Key, out JsonElement other) || !SameJson(kv.Value, other))
            {
                return false;
            }
        }

        return true;
    }

    private static bool SameDescriptor(SettingDescriptor x, SettingDescriptor y) =>
        x.Id == y.Id && x.Group == y.Group && x.Label == y.Label && x.Unit == y.Unit && x.Type == y.Type &&
        x.RawType == y.RawType && x.Min.Equals(y.Min) && x.Max.Equals(y.Max) && x.Step.Equals(y.Step) &&
        x.Tier == y.Tier && x.VisibleWhen == y.VisibleWhen && x.Visible == y.Visible && x.ReadOnly == y.ReadOnly &&
        x.Help == y.Help && SameJson(x.Default, y.Default) && x.Related.SequenceEqual(y.Related) &&
        x.FileExtensions.SequenceEqual(y.FileExtensions) && x.Options.SequenceEqual(y.Options);

    private static bool SameJson(JsonElement a, JsonElement b) =>
        a.ValueKind == b.ValueKind && (a.ValueKind == JsonValueKind.Undefined || JsonElement.DeepEquals(a, b));

    private void Raise(SettingsCatalogChange change)
    {
        Action<SettingsCatalogChange>? handlers = Changed;
        if (handlers is null)
        {
            return;
        }

        foreach (Delegate d in handlers.GetInvocationList())
        {
            try
            {
                ((Action<SettingsCatalogChange>)d)(change);
            }
#pragma warning disable CA1031 // One faulty subscriber must not break the others or abort a resync.
            catch (Exception ex)
#pragma warning restore CA1031
            {
                Log?.Invoke($"settings: a change handler threw ({change.Kind} {change.Owner}): {ex.Message}");
            }
        }
    }

    private static JsonElement ParseConstant(string json)
    {
        using var doc = JsonDocument.Parse(json);
        return doc.RootElement.Clone();
    }

    private bool ApplyValue(EngineEvent e, JsonElement root, bool telemetry)
    {
        if (!root.TryGetProperty("key", out JsonElement keyEl) || keyEl.ValueKind != JsonValueKind.String ||
            !root.TryGetProperty("value", out JsonElement value))
        {
            Refuse(e, "payload has no key or value");
            return false;
        }

        var id = new SettingId(e.Owner, keyEl.GetString()!);
        if (!TryGet(id, out _))
        {
            Refuse(e, $"unknown key '{id.Key}'");
            return false;
        }

        return telemetry ? SetTelemetry(id, value) : SetValue(id, value);
    }

    private bool ApplyVisibility(EngineEvent e, JsonElement root)
    {
        if (!root.TryGetProperty("visible", out JsonElement vis) || vis.ValueKind != JsonValueKind.Object)
        {
            Refuse(e, "payload has no 'visible' object");
            return false;
        }

        var flips = new Dictionary<string, bool>(StringComparer.Ordinal);
        foreach (JsonProperty p in vis.EnumerateObject())
        {
            if (p.Value.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
            {
                Refuse(e, $"visibility of '{p.Name}' is not a boolean");
                return false;
            }

            flips[p.Name] = p.Value.GetBoolean();
        }

        SetVisibility(e.Owner, flips);
        return true;
    }

    private void Refuse(EngineEvent e, string why)
    {
        // Telemetry for something the catalog doesn't show is routine (VFOs come and go); don't log each one.
        if (e.Type != EngineEventType.Telemetry)
        {
            Log?.Invoke($"settings: ignored {e.Type} for '{e.Owner}': {why}");
        }
    }

    private sealed class OwnerState
    {
        public OwnerState(SettingDescriptor[] ordered)
        {
            Ordered = ordered;
            for (int i = 0; i < ordered.Length; i++)
            {
                ByKey[ordered[i].Id.Key] = ordered[i];
                IndexOf[ordered[i].Id.Key] = i;
            }
        }

        public SettingDescriptor[] Ordered { get; set; }

        public Dictionary<string, SettingDescriptor> ByKey { get; } = new(StringComparer.Ordinal);

        public Dictionary<string, int> IndexOf { get; } = new(StringComparer.Ordinal);

        public Dictionary<string, JsonElement> Values { get; } = new(StringComparer.Ordinal);

        public Dictionary<string, JsonElement> Telemetry { get; } = new(StringComparer.Ordinal);
    }
}
