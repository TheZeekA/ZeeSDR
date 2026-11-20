// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>One VFO as the engine reports it (<c>zse_list_vfos</c>). The tuned frequency is the centre plus <see cref="OffsetHz"/>.</summary>
public sealed record VfoState(string Name, double OffsetHz, double BandwidthHz, double MinBw, double MaxBw, double SnapInterval,
    int Reference, bool BandwidthLocked, bool Selected)
{
    /// <summary>False for a decoder's VFO (Phase 4a I3): it never becomes the selected VFO, here or in the engine.</summary>
    public bool Selectable { get; init; } = true;
}

/// <summary>
/// The engine's VFOs, kept from <c>zse_list_vfos</c> and <c>VFO_CHANGED</c>. The selected VFO is the one flagged
/// <c>selected</c>; when none is (the selected one was just removed), the first remaining one stands in until the engine
/// says which. Malformed JSON (untrusted) is ignored. UI thread only.
/// </summary>
public sealed class VfoTracker
{
    private const int MaxVfos = 256;

    // Insertion order is the engine's list order; it decides the stand-in when no VFO is flagged.
    private readonly List<VfoState> order = [];
    private Dictionary<string, VfoState> byName = new(StringComparer.Ordinal);

    /// <summary>The selected VFO, or null when there is none.</summary>
    public VfoState? Selected => order.Find(v => v.Selected) ?? order.Find(v => v.Selectable); // never a decoder's VFO (I3)

    /// <summary>A snapshot of every VFO by name.</summary>
    public IReadOnlyDictionary<string, VfoState> All => byName;

    /// <summary>Applies one <c>VFO_CHANGED</c> payload: a VFO object (upsert) or <c>{"name":..,"removed":true}</c>. True when anything changed.</summary>
    public bool Apply(string vfoObjectJson)
    {
        if (!TryParse(vfoObjectJson, out JsonDocument? doc))
        {
            return false;
        }

        using (doc)
        {
            JsonElement root = doc!.RootElement;
            if (root.ValueKind != JsonValueKind.Object || !root.TryGetProperty("name", out JsonElement nameEl) ||
                nameEl.ValueKind != JsonValueKind.String || nameEl.GetString() is not { Length: > 0 } name)
            {
                return false;
            }

            if (root.TryGetProperty("removed", out JsonElement removed) && removed.ValueKind == JsonValueKind.True)
            {
                int at = order.FindIndex(v => v.Name == name);
                if (at < 0)
                {
                    return false;
                }

                order.RemoveAt(at);
                Publish();
                return true;
            }

            if (!TryRead(root, out VfoState? state))
            {
                return false;
            }

            int i = order.FindIndex(v => v.Name == name);
            if (i >= 0 && order[i] == state && (!state!.Selected || order.Count(v => v.Selected) == 1))
            {
                return false;
            }

            if (i < 0 && order.Count >= MaxVfos)
            {
                return false;
            }

            if (state!.Selected)
            {
                // Only one VFO is selected: the engine flags the new one without re-sending the old one.
                for (int k = 0; k < order.Count; k++)
                {
                    if (order[k].Selected && order[k].Name != name)
                    {
                        order[k] = order[k] with { Selected = false };
                    }
                }
            }

            if (i >= 0)
            {
                order[i] = state;
            }
            else
            {
                order.Add(state);
            }

            Publish();
            return true;
        }
    }

    /// <summary>Replaces every VFO from a <c>zse_list_vfos</c> array. Malformed input keeps the current state; bad entries are skipped.</summary>
    public void Replace(string listJson)
    {
        if (!TryParse(listJson, out JsonDocument? doc))
        {
            return;
        }

        using (doc)
        {
            if (doc!.RootElement.ValueKind != JsonValueKind.Array)
            {
                return;
            }

            var next = new List<VfoState>();
            foreach (JsonElement e in doc.RootElement.EnumerateArray())
            {
                if (next.Count >= MaxVfos)
                {
                    break;
                }

                if (TryRead(e, out VfoState? s) && !next.Exists(v => v.Name == s!.Name))
                {
                    next.Add(s!);
                }
            }

            order.Clear();
            order.AddRange(next);
            Publish();
        }
    }

    private static bool TryParse(string? json, out JsonDocument? doc)
    {
        doc = null;
        if (json is null || json.Length > SchemaParser.MaxBytes)
        {
            return false;
        }

        try
        {
            doc = JsonDocument.Parse(json, new JsonDocumentOptions { MaxDepth = SchemaParser.MaxDepth });
            return true;
        }
        catch (JsonException)
        {
            return false;
        }
    }

    private static bool TryRead(JsonElement e, out VfoState? state)
    {
        state = null;
        if (e.ValueKind != JsonValueKind.Object || !e.TryGetProperty("name", out JsonElement n) || n.ValueKind != JsonValueKind.String ||
            n.GetString() is not { Length: > 0 } name)
        {
            return false;
        }

        if (!Num(e, "offsetHz", 0, out double offset) || !Num(e, "bandwidthHz", 0, out double bw) || !Num(e, "minBw", 0, out double minBw) ||
            !Num(e, "maxBw", 0, out double maxBw) || !Num(e, "snapInterval", 0, out double snap) || !Num(e, "reference", 1, out double reference) ||
            !Bool(e, "bandwidthLocked", out bool locked) || !Bool(e, "selected", out bool selected))
        {
            return false;
        }

        bool selectable = !e.TryGetProperty("selectable", out JsonElement sel) || sel.ValueKind != JsonValueKind.False; // additive field, default true
        state = new VfoState(name, offset, bw, minBw, maxBw, snap, (int)Math.Clamp(reference, 0, 2), locked, selected && selectable) { Selectable = selectable };
        return true;
    }

    /// <summary>A finite number, or <paramref name="fallback"/> when the field is missing. False for a wrong type.</summary>
    private static bool Num(JsonElement e, string key, double fallback, out double value)
    {
        value = fallback;
        if (!e.TryGetProperty(key, out JsonElement v))
        {
            return true;
        }

        return v.ValueKind == JsonValueKind.Number && v.TryGetDouble(out value) && double.IsFinite(value);
    }

    private static bool Bool(JsonElement e, string key, out bool value)
    {
        value = false;
        if (!e.TryGetProperty(key, out JsonElement v))
        {
            return true;
        }

        if (v.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
        {
            return false;
        }

        value = v.GetBoolean();
        return true;
    }

    private void Publish() => byName = order.ToDictionary(v => v.Name, StringComparer.Ordinal);
}
