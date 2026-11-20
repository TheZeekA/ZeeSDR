// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text.Json;
using ZeeSDR.Native.Interop;
using ZeeSDR.Shell.Engine;

namespace ZeeSDR.Native.Engine;

/// <summary>
/// The engine (zeesdr_core.dll) behind <see cref="IEngineClient"/>. The engine is a process singleton, so only one
/// host per process may call <see cref="InitAsync"/>.
///
/// Threading:
/// <list type="bullet">
/// <item>Every <c>zse_*</c> call runs on <see cref="Worker"/> (one MTA thread), including <c>zse_init</c>,
/// <c>zse_stop</c> and <c>zse_shutdown</c>, so objects with thread affinity (RtAudio's COM objects) are created and
/// destroyed on one thread. The exceptions are <c>zse_set_event_callback</c> (set by <see cref="InitAsync"/> on the
/// caller, cleared by the shutdown thread) and <c>zse_abi_version</c>, which the header allows on any thread.</item>
/// <item>Engine events arrive on the engine dispatcher thread. The strings are copied, the taps
/// (<see cref="AddTap"/>) run there synchronously, then the event goes to the <see cref="EventPump"/>, which raises
/// <see cref="EventsReceived"/> on the UI thread.</item>
/// <item>Results complete off the worker thread; <see cref="SetValueCoalesced"/>'s callback and
/// <see cref="BusyChanged"/> are posted to the UI dispatcher.</item>
/// </list>
///
/// Shutdown (<see cref="ShutdownAsync"/>) runs on its own thread and is bounded. If a <c>zse_*</c> call is stuck the
/// result is <see cref="EngineStatus.Timeout"/> and the callback and its GCHandle are deliberately left in place: a
/// stuck call may still raise events, so nothing it can reach is freed. The app must then end the process with
/// <see cref="ProcessExit.Terminate"/> (plan P5) rather than unload anything.
/// </summary>
public sealed unsafe class EngineHost : IEngineClient
{
    private readonly IUiDispatcher ui;
    private readonly EventPump pump;
    private readonly Action? finalJobForTest;
    private readonly object tapLock = new();
    private readonly object stateLock = new();
    private TapRegistration[] taps = [];
    private Task<EngineResult>? shutdownTask;
    private GCHandle self;
    private bool callbackSet;
    private int initCalled;
    private volatile bool initialised;
    private volatile bool stopping;
    private volatile Action<string> log = static s => Trace.WriteLine("ZeeSDR engine: " + s);

    public EngineHost(IUiDispatcher ui, TimeProvider? time = null)
        : this(ui, time, null)
    {
    }

    /// <summary>Test seam: <paramref name="finalJobForTest"/> replaces <c>zse_stop</c> + <c>zse_shutdown</c>.</summary>
    internal EngineHost(IUiDispatcher ui, TimeProvider? time, Action? finalJobForTest)
    {
        ArgumentNullException.ThrowIfNull(ui);
        this.ui = ui;
        this.finalJobForTest = finalJobForTest;
        pump = new EventPump(ui, batch => EventsReceived?.Invoke(batch));
        Worker = new EngineWorker(time: time) { Log = SafeLog };
        Worker.Busy += busy => PostToUi(() => BusyChanged?.Invoke(busy));
    }

    /// <inheritdoc/>
    public event Action<IReadOnlyList<EngineEvent>>? EventsReceived;

    /// <inheritdoc/>
    public event Action<bool>? BusyChanged;

    /// <summary>The engine worker thread (the renderer host posts view changes to it).</summary>
    public EngineWorker Worker { get; }

    /// <summary>True once <c>zse_init</c> has succeeded. Thread-safe.</summary>
    public bool IsInitialised => initialised;

    /// <summary>True once <see cref="ShutdownAsync"/> has begun. Thread-safe.</summary>
    public bool IsStopping => stopping;

    /// <summary>Where failures are reported (a throwing tap, a failed view). Any thread; must not block.</summary>
    public Action<string> Log
    {
        get => log;
        set => log = value ?? throw new ArgumentNullException(nameof(value));
    }

