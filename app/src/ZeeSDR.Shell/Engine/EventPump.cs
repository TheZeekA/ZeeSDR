// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text;
using System.Text.Json;

namespace ZeeSDR.Shell.Engine;

/// <summary>
/// Moves engine events to the UI thread in batches. <see cref="Enqueue"/> may be called from any thread (the engine
/// dispatcher thread, in the app). At most one <see cref="IUiDispatcher.Post"/> is outstanding at any time: the posted
/// drain hands up to <c>maxBatch</c> events to <c>deliver</c> on the UI thread and posts itself again if more remain,
/// so an event flood never queues thousands of dispatcher items.
///
/// Telemetry is coalesced while it waits: a <see cref="EngineEventType.Telemetry"/> event whose <c>(Owner, key)</c>
/// matches one not yet delivered replaces that one's payload, keeping its position (position of the first, value of
/// the last). Every other event is delivered unchanged, in order.
/// </summary>
public sealed class EventPump
{
    private readonly IUiDispatcher ui;
    private readonly Action<IReadOnlyList<EngineEvent>> deliver;
    private readonly int maxBatch;
    private readonly object gate = new();
    private readonly LinkedList<Slot> pending = new();
    private readonly Dictionary<(string Owner, string Key), Slot> telemetry = [];
    private readonly Action drain;
    private bool posted;

    public EventPump(IUiDispatcher ui, Action<IReadOnlyList<EngineEvent>> deliver, int maxBatch = 512)
    {
        ArgumentNullException.ThrowIfNull(ui);
        ArgumentNullException.ThrowIfNull(deliver);
        ArgumentOutOfRangeException.ThrowIfNegativeOrZero(maxBatch);
        this.ui = ui;
        this.deliver = deliver;
        this.maxBatch = maxBatch;
        drain = Drain;
    }

    /// <summary>Queues <paramref name="e"/> for the UI thread. Thread-safe and non-blocking (never waits on the UI).</summary>
    public void Enqueue(EngineEvent e)
    {
        ArgumentNullException.ThrowIfNull(e);
        string? key = e.Type == EngineEventType.Telemetry ? TelemetryKey(e.PayloadJson) : null;
        lock (gate)
        {
            if (key is not null && telemetry.TryGetValue((e.Owner, key), out Slot? slot))
            {
                slot.Event = e;
                return;
            }

            var added = new Slot(e, key);
            pending.AddLast(added);
            if (key is not null)
            {
                telemetry[(e.Owner, key)] = added;
            }

            if (posted)
            {
                return;
            }

            posted = true;
        }

        PostDrain();
    }

    private void PostDrain()
    {
        bool ok;
        try
        {
            ok = ui.Post(drain);
        }
        catch (InvalidOperationException)
        {
            ok = false;
        }

        if (!ok)
        {
            // The UI dispatcher has shut down: nothing can be delivered, so drop what waits (bounded memory). A later
            // Enqueue tries again.
            lock (gate)
            {
                pending.Clear();
                telemetry.Clear();
                posted = false;
            }
        }
    }

    // UI thread: one batch per post.
    private void Drain()
    {
        var batch = new List<EngineEvent>(Math.Min(maxBatch, 64));
        bool more;
        lock (gate)
        {
            while (batch.Count < maxBatch && pending.First is { } node)
            {
                pending.RemoveFirst();
                Slot slot = node.Value;
                if (slot.Key is not null)
                {
                    telemetry.Remove((slot.Event.Owner, slot.Key));
                }

                batch.Add(slot.Event);
            }

            more = pending.Count > 0;
            posted = more;
        }

        try
        {
            if (batch.Count > 0)
            {
                deliver(batch);
            }
        }
        finally
        {
            if (more)
            {
                PostDrain();
            }
        }
    }

    // The "key" of a telemetry payload ({"owner": .., "key": .., "value": ..}); null when malformed (never merged).
    private static string? TelemetryKey(string payloadJson)
    {
        try
        {
            var reader = new Utf8JsonReader(Encoding.UTF8.GetBytes(payloadJson));
            if (!reader.Read() || reader.TokenType != JsonTokenType.StartObject)
            {
                return null;
            }

            while (reader.Read() && reader.TokenType == JsonTokenType.PropertyName)
            {
                bool isKey = reader.ValueTextEquals("key"u8);
                if (!reader.Read())
                {
                    return null;
                }

                if (isKey)
                {
                    return reader.TokenType == JsonTokenType.String ? reader.GetString() : null;
                }

                reader.Skip();
            }

            return null;
        }
        catch (JsonException)
        {
            return null;
        }
    }

    private sealed class Slot(EngineEvent e, string? key)
    {
        public EngineEvent Event { get; set; } = e;

        public string? Key { get; } = key;
    }
}
