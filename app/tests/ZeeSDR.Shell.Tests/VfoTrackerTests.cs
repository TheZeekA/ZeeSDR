// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class VfoTrackerTests
{
    private const string RadioJson =
        "{\"name\":\"Radio\",\"offsetHz\":1000,\"bandwidthHz\":200000,\"minBw\":1000,\"maxBw\":250000," +
        "\"snapInterval\":100000,\"reference\":1,\"bandwidthLocked\":false,\"selected\":true}";

    private const string SecondJson =
        "{\"name\":\"Radio 2\",\"offsetHz\":-25000,\"bandwidthHz\":12500,\"minBw\":1000,\"maxBw\":50000," +
        "\"snapInterval\":2500,\"reference\":0,\"bandwidthLocked\":true,\"selected\":false}";

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ReplaceReadsEveryField()
    {
        var t = new VfoTracker();
        t.Replace("[" + RadioJson + "," + SecondJson + "]");

        Assert.HasCount(2, t.All);
        VfoState r2 = t.All["Radio 2"];
        Assert.AreEqual(new VfoState("Radio 2", -25000, 12500, 1000, 50000, 2500, 0, true, false), r2);
        Assert.AreEqual("Radio", t.Selected?.Name);
        Assert.AreEqual(1000, t.Selected!.OffsetHz);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RemovedDropsVfo()
    {
        var t = new VfoTracker();
        t.Replace("[" + RadioJson + "," + SecondJson + "]");

        Assert.IsTrue(t.Apply("{\"name\":\"Radio 2\",\"removed\":true}"));

        Assert.IsFalse(t.All.ContainsKey("Radio 2"));
        Assert.HasCount(1, t.All);
        Assert.IsFalse(t.Apply("{\"name\":\"Radio 2\",\"removed\":true}"), "removing an unknown VFO changes nothing");

        Assert.IsTrue(t.Apply("{\"name\":\"Radio\",\"removed\":true}"));
        Assert.IsEmpty(t.All);
        Assert.IsNull(t.Selected);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SelectedFollowsFlag()
    {
        var t = new VfoTracker();
        t.Replace("[" + RadioJson + "," + SecondJson + "]");
        Assert.AreEqual("Radio", t.Selected?.Name);

        Assert.IsTrue(t.Apply(SecondJson.Replace("\"selected\":false", "\"selected\":true", StringComparison.Ordinal)));

        Assert.AreEqual("Radio 2", t.Selected?.Name);
        Assert.IsFalse(t.All["Radio"].Selected, "only one VFO is selected");
        Assert.IsTrue(t.All["Radio 2"].Selected);

        // The selected VFO goes away: another one takes over until the engine says which.
        Assert.IsTrue(t.Apply("{\"name\":\"Radio 2\",\"removed\":true}"));
        Assert.AreEqual("Radio", t.Selected?.Name);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void UpsertMovesOffsetAndIgnoresGarbage()
    {
        var t = new VfoTracker();
        t.Replace("[" + RadioJson + "]");

        Assert.IsTrue(t.Apply(RadioJson.Replace("\"offsetHz\":1000", "\"offsetHz\":5000", StringComparison.Ordinal)));
        Assert.AreEqual(5000, t.Selected!.OffsetHz);
        Assert.IsFalse(t.Apply(RadioJson.Replace("\"offsetHz\":1000", "\"offsetHz\":5000", StringComparison.Ordinal)), "same state again");

        Assert.IsFalse(t.Apply("not json"));
        Assert.IsFalse(t.Apply("[]"));
        Assert.IsFalse(t.Apply("{\"offsetHz\":1}"), "no name");
        Assert.IsFalse(t.Apply("{\"name\":\"Radio\",\"offsetHz\":\"x\"}"), "wrong type");
        Assert.IsFalse(t.Apply(new string('[', 200) + new string(']', 200)), "too deep");
        t.Replace("garbage");
        Assert.AreEqual(5000, t.Selected!.OffsetHz, "a bad list keeps the old state");
    }
}