    internal int TapCountForTest
    {
        get
        {
            lock (tapLock)
            {
                return taps.Length;
            }
        }
    }

    /// <summary>
    /// Adds a tap: it runs synchronously on the engine dispatcher thread for every event, before the event pump, under
    /// the tap lock. It must not block, and an exception it throws is caught and logged. Disposing the returned
    /// registration removes it; Dispose takes the tap lock, so once it returns the tap is not running and never runs
    /// again. Never dispose it from inside a tap.
    /// </summary>
    public IDisposable AddTap(Action<EngineEvent> onDispatcherThread)
    {
        ArgumentNullException.ThrowIfNull(onDispatcherThread);
        var reg = new TapRegistration(this, onDispatcherThread);
        lock (tapLock)
        {
            taps = [.. taps, reg];
        }

        return reg;
    }

    /// <inheritdoc/>
    public Task<EngineResult> InitAsync(string configDir, string modulesDir)
    {
        ArgumentNullException.ThrowIfNull(configDir);
        ArgumentNullException.ThrowIfNull(modulesDir);
        if (Interlocked.Exchange(ref initCalled, 1) != 0)
        {
            return Task.FromResult(new EngineResult(EngineStatus.AlreadyInitialized,
                "the radio engine has already been started in this session"));
        }

        lock (stateLock)
        {
            if (shutdownTask is not null)
            {
                return Task.FromResult(new EngineResult(EngineStatus.Unavailable, EngineWorker.StoppingMessage));
            }

            // Before zse_init, or its start-up events (schemas, warnings) would be dropped. Allowed on any thread.
            self = GCHandle.Alloc(this);
            ZseStatus st = ZseApi.zse_set_event_callback(EngineCallbacks.OnEventPointer, (void*)GCHandle.ToIntPtr(self));
            if (st != ZseStatus.Ok)
            {
                self.Free();
                return Task.FromResult(new EngineResult((EngineStatus)st, NativeJson.LastZseError()));
            }

            callbackSet = true;
        }

        return Run(() =>
        {
            ZseStatus st = ZseApi.zse_init(configDir, modulesDir);
            if (st == ZseStatus.Ok)
            {
                initialised = true;
            }

            return st;
        });
    }

    /// <summary>
    /// Returns at once; the task completes from a dedicated shutdown thread, which sets <see cref="IsStopping"/>,
    /// stops the worker (it finishes its current job, then runs <c>zse_stop</c> + <c>zse_shutdown</c>), clears the
    /// event callback and frees the GCHandle. If the worker does not end within <paramref name="timeout"/> the result
    /// is <see cref="EngineStatus.Timeout"/> and the callback and handle stay in place (see the class remarks).
    /// Later calls return the same task.
    /// </summary>
    public Task<EngineResult> ShutdownAsync(TimeSpan timeout)
    {
        lock (stateLock)
        {
            if (shutdownTask is not null)
            {
                return shutdownTask;
            }

            var tcs = new TaskCompletionSource<EngineResult>(TaskCreationOptions.RunContinuationsAsynchronously);
            shutdownTask = tcs.Task;
            var thread = new Thread(() => ShutdownThread(timeout, tcs))
            {
                IsBackground = true,
                Name = "ZeeSDR engine shutdown",
            };
            thread.Start();
            return tcs.Task;
        }
    }

    /// <inheritdoc/>
    public Task<EngineResult<IReadOnlyList<string>>> ListOwnersAsync() =>
        RunJson((byte* b, nuint c, out nuint n) => (int)ZseApi.zse_list_owners(b, c, out n), ParseStringArray);

    /// <inheritdoc/>
    public Task<EngineResult<string>> GetSchemaJsonAsync(string owner)
    {
        ArgumentNullException.ThrowIfNull(owner);
        return RunJson((byte* b, nuint c, out nuint n) => (int)ZseApi.zse_get_schema(owner, b, c, out n), s => s);
    }

