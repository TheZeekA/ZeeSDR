// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Palette;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class FuzzyMatcherTests
{
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SubsequenceRequired()
    {
        Assert.IsNotNull(FuzzyMatcher.Score("gn", "Gain"));
        Assert.IsNull(FuzzyMatcher.Score("ng", "Gain"));
        Assert.IsNull(FuzzyMatcher.Score("gainx", "Gain"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void WordStartBeatsMiddle()
    {
        int a = FuzzyMatcher.Score("gm", "Gain mode")!.Value;
        int b = FuzzyMatcher.Score("gm", "Logarithm")!.Value;
        Assert.IsGreaterThan(b, a);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void DiacriticsIgnored()
    {
        Assert.IsNotNull(FuzzyMatcher.Score("zoe", "Zoë"));
        Assert.IsNotNull(FuzzyMatcher.Score("zoë", "Zoe"));
        Assert.IsNotNull(FuzzyMatcher.Score("GAIN", "gain"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void MultiTokenAllMustMatch()
    {
        Assert.IsNotNull(FuzzyMatcher.Score("gain mode", "Gain mode"));
        Assert.IsNotNull(FuzzyMatcher.Score("mode gain", "Gain mode"));
        Assert.IsNull(FuzzyMatcher.Score("gain zzz", "Gain mode"));
        Assert.AreEqual(0, FuzzyMatcher.Score("   ", "anything"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ExactValues()
    {
        // g: 10+15, then a, i, n: 3 x (10+8) = 54, so 79. Equal adds 50 and prefix adds 25.
        Assert.AreEqual(79 + 75, FuzzyMatcher.Score("gain", "Gain"));
        Assert.AreEqual(79, FuzzyMatcher.Score("gain", "Gain", wholeQueryBonuses: false));
        Assert.AreEqual(79 + 25, FuzzyMatcher.Score("gain", "Gain mode"));

        // The skip penalty is capped at -20 per token: a (25) + b (10) - 20.
        string far = "a" + new string('x', 40) + "b";
        Assert.AreEqual(25 + 10 - 20, FuzzyMatcher.Score("ab", far, wholeQueryBonuses: false));

        // Word starts: after space, dot, slash, dash, underscore, lower to upper.
        foreach (string t in new[] { "x a", "x.a", "x/a", "x-a", "x_a", "xA" })
        {
            Assert.AreEqual(25, FuzzyMatcher.Score("a", t, wholeQueryBonuses: false), t);
        }

        Assert.AreEqual(10, FuzzyMatcher.Score("a", "xa", wholeQueryBonuses: false));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void WordPrefixRequiresAWordStart()
    {
        Assert.IsNull(FuzzyMatcher.Score("gain", "gradually in the end", wordPrefix: true));
        Assert.IsNotNull(FuzzyMatcher.Score("gain", "gradually in the end"));
        Assert.IsNotNull(FuzzyMatcher.Score("gain", "Automatic gain control", wordPrefix: true));
        Assert.IsNull(FuzzyMatcher.Score("gain", "headphones again", wordPrefix: true));
        Assert.IsNotNull(FuzzyMatcher.Score("gain", "again gain", wordPrefix: true));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void HugeInputsAreBounded()
    {
        string huge = new('a', 100_000);
        Assert.IsNotNull(FuzzyMatcher.Score(new string('a', 5000), huge));
        Assert.IsNull(FuzzyMatcher.Score("b", huge));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SkipPenaltyIsOnePerCharacterBelowTheCap()
    {
        Assert.AreEqual(25 + 10 - 2, FuzzyMatcher.Score("ab", "axxb", wholeQueryBonuses: false));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void BestStartPositionWins()
    {
        // From the first "a" the match scores 18; from the "a" of "ab" it scores 25 + 18.
        Assert.AreEqual(43, FuzzyMatcher.Score("ab", "xa ab", wholeQueryBonuses: false));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CutsNeverSplitASurrogatePair()
    {
        string emoji = "\U0001F600";
        string query = new string('a', 127) + emoji;
        string text = new string('a', 511) + emoji;
        Assert.IsNotNull(FuzzyMatcher.Score(query, text));
        Assert.IsNotNull(FuzzyMatcher.Score(new string('a', 5), new string('a', 511) + emoji + "tail"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void LoneSurrogatesDoNotThrow()
    {
        Assert.IsNotNull(FuzzyMatcher.Score("abcd", "ab\uD83Dcd"));
        _ = FuzzyMatcher.Score("a\uDE00b", "ab é");
    }
}

