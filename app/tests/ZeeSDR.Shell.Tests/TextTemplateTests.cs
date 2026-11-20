// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Help;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class TextTemplateTests
{
    private static void WithStrict(bool strict, Action body)
    {
        bool old = TextTemplate.Strict;
        TextTemplate.Strict = strict;
        try
        {
            body();
        }
        finally
        {
            TextTemplate.Strict = old;
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FillsTokens() =>
        WithStrict(false, () => Assert.AreEqual("Found 3 so far", TextTemplate.Fill("Found {n} so far", ("n", "3"))));

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void MissingTokenThrowsInStrictMode()
    {
        WithStrict(true, () =>
        {
            InvalidOperationException ex = Assert.ThrowsExactly<InvalidOperationException>(() => TextTemplate.Fill("a {n} b {m}", ("n", "1")));
            StringAssert.Contains(ex.Message, "{m}");
        });
        WithStrict(false, () => Assert.AreEqual("a 1 b {m}", TextTemplate.Fill("a {n} b {m}", ("n", "1")), "visible when not strict"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void UnusedTokenThrowsInStrictMode()
    {
        WithStrict(true, () =>
        {
            InvalidOperationException ex = Assert.ThrowsExactly<InvalidOperationException>(() => TextTemplate.Fill("a {n}", ("n", "1"), ("extra", "2")));
            StringAssert.Contains(ex.Message, "{extra}");
        });
        WithStrict(false, () => Assert.AreEqual("a 1", TextTemplate.Fill("a {n}", ("n", "1"), ("extra", "2"))));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ValueContainingBracesNotReexpanded() =>
        WithStrict(true, () =>
        {
            Assert.AreEqual("a {y} b {y}", TextTemplate.Fill("{p} {x} {q} {y}", ("p", "a"), ("x", "{y}"), ("q", "b"), ("y", "{y}")));
            Assert.AreEqual("{name}", TextTemplate.Fill("{a}", ("a", "{name}")));
        });

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void StraySingleBracesAreLiteral() =>
        WithStrict(true, () => Assert.AreEqual("open { only } {x y}", TextTemplate.Fill("open { only } {x y}")));

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SubstitutedValuesLoseTheirPseudoBrackets() =>
        WithStrict(true, () =>
        {
            string pseudo = PseudoLocale.Transform("Open {folder} now");
            string filled = TextTemplate.Fill(pseudo, ("folder", PseudoLocale.Transform("Logs")));
            Assert.IsTrue(PseudoLocale.IsSegment(filled));
            Assert.AreEqual(1, filled.Count(c => c == PseudoLocale.Open), "still exactly one segment");
        });

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void TokensListsNames()
    {
        string[] expected = ["a", "b_2"];
        CollectionAssert.AreEquivalent(expected, TextTemplate.Tokens("{a} and {b_2} and {a} {1x} { c }").ToArray());
        Assert.IsEmpty(TextTemplate.Tokens("plain"));
    }
}
