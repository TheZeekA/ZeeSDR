// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text.Json;
using ZeeSDR.Shell.Engine;

namespace ZeeSDR.Shell.Decoders;

/// <summary>
/// Reads one decoder's output over protocol 1 (Phase 4a Task 6, ruling B3).
/// <list type="bullet">
/// <item><see cref="StartAsync"/> asks <c>describe</c>; a decoder that doesn't speak protocol 1 gives false.</item>
/// <item>The <c>outSeq</c> doorbell (a null one is ignored), <see cref="OnEngineEvent"/> for SOURCE_STOPPED,
/// SOURCE_STARTED and MODULES_CHANGED, and a 2 s backstop poll each start one fetch round. A ring during a round sets
/// "ring again" (one lock guards both), so at most one round runs and none is lost.</item>
/// <item>A round reads each table and log view from its last seq (up to 5 pages of 500) and each image view from its
/// height (up to 8 chunks). A new generation raises <see cref="ViewReset"/> before the new data.</item>
/// <item>Events are raised on the UI thread. <see cref="Dispose"/> cancels and returns at once.</item>
/// </list>
/// The log gets owner, view id, counts and errors only, never a cell's text (pager privacy, P4).
/// </summary>
public sealed class DecoderOutputClient : IDisposable
{
    public const int PageSize = 500;
    public const int MaxPages = 5;
    public const int MaxImageChunks = 8;
    public static readonly TimeSpan BackstopPoll = TimeSpan.FromSeconds(2);

    private readonly IEngineClient engine;
    private readonly IUiDispatcher ui;
    private readonly Action<string> log;
    private readonly TimeProvider time;
    private readonly CancellationTokenSource cts = new();
    private readonly object gate = new();
    private readonly Dictionary<string, (long Generation, long LastSeq)> rowState = new(StringComparer.Ordinal);
    private readonly Dictionary<string, (long Generation, int Height)> imageState = new(StringComparer.Ordinal);
    private bool running;
    private bool ringAgain;
    private bool disposed;
    private long lastOutSeq = long.MinValue;
    private ITimer? backstop;

    public DecoderOutputClient(IEngineClient engine, string owner, IUiDispatcher ui, Action<string> log, TimeProvider? time = null)
    {
        this.engine = engine ?? throw new ArgumentNullException(nameof(engine));
        Owner = owner ?? throw new ArgumentNullException(nameof(owner));
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        this.log = log ?? throw new ArgumentNullException(nameof(log));
        this.time = time ?? TimeProvider.System;
    }

    public string Owner { get; }

    public DecoderDescription? Description { get; private set; }

    public DecoderState State { get; private set; }

    public string? Status { get; private set; }

    /// <summary>Test seam: runs in the gap between a round's end and the "ring again" check.</summary>
    internal Action? RoundEndedForTest { get; set; }

    /// <summary>How many fetch rounds have run (tests).</summary>
    public int Rounds { get; private set; }

    /// <summary>State or status changed (UI thread).</summary>
    public event Action? StateChanged;

    /// <summary>New rows of a table or log view, oldest first; the flag is true when rows were dropped before they were read.</summary>
    public event Action<DecoderView, RowBatch, bool>? RowsArrived;

    public event Action<DecoderView, ImageChunk>? ImageArrived;

    /// <summary>A view started a new generation (cleared, or a new picture): drop what it shows.</summary>
    public event Action<DecoderView>? ViewReset;

    /// <summary>Reads <c>describe</c>, then fetches once and starts the 2 s backstop poll. False when the owner doesn't speak protocol 1.</summary>
    public async Task<bool> StartAsync(CancellationToken ct)
    {
        EngineResult<string> r = await engine.CallAsync(Owner, "describe", "{}").ConfigureAwait(false);
        if (disposed || ct.IsCancellationRequested)
        {
            return false;
        }

        if (!r.Ok || r.Value is null || DecoderProtocol.ParseDescription(r.Value) is not { } d)
        {
            log($"decoder {Owner}: describe failed ({r.Status})");
            return false;
        }

        if (d.Protocol != 1)
        {
            log($"decoder {Owner}: speaks protocol {d.Protocol.ToString(CultureInfo.InvariantCulture)}, not 1");
            return false;
        }

        lock (gate)
        {
            if (disposed)
            {
                return false; // disposed while describe ran: no timer (review M-1)
            }

            Description = d;
            backstop = time.CreateTimer(_ => Ring(), null, BackstopPoll, BackstopPoll);
        }

        Ring();
        return true;
    }