    /// <inheritdoc/>
    public Task<EngineResult<string>> GetValueJsonAsync(string owner, string key)
    {
        ArgumentNullException.ThrowIfNull(owner);
        ArgumentNullException.ThrowIfNull(key);
        return RunJson((byte* b, nuint c, out nuint n) => (int)ZseApi.zse_get_value(owner, key, b, c, out n), s => s);
    }

    /// <inheritdoc/>
    public Task<EngineResult> SetValueAsync(string owner, string key, string jsonValue)
    {
        ArgumentNullException.ThrowIfNull(owner);
        ArgumentNullException.ThrowIfNull(key);
        ArgumentNullException.ThrowIfNull(jsonValue);
        return Run(() => ZseApi.zse_set_value(owner, key, jsonValue));
    }

    /// <inheritdoc/>
    public void SetValueCoalesced(string owner, string key, string jsonValue, Action<EngineResult> done)
    {
        ArgumentNullException.ThrowIfNull(done);
        Worker.PostSetValue(owner, key, jsonValue,
            (st, msg) => PostToUi(() => done(new EngineResult((EngineStatus)st, msg))));
    }

    /// <inheritdoc/>
    public Task<EngineResult> InvokeActionAsync(string owner, string key)
    {
        ArgumentNullException.ThrowIfNull(owner);
        ArgumentNullException.ThrowIfNull(key);
        return Run(() => ZseApi.zse_invoke_action(owner, key));
    }

    /// <inheritdoc/>
    public Task<EngineResult<string>> ListModulesJsonAsync() =>
        RunJson((byte* b, nuint c, out nuint n) => (int)ZseApi.zse_list_modules(b, c, out n), s => s);

    /// <inheritdoc/>
    public Task<EngineResult<IReadOnlyList<string>>> ListSourcesAsync() =>
        RunJson((byte* b, nuint c, out nuint n) => (int)ZseApi.zse_list_sources(b, c, out n), ParseStringArray);

    /// <inheritdoc/>
    public Task<EngineResult<string?>> GetSelectedSourceAsync() =>
        RunJson((byte* b, nuint c, out nuint n) => (int)ZseApi.zse_get_selected_source(b, c, out n), ParseStringOrNull);

    /// <inheritdoc/>
    public Task<EngineResult> SelectSourceAsync(string name)
    {
        ArgumentNullException.ThrowIfNull(name);
        return Run(() => ZseApi.zse_select_source(name));
    }

    /// <inheritdoc/>
    public Task<EngineResult> StartAsync() => Run(ZseApi.zse_start);

    /// <inheritdoc/>
    public Task<EngineResult> StopAsync() => Run(ZseApi.zse_stop);

    /// <inheritdoc/>
    public Task<EngineResult<bool>> IsRunningAsync() => Run(() =>
    {
        ZseStatus st = ZseApi.zse_is_running(out int running);
        return (st, running != 0);
    });

    /// <inheritdoc/>
    public Task<EngineResult<(double Hz, bool Locked)>> GetCenterFrequencyAsync() => Run(() =>
    {
        ZseStatus st = ZseApi.zse_get_center_frequency(out double hz, out int locked);
        return (st, (hz, locked != 0));
    });

    /// <inheritdoc/>
    public Task<EngineResult<string>> ListVfosJsonAsync() =>
        RunJson((byte* b, nuint c, out nuint n) => (int)ZseApi.zse_list_vfos(b, c, out n), s => s);

    /// <inheritdoc/>
    public Task<EngineResult> TuneVfoAsync(string? vfo, double hz) => Run(() => ZseApi.zse_tune_vfo(vfo, hz));

    /// <summary>As <see cref="TuneVfoAsync"/> without snapping to the VFO's step (<c>zse_tune_vfo_exact</c>, engine ABI 3): a double-click lands where it was made.</summary>
    public Task<EngineResult> TuneVfoExactAsync(string? vfo, double hz) => Run(() => ZseApi.zse_tune_vfo_exact(vfo, hz));

