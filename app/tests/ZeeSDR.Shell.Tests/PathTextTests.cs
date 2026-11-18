// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Text;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class PathTextTests
{
    private const string Long = @"G:\ZeeSDR-wt\phase1c\build\shots\demo_100000000Hz.wav";

    /// <summary>7 px per character, as a fixed-width stand-in for a measured text width.</summary>
    private static double Width(string s) => s.Length * 7.0;

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void TrimMiddleKeepsStartAndFileName()
    {
        string t = PathText.TrimMiddle(Long, 30);
        Assert.HasCount(30, t);
        Assert.StartsWith(@"G:\ZeeSDR", t);
        Assert.EndsWith("demo_100000000Hz.wav", t);
        Assert.Contains("…", t);
        Assert.AreEqual(Long, PathText.TrimMiddle(Long, Long.Length), "a path that fits is kept");
        Assert.AreEqual("", PathText.TrimMiddle(null, 10));
    }

    /// <summary>
    /// The box shows the longest trimmed path that fits its width, so the text is trimmed in the middle only and never
    /// also clipped at the end (the recording path read "G:\ZeeSDR-wt\p…ld\shots\de").
    /// </summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    [DataRow(140.0)]
    [DataRow(200.0)]
    [DataRow(301.0)]
    public void FitTrimsToTheWidthWithoutClipping(double available)
    {
        string fit = PathText.Fit(Long, available, Width);

        Assert.IsLessThanOrEqualTo(available, Width(fit), fit);
        Assert.IsGreaterThan(available, Width(PathText.TrimMiddle(Long, fit.Length + 1)), "the longest that fits: " + fit);
        Assert.EndsWith(".wav", fit, "the file name's end stays visible");
        Assert.Contains("…", fit);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FitKeepsAPathThatFits()
    {
        Assert.AreEqual(Long, PathText.Fit(Long, Width(Long), Width));
        Assert.AreEqual("", PathText.Fit("", 0, Width));
        Assert.AreEqual("…", PathText.Fit(Long, 1, Width), "nothing fits: only the ellipsis");
    }
}