    /// <summary>A telemetry update of this decoder: <c>outSeq</c> rings the doorbell; <c>state</c> and <c>status</c> update the properties. UI thread.</summary>
    public void OnTelemetry(string key, JsonElement value)
    {
        switch (key)
        {
            case "outSeq":
                if (value.ValueKind == JsonValueKind.Number && value.TryGetInt64(out long seq) && seq != lastOutSeq)
                {
                    lastOutSeq = seq;
                    Ring();
                }

                break; // a null outSeq is ignored (B3)
            case "state":
                State = DecoderProtocol.ParseState(value.ValueKind == JsonValueKind.String ? value.GetString() : null);
                StateChanged?.Invoke();
                break;
            case "status":
                Status = value.ValueKind == JsonValueKind.String ? DecoderText.Clean(value.GetString(), 200) : null;
                StateChanged?.Invoke();
                break;
        }
    }

    /// <summary>The source stopped or started, or modules changed: the last rows may be waiting (B3), so a round runs.</summary>
    public void OnEngineEvent(EngineEventType type)
    {
        if (type is EngineEventType.SourceStopped or EngineEventType.SourceStarted or EngineEventType.ModulesChanged)
        {
            Ring();
        }
    }

    /// <summary>Asks the decoder to clear one view, or all.</summary>
    public Task ClearAsync(string? viewId) =>
        engine.CallAsync(Owner, "clear", viewId is null ? "{}" : "{\"view\":" + JsonSerializer.Serialize(viewId, DecoderJson.Default.String) + "}");

    /// <summary>Starts a fetch round now (as the doorbell does).</summary>
    public void Ring()
    {
        lock (gate)
        {
            if (disposed || Description is null)
            {
                return;
            }

            if (running)
            {
                ringAgain = true;
                return;
            }

            running = true;
        }

        _ = Task.Run(RoundsAsync);
    }

    /// <summary>
    /// One last fetch round that is complete when this returns: waits for a round that is running, runs one more, and waits
    /// until what it raised has been delivered on the UI thread. Gives up after <paramref name="timeout"/>. Used when a
    /// decoder turns off, so rows the module flushed on the way out are not lost.
    /// </summary>
    public async Task DrainAsync(TimeSpan timeout)
    {
        lock (gate)
        {
            if (disposed || Description is null)
            {
                return;
            }
        }

        long start = time.GetTimestamp();
        Ring();
        while (true)
        {
            lock (gate)
            {
                if (!running || disposed)
                {
                    break;
                }
            }

            if (time.GetElapsedTime(start) > timeout)
            {
                return;
            }

            await Task.Delay(5).ConfigureAwait(true);
        }

        var delivered = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        ui.Post(() => delivered.TrySetResult());
        await Task.WhenAny(delivered.Task, Task.Delay(timeout)).ConfigureAwait(true);
    }

    public void Dispose()
    {
        lock (gate)
        {
            if (disposed)
            {
                return;
            }

            disposed = true;
        }

        backstop?.Dispose();
        cts.Cancel();
    }

    private async Task RoundsAsync()
    {
        while (true)
        {
            lock (gate)
            {
                ringAgain = false;
            }

            try
            {
                await RoundAsync(cts.Token).ConfigureAwait(false);
            }
            catch (OperationCanceledException)
            {
            }
#pragma warning disable CA1031 // A failed round is logged; the next doorbell tries again.
            catch (Exception e)
#pragma warning restore CA1031
            {
                log($"decoder {Owner}: fetch failed: {e.GetType().Name}");
            }

            RoundEndedForTest?.Invoke();
            lock (gate)
            {
                if (!ringAgain || disposed)
                {
                    running = false;
                    return;
                }
            }
        }
    }