    /// <inheritdoc/>
    public Task<EngineResult> SetVfoOffsetAsync(string vfo, double offsetHz)
    {
        ArgumentNullException.ThrowIfNull(vfo);
        return Run(() => ZseApi.zse_vfo_set_offset(vfo, offsetHz));
    }

    /// <inheritdoc/>
    public Task<EngineResult> CreateInstanceAsync(string moduleName, string instance)
    {
        ArgumentNullException.ThrowIfNull(moduleName);
        ArgumentNullException.ThrowIfNull(instance);
        return Run(() => ZseApi.zse_create_instance(moduleName, instance));
    }

    /// <inheritdoc/>
    public Task<EngineResult> DeleteInstanceAsync(string instance)
    {
        ArgumentNullException.ThrowIfNull(instance);
        return Run(() => ZseApi.zse_delete_instance(instance));
    }

    /// <inheritdoc/>
    public Task<EngineResult> SelectVfoAsync(string vfo)
    {
        ArgumentNullException.ThrowIfNull(vfo);
        return Run(() => ZseApi.zse_select_vfo(vfo));
    }

    /// <inheritdoc/>
    public Task<EngineResult> EnableInstanceAsync(string instance, bool enabled)
    {
        ArgumentNullException.ThrowIfNull(instance);
        return Run(() => ZseApi.zse_enable_instance(instance, enabled ? 1 : 0));
    }

    /// <inheritdoc/>
    public Task<EngineResult<IReadOnlyList<ModuleInstanceInfo>>> ListInstancesAsync() =>
        ListModulesJsonAsync().ContinueWith(
            t =>
            {
                EngineResult<string> json = t.Result;
                if (!json.Ok)
                {
                    return new EngineResult<IReadOnlyList<ModuleInstanceInfo>>(json.Status, json.Message, null);
                }

                return ModuleInstanceInfo.Parse(json.Value, out string? problem) is { } list
                    ? new EngineResult<IReadOnlyList<ModuleInstanceInfo>>(EngineStatus.Ok, "", list)
                    : new EngineResult<IReadOnlyList<ModuleInstanceInfo>>(EngineStatus.Internal, problem ?? "", null);
            },
            CancellationToken.None, TaskContinuationOptions.ExecuteSynchronously, TaskScheduler.Default);

    /// <inheritdoc/>
    public Task<EngineResult<string>> GetTelemetryJsonAsync(string owner)
    {
        ArgumentNullException.ThrowIfNull(owner);
        return RunJson((byte* b, nuint c, out nuint n) => (int)ZseApi.zse_get_telemetry(owner, b, c, out n), s => s);
    }

    /// <summary>The first result buffer of <see cref="CallAsync"/> (tests shrink it to reach the BUFFER_TOO_SMALL path).</summary>
    internal static int CallInitialCapacity { get; set; } = 4096;

    /// <inheritdoc/>
    /// <remarks>
    /// Not the generic <see cref="NativeJson.Fetch"/> retry: zse_call runs the method before it reports
    /// BUFFER_TOO_SMALL, so it is called once and the kept result is read with zse_last_call_result (the usual buffer
    /// protocol, on the same worker thread, before any other zse_call).
    /// </remarks>
    public Task<EngineResult<string>> CallAsync(string owner, string method, string? paramsJson)
    {
        ArgumentNullException.ThrowIfNull(owner);
        ArgumentNullException.ThrowIfNull(method);
        return Run(() => CallOnce(ZseApi.zse_call, (byte* b, nuint c, out nuint n) => (int)ZseApi.zse_last_call_result(b, c, out n),
            owner, method, paramsJson, CallInitialCapacity));
    }

    /// <summary>The shape of <c>zse_call</c> (a seam: the tests count how often the method runs).</summary>
    internal delegate ZseStatus CallFn(string owner, string method, string? paramsJson, byte* buf, nuint cap, out nuint needed);

