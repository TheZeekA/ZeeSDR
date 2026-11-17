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
}
