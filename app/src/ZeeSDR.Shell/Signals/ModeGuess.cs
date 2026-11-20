// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Signals;

/// <summary>
/// A guess at what a signal is, from its centre and width (P16; first match wins). The result is a help-pack key
/// (<c>signals.guess.*</c>) whose copy says "likely" or "possibly": these are heuristics.
/// </summary>
public static class ModeGuess
{
    public const string Wfm = "signals.guess.wfm";
    public const string Airband = "signals.guess.airband";
    public const string Nfm = "signals.guess.nfm";
    public const string Ssb = "signals.guess.ssb";
    public const string Carrier = "signals.guess.carrier";
    public const string Data = "signals.guess.data";

    /// <summary>The key for a signal at <paramref name="hz"/> that is <paramref name="bandwidthHz"/> wide, or null.</summary>
    public static string? Key(double hz, double bandwidthHz)
    {
        if (!double.IsFinite(hz) || !double.IsFinite(bandwidthHz) || bandwidthHz < 0)
        {
            return null;
        }

        if (bandwidthHz >= 120_000 && hz >= 76e6 && hz <= 108e6)
        {
            return Wfm;
        }

        if (hz >= 108e6 && hz <= 137e6 && bandwidthHz >= 3_000 && bandwidthHz <= 12_000)
        {
            return Airband;
        }

        if (bandwidthHz >= 6_000 && bandwidthHz <= 16_000)
        {
            return Nfm;
        }

        if (bandwidthHz >= 1_500 && bandwidthHz <= 4_000)
        {
            return Ssb;
        }

        if (bandwidthHz < 1_000)
        {
            return Carrier;
        }

        return bandwidthHz >= 16_000 && bandwidthHz <= 120_000 ? Data : null;
    }

    /// <summary>The radio mode a bookmark of this guess starts with (the editor's Mode box), or "" when unsure.</summary>
    public static string ModeOf(string? key, double hz) => key switch
    {
        Wfm => "WFM",
        Airband => "AM",
        Nfm => "NFM",
        Ssb => hz < 10e6 ? "LSB" : "USB",
        Carrier => "CW",
        _ => "",
    };
}
