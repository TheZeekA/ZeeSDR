// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text.Json;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Text;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class ValueTextTests
{
    private static JsonElement J(string json) => JsonDocument.Parse(json).RootElement.Clone();

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FormatsValues()
    {
        Assert.AreEqual("29.7 dB", ValueText.Format(TierFilterTests.Get("source.RTL-SDR", "gain"), J("29.7")));
        Assert.AreEqual("−100.0 dB", ValueText.Format(TierFilterTests.Get("Radio", "squelchLevel"), J("-100.0")));
        Assert.AreEqual("75 %", ValueText.Format(TierFilterTests.Get("Radio", "volume"), J("0.75")));
        Assert.AreEqual("Automatic", ValueText.Format(TierFilterTests.Get("source.RTL-SDR", "gainMode"), J("\"auto\"")));
        Assert.AreEqual("mystery", ValueText.Format(TierFilterTests.Get("source.RTL-SDR", "gainMode"), J("\"mystery\"")));
        Assert.AreEqual("20 fps", ValueText.Format(TierFilterTests.Get("core", "fft.rate"), J("20.0")));
        Assert.AreEqual("On", ValueText.Format(TierFilterTests.Get("Radio", "stereo"), J("true")));
        Assert.AreEqual("Off", ValueText.Format(TierFilterTests.Get("Radio", "stereo"), J("false")));
        Assert.AreEqual("—", ValueText.Format(TierFilterTests.Get("Radio", "stereo"), J("null")));
        Assert.AreEqual("—", ValueText.Format(TierFilterTests.Get("Radio", "stereo"), default));
        Assert.AreEqual("12.5 kHz", ValueText.Format(TierFilterTests.Get("Radio", "bandwidth"), J("12500")));
        Assert.AreEqual("100.1 MHz", ValueText.Format(TierFilterTests.Get("Radio", "bandwidth"), J("100100000")));
        Assert.AreEqual("50 Hz", ValueText.Format(TierFilterTests.Get("Radio", "bandwidth"), J("50")));
        Assert.AreEqual("100 kHz", ValueText.Format(TierFilterTests.Get("Radio", "snapInterval"), J("100000")), "a whole-Hz setting reads as a frequency");
        Assert.AreEqual("800 Hz", ValueText.Format(TierFilterTests.Get("Radio", "cwTone"), J("800")));
        Assert.AreEqual("−2 ppm", ValueText.Format(TierFilterTests.Get("source.RTL-SDR", "ppm"), J("-2")));
        Assert.AreEqual("0.0 dB", ValueText.Format(TierFilterTests.Get("Radio", "squelchLevel"), J("-0.001")));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EdgeCases()
    {
        SettingDescriptor bw = TierFilterTests.Get("Radio", "bandwidth");
        Assert.AreEqual("80 %", ValueText.Format(TierFilterTests.Get("source.RTL-SDR", "overloadFraction"), J("0.8")));
        Assert.AreEqual("13 %", ValueText.Format(TierFilterTests.Get("Radio", "volume"), J("0.125")));
        Assert.AreEqual("1 MHz", ValueText.Format(bw, J("999999.9996")));
        Assert.AreEqual("1 kHz", ValueText.Format(bw, J("999.9996")));
        Assert.AreEqual("1.42 GHz", ValueText.Format(bw, J("1420000000")));
        Assert.AreEqual("\u2212100.1 MHz", ValueText.Format(bw, J("-100100000")));
        string huge = ValueText.Format(bw, J("1e300"));
        Assert.IsLessThan(40, huge.Length, huge);
        Assert.IsLessThan(40, ValueText.Format(TierFilterTests.Get("Radio", "squelchLevel"), J("1e300")).Length);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FollowsTheDisplayCulture()
    {
        CultureInfo old = CultureInfo.CurrentCulture;
        try
        {
            CultureInfo.CurrentCulture = new CultureInfo("de-DE");
            Assert.AreEqual("29,7 dB", ValueText.Format(TierFilterTests.Get("source.RTL-SDR", "gain"), J("29.7")));
            Assert.AreEqual("100,1 MHz", ValueText.Format(TierFilterTests.Get("Radio", "bandwidth"), J("100100000")));
            Assert.AreEqual("\u2212100,0 dB", ValueText.Format(TierFilterTests.Get("Radio", "squelchLevel"), J("-100")));
        }
        finally
        {
            CultureInfo.CurrentCulture = old;
        }
    }
}
