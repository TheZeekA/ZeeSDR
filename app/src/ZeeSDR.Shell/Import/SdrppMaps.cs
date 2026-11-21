// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.Import;

/// <summary>One radio setting: the SDR++ key under <c>radio_config.json Radio.&lt;DEMOD&gt;</c>, ZeeSDR's key, and an optional value map.</summary>
public sealed record SdrppRadioRow(string SdrppKey, string Key, IReadOnlyDictionary<string, string>? Values = null);

/// <summary>
/// How SDR++ 1.2 settings map to ZeeSDR's (the Task 11 table). Only the keys listed here are ever read: never
/// <c>modules</c>, <c>modulesDirectory</c>, <c>moduleInstances</c>, <c>vfoOffsets</c>, <c>streams</c>, the File source,
/// any path-like key, or <c>resourcesDirectory</c> as a location.
/// </summary>
public static class SdrppMaps
{
    public const string CoreOwner = "core";
    public const string RadioOwner = "Radio";
    public const string RtlOwner = "source.RTL-SDR";
    public const string AudioOwner = "sink.Radio.Audio";

    /// <summary>The largest centre frequency taken from <c>config.json</c> (Hz).</summary>
    public const double MaxFrequencyHz = 1e12;

    /// <summary>SDR++'s demodulator ids: <c>selectedDemodId</c> and a bookmark's <c>mode</c> index into this.</summary>
    public static IReadOnlyList<string> Demods { get; } = ["NFM", "WFM", "AM", "DSB", "USB", "CW", "LSB", "RAW"];

    /// <summary><c>config.json fftWindow</c> 0, 1, 2.</summary>
    public static IReadOnlyList<string> FftWindows { get; } = ["rectangular", "blackman", "nuttall"];

    /// <summary><c>rtl_sdr_config.json directSampling</c> 0, 1, 2.</summary>
    public static IReadOnlyList<string> DirectSampling { get; } = ["off", "I", "Q"];

    /// <summary>The R820T gain table in tenths of a dB: SDR++'s <c>gain</c> is an index into it.</summary>
    public static IReadOnlyList<int> RtlGainTenthsDb { get; } =
        [0, 9, 14, 27, 37, 77, 87, 125, 144, 157, 166, 197, 207, 229, 254, 280, 297, 328, 338, 364, 372, 386, 402, 421, 434, 439, 445, 480, 496];

    public static IReadOnlyDictionary<string, string> Deemphasis { get; } = new Dictionary<string, string>(StringComparer.Ordinal)
    {
        ["None"] = "none",
        ["22us"] = "22us",
        ["50us"] = "50us",
        ["75us"] = "75us",
    };

    public static IReadOnlyDictionary<string, string> IfNoiseReductionPresets { get; } = new Dictionary<string, string>(StringComparer.Ordinal)
    {
        ["NOAA APT"] = "noaa_apt",
        ["Voice"] = "voice",
        ["Narrow Band"] = "narrow_band",
    };

    /// <summary>The per-demodulator radio settings, in the order they are applied.</summary>
    public static IReadOnlyList<SdrppRadioRow> Radio { get; } =
    [
        new("bandwidth", "bandwidth"),
        new("snapInterval", "snapInterval"),
        new("squelchEnabled", "squelchEnabled"),
        new("squelchLevel", "squelchLevel"),
        new("deempMode", "deemphasis", Deemphasis),
        new("highPass", "highPass"),
        new("lowPass", "lowPass"),
        new("stereo", "stereo"),
        new("rds", "rds"),
        new("carrierAgc", "carrierAgc"),
        new("agcAttack", "agcAttack"),
        new("agcDecay", "agcDecay"),
        new("noiseBlankerEnabled", "noiseBlankerEnabled"),
        new("noiseBlankerLevel", "noiseBlankerLevel"),
        new("FMIFNREnabled", "ifNoiseReduction"),
        new("fmifnrPreset", "ifNoiseReductionPreset", IfNoiseReductionPresets),
        new("tone", "cwTone"),
        new("squelchMode", "squelchMode"),
        new("squelchType", "squelchMode"),
    ];

    /// <summary>The RTL-SDR settings copied with the same key and type.</summary>
    public static IReadOnlyList<string> RtlSameKeys { get; } = ["ppm", "biasT", "offsetTuning", "rtlAgc"];

    /// <summary>Every ZeeSDR setting the import can write, with its type (checked against the real engine by a Native test).</summary>
    public static IReadOnlyList<(SettingId Id, SettingType Type)> Targets { get; } =
    [
        (new(CoreOwner, "fft.size"), SettingType.Enum),
        (new(CoreOwner, "fft.rate"), SettingType.Float),
        (new(CoreOwner, "fft.window"), SettingType.Enum),
        (new(CoreOwner, "tuning.mode"), SettingType.Enum),
        (new(RadioOwner, "mode"), SettingType.Enum),
        (new(RadioOwner, "bandwidth"), SettingType.Frequency),
        (new(RadioOwner, "snapInterval"), SettingType.Int),
        (new(RadioOwner, "squelchEnabled"), SettingType.Bool),
        (new(RadioOwner, "squelchLevel"), SettingType.Float),
        (new(RadioOwner, "deemphasis"), SettingType.Enum),
        (new(RadioOwner, "highPass"), SettingType.Bool),
        (new(RadioOwner, "lowPass"), SettingType.Bool),
        (new(RadioOwner, "stereo"), SettingType.Bool),
        (new(RadioOwner, "rds"), SettingType.Bool),
        (new(RadioOwner, "carrierAgc"), SettingType.Bool),
        (new(RadioOwner, "agcAttack"), SettingType.Float),
        (new(RadioOwner, "agcDecay"), SettingType.Float),
        (new(RadioOwner, "noiseBlankerEnabled"), SettingType.Bool),
        (new(RadioOwner, "noiseBlankerLevel"), SettingType.Float),
        (new(RadioOwner, "ifNoiseReduction"), SettingType.Bool),
        (new(RadioOwner, "ifNoiseReductionPreset"), SettingType.Enum),
        (new(RadioOwner, "cwTone"), SettingType.Int),
        (new(RadioOwner, "squelchMode"), SettingType.Enum),
        (new(RtlOwner, "device"), SettingType.Enum),
        (new(RtlOwner, "sampleRate"), SettingType.Enum),
        (new(RtlOwner, "directSampling"), SettingType.Enum),
        (new(RtlOwner, "ppm"), SettingType.Int),
        (new(RtlOwner, "biasT"), SettingType.Bool),
        (new(RtlOwner, "offsetTuning"), SettingType.Bool),
        (new(RtlOwner, "rtlAgc"), SettingType.Bool),
        (new(RtlOwner, "gainMode"), SettingType.Enum),
        (new(RtlOwner, "gain"), SettingType.Float),
        (new(AudioOwner, "device"), SettingType.Enum),
        (new(AudioOwner, "sampleRate"), SettingType.Enum),
    ];

    /// <summary>The bookmark mode for an SDR++ demodulator index, or null.</summary>
    public static string? DemodName(double index) =>
        double.IsFinite(index) && index == Math.Floor(index) && index >= 0 && index < Demods.Count ? Demods[(int)index] : null;

    /// <summary>The SDR++ demodulator index for a bookmark mode (case-insensitive), or null.</summary>
    public static int? DemodIndex(string? mode)
    {
        if (mode is null)
        {
            return null;
        }

        string m = mode.Trim();
        for (int i = 0; i < Demods.Count; i++)
        {
            if (string.Equals(Demods[i], m, StringComparison.OrdinalIgnoreCase))
            {
                return i;
            }
        }

        return null;
    }
}