    /// <summary>
    /// Runs <paramref name="call"/> exactly once; on BUFFER_TOO_SMALL reads the kept result with
    /// <paramref name="lastResult"/> (the usual buffer protocol). Engine worker thread.
    /// </summary>
    internal static (ZseStatus Status, string Value) CallOnce(CallFn call, FetchFn lastResult, string owner, string method, string? paramsJson, int capacity)
    {
        byte[] buffer = new byte[Math.Max(1, capacity)];
        ZseStatus st;
        fixed (byte* p = buffer)
        {
            st = call(owner, method, paramsJson, p, (nuint)buffer.Length, out _);
        }

        if (st == ZseStatus.Ok)
        {
            int len = Array.IndexOf(buffer, (byte)0);
            return (st, System.Text.Encoding.UTF8.GetString(buffer, 0, len < 0 ? buffer.Length : len));
        }

        if (st != ZseStatus.BufferTooSmall)
        {
            return (st, "");
        }

        int kept = NativeJson.Fetch(lastResult, out string json);
        return ((ZseStatus)kept, json);
    }

    // Engine dispatcher thread (EngineCallbacks.OnEvent).
    internal void OnEngineEvent(EngineEvent e)
    {
        lock (tapLock)
        {
            foreach (TapRegistration reg in taps)
            {
                try
                {
                    reg.Tap(e);
                }
#pragma warning disable CA1031 // A tap's failure is logged; the other taps and the pump still get the event.
                catch (Exception ex)
#pragma warning restore CA1031
                {
                    SafeLog($"an engine event tap threw on {e.Type} from '{e.Owner}': {ex.Message}");
                }
            }
        }

        try
        {
            pump.Enqueue(e);
        }
#pragma warning disable CA1031 // Never throw back into the callback.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            SafeLog("queueing an engine event failed: " + ex.Message);
        }
    }

    private void ShutdownThread(TimeSpan timeout, TaskCompletionSource<EngineResult> tcs)
    {
        try
        {
            stopping = true;
            EngineResult outcome = EngineResult.Success;
            bool engineStarted = Volatile.Read(ref initCalled) != 0;
            Action finalJob = finalJobForTest ?? (() =>
            {
                if (!engineStarted)
                {
                    return;
                }

                Call(ZseApi.zse_stop);
                EngineResult r = Call(ZseApi.zse_shutdown);
                if (!r.Ok && r.Status != EngineStatus.NotInitialized)
                {
                    outcome = r;
                }
            });

            if (!Worker.Stop(finalJob, timeout))
            {
                SafeLog($"the engine did not stop within {timeout.TotalSeconds:0.#} s");
                tcs.TrySetResult(new EngineResult(EngineStatus.Timeout,
                    $"The radio engine did not stop within {timeout.TotalSeconds:0.#} s."));
                return;
            }

            lock (stateLock)
            {
                if (callbackSet)
                {
                    // Returns only after any in-flight callback has finished, so the handle can then be freed.
                    ZseApi.zse_set_event_callback(null, null);
                    callbackSet = false;
                }

                if (self.IsAllocated)
                {
                    self.Free();
                }
            }

            tcs.TrySetResult(outcome);
        }
#pragma warning disable CA1031 // Reported through the task.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            tcs.TrySetResult(new EngineResult(EngineStatus.Internal, ex.Message));
        }
    }

    // Every zse_* call except zse_set_event_callback and zse_abi_version goes through here, on the worker. The engine's
    // message is read right after the call, on the same thread (it is thread-local).
    private EngineResult Call(Func<ZseStatus> call)
    {
        Debug.Assert(Worker.IsWorkerThread, "zse_* called off the engine worker thread");
        ZseStatus st = call();
        return new EngineResult((EngineStatus)st, st == ZseStatus.Ok ? "" : NativeJson.LastZseError());
    }

    private EngineResult<T> Call<T>(Func<(ZseStatus Status, T Value)> call)
    {
        Debug.Assert(Worker.IsWorkerThread, "zse_* called off the engine worker thread");
        (ZseStatus st, T value) = call();
        return st == ZseStatus.Ok
            ? new EngineResult<T>(EngineStatus.Ok, "", value)
            : new EngineResult<T>((EngineStatus)st, NativeJson.LastZseError(), default);
    }

    private Task<EngineResult> Run(Func<ZseStatus> call) => EngineTasks.Complete(Worker.Invoke(() => Call(call)));

    private Task<EngineResult<T>> Run<T>(Func<(ZseStatus Status, T Value)> call) =>
        EngineTasks.Complete(Worker.Invoke(() => Call(call)));

    private Task<EngineResult<T>> RunJson<T>(FetchFn fetch, Func<string, T> parse) =>
        EngineTasks.Complete(Worker.Invoke(() =>
        {
            EngineResult<string> raw = Call(() =>
            {
                int st = NativeJson.Fetch(fetch, out string json);
                return ((ZseStatus)st, json);
            });
            if (!raw.Ok)
            {
                return new EngineResult<T>(raw.Status, raw.Message, default);
            }

            try
            {
                return new EngineResult<T>(EngineStatus.Ok, "", parse(raw.Value!));
            }
            catch (JsonException ex)
            {
                return new EngineResult<T>(EngineStatus.Internal, "the engine returned malformed JSON: " + ex.Message, default);
            }
            catch (InvalidOperationException ex)
            {
                return new EngineResult<T>(EngineStatus.Internal, "the engine returned unexpected JSON: " + ex.Message, default);
            }
        }));

    private static IReadOnlyList<string> ParseStringArray(string json)
    {
        using var doc = JsonDocument.Parse(json);
        var list = new List<string>();
        foreach (JsonElement e in doc.RootElement.EnumerateArray())
        {
            if (e.ValueKind == JsonValueKind.String)
            {
                list.Add(e.GetString()!);
            }
        }

        return list;
    }

    private static string? ParseStringOrNull(string json)
    {
        using var doc = JsonDocument.Parse(json);
        return doc.RootElement.ValueKind == JsonValueKind.String ? doc.RootElement.GetString() : null;
    }

    private void PostToUi(Action action)
    {
        try
        {
            ui.Post(action);
        }
#pragma warning disable CA1031 // A dispatcher that has gone away must not break the worker.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            SafeLog("posting to the UI thread failed: " + ex.Message);
        }
    }

    private void SafeLog(string message)
    {
        try
        {
            log(message);
        }
#pragma warning disable CA1031 // Logging must never throw into the engine's threads.
        catch (Exception)
#pragma warning restore CA1031
        {
        }
    }

    private void RemoveTap(TapRegistration reg)
    {
        lock (tapLock)
        {
            int i = Array.IndexOf(taps, reg);
            if (i >= 0)
            {
                taps = [.. taps.AsSpan(0, i), .. taps.AsSpan(i + 1)];
            }
        }
    }

    private sealed class TapRegistration(EngineHost host, Action<EngineEvent> tap) : IDisposable
    {
        public Action<EngineEvent> Tap { get; } = tap;

        public void Dispose() => host.RemoveTap(this);
    }
}

/// <summary>Turns a worker job into a result: cancelled (engine stopping) is Unavailable, an exception is Internal.</summary>
internal static class EngineTasks
{
    public static async Task<EngineResult> Complete(Task<EngineResult> job)
    {
        try
        {
            return await job.ConfigureAwait(false);
        }
        catch (OperationCanceledException)
        {
            return new EngineResult(EngineStatus.Unavailable, EngineWorker.StoppingMessage);
        }
#pragma warning disable CA1031 // Every failure becomes a result; callers never see an exception.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            return new EngineResult(EngineStatus.Internal, ex.Message);
        }
    }

    public static async Task<EngineResult<T>> Complete<T>(Task<EngineResult<T>> job)
    {
        try
        {
            return await job.ConfigureAwait(false);
        }
        catch (OperationCanceledException)
        {
            return new EngineResult<T>(EngineStatus.Unavailable, EngineWorker.StoppingMessage, default);
        }
#pragma warning disable CA1031 // Every failure becomes a result; callers never see an exception.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            return new EngineResult<T>(EngineStatus.Internal, ex.Message, default);
        }
    }
}