    private async Task RoundAsync(CancellationToken ct)
    {
        Rounds++;
        foreach (DecoderView v in Description!.Views)
        {
            ct.ThrowIfCancellationRequested();
            if (v.Kind is DecoderViewKind.Table or DecoderViewKind.Log)
            {
                await FetchRowsAsync(v, ct).ConfigureAwait(false);
            }
            else if (v.Kind == DecoderViewKind.Image)
            {
                await FetchImageAsync(v, ct).ConfigureAwait(false);
            }
        }
    }

    private async Task FetchRowsAsync(DecoderView v, CancellationToken ct)
    {
        for (int page = 0; page < MaxPages; page++)
        {
            (long generation, long since) = rowState.TryGetValue(v.Id, out var s) ? s : (-1, 0);
            string p = "{\"view\":" + JsonSerializer.Serialize(v.Id, DecoderJson.Default.String) + ",\"sinceSeq\":"
                + since.ToString(CultureInfo.InvariantCulture) + ",\"max\":" + PageSize.ToString(CultureInfo.InvariantCulture) + "}";
            EngineResult<string> r = await engine.CallAsync(Owner, "rows", p).ConfigureAwait(false);
            ct.ThrowIfCancellationRequested();
            if (!r.Ok || r.Value is null)
            {
                log($"decoder {Owner}: rows of {v.Id} failed ({r.Status})");
                return;
            }

            if (DecoderProtocol.ParseRows(r.Value, v, since) is not { } batch)
            {
                log($"decoder {Owner}: rows of {v.Id} dropped (not protocol 1)");
                return;
            }

            if (generation >= 0 && batch.Generation != generation)
            {
                rowState[v.Id] = (batch.Generation, 0); // a new generation: read it from the start
                Raise(() => ViewReset?.Invoke(v));
                continue;
            }

            bool gap = batch.FirstSeq > since + 1;
            long last = batch.Rows.Count > 0 ? batch.Rows[^1].Seq : since;
            rowState[v.Id] = (batch.Generation, Math.Max(since, last));
            if (batch.Rows.Count > 0 || gap)
            {
                Raise(() => RowsArrived?.Invoke(v, batch, gap));
            }

            if (batch.Rows.Count < PageSize)
            {
                return;
            }
        }
    }

    private async Task FetchImageAsync(DecoderView v, CancellationToken ct)
    {
        for (int chunk = 0; chunk < MaxImageChunks; chunk++)
        {
            (long generation, int from) = imageState.TryGetValue(v.Id, out var s) ? s : (-1, 0);
            string p = "{\"view\":" + JsonSerializer.Serialize(v.Id, DecoderJson.Default.String) + ",\"fromRow\":"
                + from.ToString(CultureInfo.InvariantCulture) + "}";
            EngineResult<string> r = await engine.CallAsync(Owner, "image", p).ConfigureAwait(false);
            ct.ThrowIfCancellationRequested();
            if (!r.Ok || r.Value is null)
            {
                log($"decoder {Owner}: image of {v.Id} failed ({r.Status})");
                return;
            }

            if (DecoderProtocol.ParseImage(r.Value, v) is not { } c)
            {
                log($"decoder {Owner}: image of {v.Id} dropped (not protocol 1)");
                return;
            }

            if (generation >= 0 && c.Generation != generation)
            {
                imageState[v.Id] = (c.Generation, 0);
                Raise(() => ViewReset?.Invoke(v));
                continue;
            }

            if (c.RowCount == 0)
            {
                imageState[v.Id] = (c.Generation, from);
                return;
            }

            imageState[v.Id] = (c.Generation, from + c.RowCount);
            Raise(() => ImageArrived?.Invoke(v, c));
        }
    }

    private void Raise(Action a) => ui.Post(() =>
    {
        if (!disposed)
        {
            a();
        }
    });
}

/// <summary>Source-generated JSON for the decoder client's parameters.</summary>
[System.Text.Json.Serialization.JsonSerializable(typeof(string))]
internal sealed partial class DecoderJson : System.Text.Json.Serialization.JsonSerializerContext;
