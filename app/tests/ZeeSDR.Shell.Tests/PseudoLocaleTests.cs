// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Help;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class PseudoLocaleTests
{
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void WrapsPadsAndAccents()
    {
        string t = PseudoLocale.Transform("Find signals");
        Assert.IsTrue(t.StartsWith('［'));
        Assert.IsTrue(t.EndsWith('］'));
        Assert.IsGreaterThanOrEqualTo((int)Math.Ceiling(12 * 1.4) + 2, t.Length);
        StringAssert.Contains(t, "í");
        Assert.DoesNotContain("i", t);
        Assert.AreEqual("", PseudoLocale.Transform(""));
        Assert.IsGreaterThanOrEqualTo(2 + 2 + 1, PseudoLocale.Transform("a").Length, "at least two more characters");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void KeepsTokensUrlsAndBrand()
    {
        string t = PseudoLocale.Transform("Open {folder} on https://x.y/z with ZeeSDR and SDR++ and RTL-SDR");
        foreach (string keep in new[] { "{folder}", "https://x.y/z", "ZeeSDR", "SDR++", "RTL-SDR" })
        {
            StringAssert.Contains(t, keep);
        }

        Assert.IsTrue(PseudoLocale.IsSegment(t));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void IsOneSegmentWhateverTheInput()
    {
        string t = PseudoLocale.Transform("line one\nline two");
        Assert.AreEqual(1, t.Count(c => c == PseudoLocale.Open));
        StringAssert.Contains(t, "\n");
    }
}
