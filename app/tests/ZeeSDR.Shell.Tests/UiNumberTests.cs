// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using ZeeSDR.Shell.Text;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class UiNumberTests
{
    private static readonly string[] Cultures = ["de-DE", "en-NZ"];

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ParsesBothSeparators()
    {
        foreach (string tag in Cultures)
        {
            CultureSafetyTests.Under(tag, () =>
            {
                foreach ((string text, double expected) in new[] { ("0,5", 0.5), ("0.5", 0.5), ("1,234.5", 1234.5), ("1,234,567", 1234567.0), ("-0,5", -0.5),
                    ("−0.5", -0.5), (" 12 ", 12.0), (".5", 0.5), ("1,234", 1.234) })
                {
                    Assert.IsTrue(UiNumber.TryParse(text, out double v), $"{tag}: '{text}'");
                    Assert.AreEqual(expected, v, 1e-12, $"{tag}: '{text}'");
                }

                return 0;
            });
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RefusesAmbiguousAndJunk()
    {
        foreach (string text in new[] { "1,2,3", "1.234,5", "1.2.3", "", "-", ",", "abc", "1e3", "NaN", "1,23,456", "12345,678.9", "1 2,3,4", "٣", "+5x" })
        {
            Assert.IsFalse(UiNumber.TryParse(text, out _), $"'{text}'");
        }

        Assert.IsFalse(UiNumber.TryParse(new string('1', 65), out _), "too long");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FormatUsesCulture()
    {
        Assert.AreEqual("0,5", CultureSafetyTests.Under("fr-FR", () => UiNumber.Format(0.5, 1)));
        Assert.AreEqual("0.5", CultureSafetyTests.Under("en-NZ", () => UiNumber.Format(0.5, 1)));
        Assert.AreEqual("0,5", UiNumber.Format(0.5, 1, CultureInfo.GetCultureInfo("de-DE")));
        Assert.AreEqual("0.5", UiNumber.Format(0.5, 1, CultureInfo.InvariantCulture));
        Assert.AreEqual("-1,25", UiNumber.Format(-1.25, 2, CultureInfo.GetCultureInfo("de-DE")), "an ASCII minus, so it reads back");
        Assert.AreEqual("0.0", UiNumber.Format(-0.0001, 1, CultureInfo.InvariantCulture), "no negative zero");
        Assert.AreEqual("", UiNumber.Format(double.NaN, 1, CultureInfo.InvariantCulture));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void OddSeparatorCultureFallsBackToDot()
    {
        var odd = (CultureInfo)CultureInfo.InvariantCulture.Clone();
        odd.NumberFormat.NumberDecimalSeparator = "٫";
        Assert.AreEqual("0.5", UiNumber.Format(0.5, 1, odd));
        Assert.AreEqual('.', UiFormat.SeparatorOf(odd));
    }

    /// <summary>The read-back guard is not only for Hz boxes (ruling I4): a plain number box under de-DE shows 0.26 as "0,3" and reads that back as 0.3.</summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ReadBackGuardWorksForANonHzBoxUnderGerman() =>
        CultureSafetyTests.Under("de-DE", () =>
        {
            var box = new UiNumberFormat(1);
            Assert.AreEqual("0,3", box.FormatDouble(0.26));
            Assert.IsTrue(ReadBackGuard.IsReadBack(box, "0,3", 0.26, 0.3), "the unchanged display text is a read-back, not an edit");
            Assert.IsFalse(ReadBackGuard.IsReadBack(box, "0,30", 0.26, 0.3), "other text for the same number is a real edit");
            Assert.IsFalse(ReadBackGuard.IsReadBack(box, "0,4", 0.26, 0.4), "a different number is an edit");
            Assert.IsFalse(ReadBackGuard.IsReadBack(box, "0,3", 0.3, 0.3), "unchanged value: nothing to guard");
            Assert.IsFalse(ReadBackGuard.IsReadBack(box, "0,3", double.NaN, 0.3));
            return 0;
        });
}
