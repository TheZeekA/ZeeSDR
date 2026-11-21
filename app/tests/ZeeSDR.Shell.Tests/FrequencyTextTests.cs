// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using ZeeSDR.Shell.Text;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class FrequencyTextTests
{
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    [DataRow("100.3", 100_300_000d)]
    [DataRow("100,3", 100_300_000d)]
    [DataRow("145.5 MHz", 145_500_000d)]
    [DataRow("7074k", 7_074_000d)]
    [DataRow("7.074M", 7_074_000d)]
    [DataRow("1.2G", 1_200_000_000d)]
    [DataRow("100300000", 100_300_000d)]
    [DataRow("100 300 000", 100_300_000d)]
    [DataRow("100,300,000", 100_300_000d)]
    [DataRow("  98.5mhz ", 98_500_000d)]
    [DataRow("12_500 Hz", 12_500d)]
    [DataRow("7074 kHz", 7_074_000d)]
    [DataRow("1.296 GHz", 1_296_000_000d)]
    [DataRow("100'300'000", 100_300_000d)]
    [DataRow("100\u2009300\u202F000", 100_300_000d)]
    [DataRow("1,234.5k", 1_234_500d)]
    [DataRow("9999", 9_999_000_000d)]
    [DataRow("10000", 10_000d)]
    public void Parses(string text, double hz)
    {
        Assert.IsTrue(FrequencyText.TryParse(text, out double got), text);
        Assert.AreEqual(hz, got, 1e-3, text);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    [DataRow("abc")]
    [DataRow("-5")]
    [DataRow("1e13")]
    [DataRow("NaN")]
    [DataRow("")]
    [DataRow("1.2.3")]
    [DataRow("   ")]
    [DataRow("MHz")]
    [DataRow("100 MHz MHz")]
    [DataRow("2000G")]
    [DataRow("∞")]
    [DataRow("１００")]
    public void Rejects(string text)
    {
        Assert.IsFalse(FrequencyText.TryParse(text, out _), text);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RejectsNullAndHugeInput()
    {
        Assert.IsFalse(FrequencyText.TryParse(null!, out _));
        Assert.IsFalse(FrequencyText.TryParse(new string('1', 10_000), out _));
    }

    /// <summary>A Hz setting's box (snap interval, CW tone): a bare number is Hz, suffixes work as usual.</summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    [DataRow("100", 100d)]
    [DataRow("800", 800d)]
    [DataRow("100000", 100_000d)]
    [DataRow("100 kHz", 100_000d)]
    [DataRow("12.5k", 12_500d)]
    [DataRow("1 MHz", 1_000_000d)]
    [DataRow("2,5", 2.5d)]
    public void ParsesHz(string text, double hz)
    {
        Assert.IsTrue(FrequencyText.TryParseHz(text, out double got), text);
        Assert.AreEqual(hz, got, 1e-6, text);
        Assert.IsFalse(FrequencyText.TryParseHz("-5", out _));
        Assert.IsFalse(FrequencyText.TryParseHz("abc", out _));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void Toolbar()
    {
        Assert.AreEqual("100.300 000 MHz", FrequencyText.Toolbar(100_300_000));
        Assert.AreEqual("7.074 000 MHz", FrequencyText.Toolbar(7_074_000));
        Assert.AreEqual("1296.000 000 MHz", FrequencyText.Toolbar(1_296_000_000));
        Assert.AreEqual("100.000 000 MHz", FrequencyText.Toolbar(100_000_000));
        Assert.AreEqual("0.012 500 MHz", FrequencyText.Toolbar(12_500));
        Assert.AreEqual("\u2212" + "0.012 500 MHz", FrequencyText.Toolbar(-12_500));
        Assert.AreEqual("—", FrequencyText.Toolbar(double.NaN));
        string s = FrequencyText.Toolbar(100_300_000);
        Assert.AreEqual(' ', s[7], "group separator is U+0020");
        Assert.AreEqual(' ', s[11], "the space before the unit is U+0020");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ShortForm()
    {
        Assert.AreEqual("100.3 MHz", FrequencyText.Short(100_300_000));
        Assert.AreEqual("12.5 kHz", FrequencyText.Short(12_500));
        Assert.AreEqual("150 kHz", FrequencyText.Short(150_000));
        Assert.AreEqual("950 Hz", FrequencyText.Short(950));
        Assert.AreEqual("1.42 GHz", FrequencyText.Short(1_420_000_000));
        Assert.AreEqual("\u2212100.1 MHz", FrequencyText.Short(-100_100_000));
        Assert.AreEqual("—", FrequencyText.Short(double.PositiveInfinity));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void IgnoresCurrentCulture()
    {
        CultureInfo old = CultureInfo.CurrentCulture;
        try
        {
            CultureInfo.CurrentCulture = new CultureInfo("de-DE");
            Assert.AreEqual("100.300 000 MHz", FrequencyText.Toolbar(100_300_000));
            Assert.AreEqual("100.3 MHz", FrequencyText.Short(100_300_000));
            Assert.IsTrue(FrequencyText.TryParse("100.3", out double hz));
            Assert.AreEqual(100_300_000d, hz, 1e-3);
        }
        finally
        {
            CultureInfo.CurrentCulture = old;
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CommaCultureRoundTrip()
    {
        var de = CultureInfo.GetCultureInfo("de-DE");
        Assert.AreEqual("100,300 000 MHz", FrequencyText.Toolbar(100.3e6, de));
        Assert.IsTrue(FrequencyText.TryParse("100,300 000 MHz", out double hz));
        Assert.AreEqual(100.3e6, hz);
        Assert.AreEqual("12,5 kHz", FrequencyText.Short(12500, de));
        Assert.AreEqual("100,3 MHz", FrequencyText.Short(100.3e6, de));
        Assert.AreEqual("100.300 000 MHz", FrequencyText.Toolbar(100.3e6), "the invariant overloads are unchanged");
        Assert.AreEqual("12.5 kHz", FrequencyText.Short(12500));
        Assert.AreEqual("100.300 000 MHz", FrequencyText.Toolbar(100.3e6, CultureInfo.InvariantCulture));
        Assert.AreEqual("12,5 kHz", CultureSafetyTests.Under("fr-FR", () => FrequencyText.Short(12500, UiFormat.Culture)));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void OddSeparatorCultureFallsBackToDot()
    {
        var odd = (CultureInfo)CultureInfo.InvariantCulture.Clone();
        odd.NumberFormat.NumberDecimalSeparator = "٫";
        Assert.AreEqual("100.300 000 MHz", FrequencyText.Toolbar(100.3e6, odd));
        Assert.AreEqual("12.5 kHz", FrequencyText.Short(12500, odd));
    }
}
