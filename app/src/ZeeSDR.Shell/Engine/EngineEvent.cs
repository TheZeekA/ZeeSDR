// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Engine;

/// <summary>Mirror of <c>zse_event_type</c> (numbers pinned by the engine ABI).</summary>
public enum EngineEventType
{
    SettingChanged = 1,
    SchemaChanged,
    SourceStarted,
    SourceStopped,
    DeviceLost,
    Overload,
    SampleRateChanged,
    VfoChanged,
    FftRingChanged,
    Log,
    EventsDropped,
    Telemetry = 12,
    VisibilityChanged = 13,
    FrequencyChanged = 14,
    ViewChanged = 15,
    ModulesChanged = 16,
}

/// <summary>One engine event, with its owner and JSON payload copied out of the native callback.</summary>
public sealed record EngineEvent(EngineEventType Type, string Owner, string PayloadJson);
