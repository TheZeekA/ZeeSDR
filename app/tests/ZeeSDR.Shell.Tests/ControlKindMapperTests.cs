// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class ControlKindMapperTests
{
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void MapsTheRealSchema()
    {
        (string Owner, string Key, ControlKind Kind)[] table =
        [
            ("Radio", "volume", ControlKind.Percent),
            ("Radio", "squelchLevel", ControlKind.Slider),
            ("source.RTL-SDR", "gain", ControlKind.Slider),
            ("Radio", "bandwidth", ControlKind.Frequency),
            ("Radio", "cwTone", ControlKind.Number),
            ("core", "fft.size", ControlKind.Choice),
            ("source.RTL-SDR", "gainMode", ControlKind.Segmented),
            ("source.RTL-SDR", "directSampling", ControlKind.Segmented),
            ("Radio", "deemphasis", ControlKind.Choice),
            ("source.File", "path", ControlKind.File),
            ("sink.Radio.Audio", "refresh", ControlKind.Action),
            ("Radio", "rdsPS", ControlKind.Readout),
            ("Radio", "stereo", ControlKind.Toggle),
            ("source.RTL-SDR", "overloadFraction", ControlKind.Readout),
        ];
        foreach ((string owner, string key, ControlKind kind) in table)
        {
            Assert.AreEqual(kind, ControlKindMapper.Map(TierFilterTests.Get(owner, key)), owner + "/" + key);
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void MapsSyntheticTypes()
    {
        SettingDescriptor b = TierFilterTests.Get("Radio", "stereo");
        Assert.AreEqual(ControlKind.Color, ControlKindMapper.Map(b with { Type = SettingType.Color }));
        Assert.AreEqual(ControlKind.Unsupported, ControlKindMapper.Map(b with { Type = SettingType.Unknown }));
        Assert.AreEqual(ControlKind.Choice, ControlKindMapper.Map(b with { Type = SettingType.Enum, Options = [] }));
        Assert.AreEqual(ControlKind.Text, ControlKindMapper.Map(b with { Type = SettingType.String }));
    }
}
