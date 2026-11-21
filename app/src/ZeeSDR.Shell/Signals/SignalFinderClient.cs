// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text.Json;
using ZeeSDR.Shell.Engine;

namespace ZeeSDR.Shell.Signals;

/// <summary>
/// Reads the Signal Finder's list (Phase 5a Task 10), copying the round and "ring again" logic of
/// <c>DecoderOutputClient</c>. A fetch round (the <c>signals</c> method) starts on:
/// <list type="bullet">
/// <item>a changed, non-null <c>seq</c> telemetry value (the doorbell; a null one is ignored);</item>
/// <item>SOURCE_STARTED, SOURCE_STOPPED and MODULES_CHANGED;</item>
/// <item>a 2 s backstop poll while the finder is enabled.</item>
/// </list>
/// A ring during a round sets "ring again" (one lock guards both), so at most one round runs and none is lost.
/// <see cref="Updated"/> is raised on the UI thread. The log gets counts and errors only, never a frequency.
/// </summary>
public sealed class SignalFinderClient : IDisposable
{
    public static readonly TimeSpan BackstopPoll = TimeSpan.FromSeconds(2);

    private readonly IEngineClient engine;
    private readonly IUiDispatcher ui;
    private readonly Action<string> log;
    private readonly TimeProvider time;
    private readonly CancellationTokenSource cts = new();
    private readonly object gate = new();
    private bool running;
    private bool ringAgain;
    private bool disposed;
    private bool enabled;
    private long lastSeq = long.MinValue;
    private int lastLoggedCount = -1;
    private ITimer? backstop;

    public SignalFinderClient(IEngineClient engine, IUiDispatcher ui, Action<string> log, TimeProvider? time = null)
    {
        this.engine = engine ?? throw new ArgumentNullException(nameof(engine));
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        this.log = log ?? throw new ArgumentNullException(nameof(log));
        this.time = time ?? TimeProvider.System;
    }

    /// <summary>A new list was read (UI thread).</summary>
    public event Action<SignalSnapshot>? Updated;

    /// <summary>The finder was turned on or off, by anyone (UI thread).</summary>
    public event Action<bool>? EnabledChanged;

    /// <summary>Whether the instance is on, as last read or set.</summary>
    public bool IsEnabled
    {
        get
        {
            lock (gate)
            {
                return enabled;
            }
        }
    }

    /// <summary>Whether the engine has a Signal Finder instance at all (a module list was read and named it).</summary>
    public bool Available { get; private set; }

    /// <summary>How many fetch rounds have run (tests).</summary>
    public int Rounds { get; private set; }

    /// <summary>Test seam: runs in the gap between a round's end and the "ring again" check.</summary>
    internal Action? RoundEndedForTest { get; set; }

    /// <summary>Turns the finder on or off (<c>zse_enable_instance</c>). Nothing is sent until this is called.</summary>
    public async Task<EngineResult> SetEnabledAsync(bool on)
    {
        EngineResult r = await engine.EnableInstanceAsync(SignalProtocol.Owner, on).ConfigureAwait(true);
        if (r.Ok)
        {
            SetEnabled(on);
        }
        else
        {
            log($"signal finder: turning it {(on ? "on" : "off")} failed ({r.Status})");
        }

        return r;
    }

    /// <summary>Reads whether the instance exists and is on (a read only); a round follows when it is on.</summary>
    public async Task RefreshAsync()
    {
        EngineResult<IReadOnlyList<ModuleInstanceInfo>> r = await engine.ListInstancesAsync().ConfigureAwait(true);
        if (disposed || !r.Ok || r.Value is null)
        {
            return;
        }

        ModuleInstanceInfo? info = r.Value.FirstOrDefault(i => string.Equals(i.Instance, SignalProtocol.Owner, StringComparison.Ordinal));
        Available = info is not null;
        SetEnabled(info?.Enabled == true);
    }

    /// <summary>A telemetry update of the finder (UI thread): <c>seq</c> rings the doorbell, <c>state</c> says on or off.</summary>
    public void OnTelemetry(string key, JsonElement value)
    {
        switch (key)
        {
            case "seq":
                if (value.ValueKind == JsonValueKind.Number && value.TryGetInt64(out long seq) && seq != lastSeq)
                {
                    lastSeq = seq;
                    Ring();
                }

                break; // a null seq is ignored
            case "state":
                if (value.ValueKind == JsonValueKind.String)
                {
                    SetEnabled(value.GetString() != "off");
                }

                break;
        }
    }

    /// <summary>The source started or stopped, or modules changed: a round runs (and the instance state is read again on a module change).</summary>
    public void OnEngineEvent(EngineEventType type)
    {
        if (type == EngineEventType.ModulesChanged)
        {
            _ = RefreshAsync();
        }

        if (type is EngineEventType.SourceStopped or EngineEventType.SourceStarted or EngineEventType.ModulesChanged)
        {
            Ring();
        }
    }

    /// <summary>Starts a fetch round now, when the finder is on.</summary>
    public void Ring()
    {
        lock (gate)
        {
            if (disposed || !enabled)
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

    private void SetEnabled(bool on)
    {
        bool changed;
        lock (gate)
        {
            if (disposed)
            {
                return;
            }

            changed = enabled != on;
            enabled = on;
            if (on && backstop is null)
            {
                backstop = time.CreateTimer(_ => Ring(), null, BackstopPoll, BackstopPoll);
            }
            else if (!on && backstop is not null)
            {
                backstop.Dispose();
                backstop = null;
            }
        }

        if (!changed)
        {
            return;
        }

        EnabledChanged?.Invoke(on);
        if (on)
        {
            Ring();
        }
        else
        {
            Raise(new SignalSnapshot(lastSeq == long.MinValue ? 0 : lastSeq, 0, 0, null, [])); // off: the list empties at once
        }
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
                log($"signal finder: fetch failed: {e.GetType().Name}");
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
        EngineResult<string> r = await engine.CallAsync(SignalProtocol.Owner, "signals", "{}").ConfigureAwait(false);
        ct.ThrowIfCancellationRequested();
        if (!r.Ok || r.Value is null)
        {
            log($"signal finder: signals failed ({r.Status})");
            return;
        }

        if (!SignalProtocol.TryParse(r.Value, out SignalSnapshot snapshot, out int dropped))
        {
            log("signal finder: reply dropped (not the expected shape)");
            return;
        }

        lock (gate)
        {
            if (!enabled || disposed)
            {
                return; // turned off meanwhile: the empty list was already raised
            }
        }

        if (snapshot.Signals.Count != lastLoggedCount || dropped > 0)
        {
            lastLoggedCount = snapshot.Signals.Count;
            log("signal finder: " + snapshot.Signals.Count.ToString(CultureInfo.InvariantCulture) + " signals"
                + (dropped > 0 ? ", " + dropped.ToString(CultureInfo.InvariantCulture) + " dropped" : ""));
        }

        Raise(snapshot);
    }

    private void Raise(SignalSnapshot s) => ui.Post(() =>
    {
        if (!disposed)
        {
            Updated?.Invoke(s);
        }
    });
}
