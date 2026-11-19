// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Engine;

/// <summary>
/// The radio engine as the shell sees it. Every call runs on the engine worker thread, never the caller's, so none
/// of them blocks the UI. Results and events come back to the UI thread.
/// </summary>
public interface IEngineClient
{
    /// <summary>UI thread, in emission order (telemetry coalesced).</summary>
    event Action<IReadOnlyList<EngineEvent>>? EventsReceived;

    /// <summary>UI thread; true while a job runs longer than 15 s.</summary>
    event Action<bool>? BusyChanged;

    Task<EngineResult> InitAsync(string configDir, string modulesDir);

    Task<EngineResult> ShutdownAsync(TimeSpan timeout);

    Task<EngineResult<IReadOnlyList<string>>> ListOwnersAsync();

    Task<EngineResult<string>> GetSchemaJsonAsync(string owner);

    Task<EngineResult<string>> GetValueJsonAsync(string owner, string key);

    Task<EngineResult> SetValueAsync(string owner, string key, string jsonValue);

    /// <summary>Only the latest pending value per setting is sent; <paramref name="done"/> runs on the UI thread.</summary>
    void SetValueCoalesced(string owner, string key, string jsonValue, Action<EngineResult> done);

    Task<EngineResult> InvokeActionAsync(string owner, string key);

    Task<EngineResult<string>> ListModulesJsonAsync();

    Task<EngineResult<IReadOnlyList<string>>> ListSourcesAsync();

    Task<EngineResult<string?>> GetSelectedSourceAsync();

    Task<EngineResult> SelectSourceAsync(string name);

    Task<EngineResult> StartAsync();

    Task<EngineResult> StopAsync();

    Task<EngineResult<bool>> IsRunningAsync();

    Task<EngineResult<(double Hz, bool Locked)>> GetCenterFrequencyAsync();

    Task<EngineResult<string>> ListVfosJsonAsync();

    Task<EngineResult> TuneVfoAsync(string? vfo, double hz);

    Task<EngineResult<string>> GetTelemetryJsonAsync(string owner);

    /// <summary>
    /// ABI 3: runs <paramref name="method"/> on a settings owner (for example <c>Scanner</c> / <c>hits</c>) with
    /// <paramref name="paramsJson"/> (null is JSON null) and returns its JSON result. The method runs exactly once:
    /// <see cref="EngineStatus.NotFound"/> for an unknown owner or method, <see cref="EngineStatus.InvalidArg"/> for bad
    /// parameters, and the method's own errors (<see cref="EngineStatus.Rejected"/> with a sentence) otherwise.
    /// </summary>
    Task<EngineResult<string>> CallAsync(string owner, string method, string? paramsJson);
}
