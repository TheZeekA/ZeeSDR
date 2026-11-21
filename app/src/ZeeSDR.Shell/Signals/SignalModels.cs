// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Signals;

/// <summary>One signal the Signal Finder published (Phase 5a, Shared contracts). Every field is re-validated by <see cref="SignalProtocol"/>.</summary>
public sealed record DetectedSignal(uint Id, double Hz, double BandwidthHz, float PeakDb, float SnrDb, bool Active, long AgeMs);

/// <summary>A published list: the doorbell <paramref name="Seq"/>, the centre and rate it was seen at, the noise floor (null before any frame) and the signals, sorted by frequency.</summary>
public sealed record SignalSnapshot(long Seq, double CenterHz, double SampleRate, float? NoiseFloorDb, IReadOnlyList<DetectedSignal> Signals);

/// <summary>The strength words of a signal (P16): weak below 12 dB SNR, medium from 12, strong from 25.</summary>
public enum SignalStrength
{
    Weak,
    Medium,
    Strong,
}
