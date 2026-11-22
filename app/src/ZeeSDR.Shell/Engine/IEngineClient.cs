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

    /// <summary>As <see cref="TuneVfoAsync"/> without snapping to the VFO's step (<c>zse_tune_vfo_exact</c>): a Doppler correction lands where it was computed.</summary>
    Task<EngineResult> TuneVfoExactAsync(string? vfo, double hz);

    /// <summary>
    /// Phase 4a (ruling I1): moves <paramref name="vfo"/> to <paramref name="offsetHz"/> from the centre frequency
    /// (<c>zse_vfo_set_offset</c>). Never retunes the centre, unlike <see cref="TuneVfoAsync"/>.
    /// </summary>
    Task<EngineResult> SetVfoOffsetAsync(string vfo, double offsetHz);

    /// <summary>Creates an instance of <paramref name="moduleName"/> named <paramref name="instance"/> (<c>zse_create_instance</c>; a receiver is module <c>radio</c>).</summary>
    Task<EngineResult> CreateInstanceAsync(string moduleName, string instance);

    /// <summary>Deletes a module instance (<c>zse_delete_instance</c>).</summary>
    Task<EngineResult> DeleteInstanceAsync(string instance);

    /// <summary>Selects a VFO (<c>zse_select_vfo</c>, ABI 3): the engine flags it <c>selected</c> in VFO_CHANGED.</summary>
    Task<EngineResult> SelectVfoAsync(string vfo);

    /// <summary>Turns a module instance on or off (<c>zse_enable_instance</c>).</summary>
    Task<EngineResult> EnableInstanceAsync(string instance, bool enabled);

    /// <summary>Every module instance with its on/off state (the <c>instanceInfo</c> of <c>zse_list_modules</c>).</summary>
    Task<EngineResult<IReadOnlyList<ModuleInstanceInfo>>> ListInstancesAsync();

    Task<EngineResult<string>> GetTelemetryJsonAsync(string owner);

    /// <summary>
    /// ABI 3: runs <paramref name="method"/> on a settings owner (for example <c>Scanner</c> / <c>hits</c>) with
    /// <paramref name="paramsJson"/> (null is JSON null) and returns its JSON result. The method runs exactly once:
    /// <see cref="EngineStatus.NotFound"/> for an unknown owner or method, <see cref="EngineStatus.InvalidArg"/> for bad
    /// parameters, and the method's own errors (<see cref="EngineStatus.Rejected"/> with a sentence) otherwise.
    /// </summary>
    Task<EngineResult<string>> CallAsync(string owner, string method, string? paramsJson);
}
