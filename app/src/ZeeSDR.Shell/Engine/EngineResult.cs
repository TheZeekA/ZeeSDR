// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Engine;

/// <summary>
/// The engine's <c>zse_status</c> (same numbers, 0..10) plus shell-only results: <see cref="Unavailable"/> (no engine,
/// or it is shutting down) and <see cref="Timeout"/> (the engine did not stop in time).
/// </summary>
public enum EngineStatus
{
    Ok = 0,
    NotInitialized,
    AlreadyInitialized,
    NotFound,
    InvalidArg,
    TypeMismatch,
    OutOfRange,
    Rejected,
    BufferTooSmall,
    Device,
    Internal,
    Unavailable = 100,
    Timeout = 101,
}

/// <summary>The outcome of an engine call: a status and the engine's message ("" on success).</summary>
public readonly record struct EngineResult(EngineStatus Status, string Message)
{
    public bool Ok => Status == EngineStatus.Ok;

    public static EngineResult Success => new(EngineStatus.Ok, "");
}

/// <summary>The outcome of an engine call that returns a value (<c>default</c> unless <see cref="Ok"/>).</summary>
public readonly record struct EngineResult<T>(EngineStatus Status, string Message, T? Value)
{
    public bool Ok => Status == EngineStatus.Ok;
}
