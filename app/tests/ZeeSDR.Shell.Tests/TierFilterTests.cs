// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class TierFilterTests
{
    internal static IReadOnlyList<SettingDescriptor> Fixture()
    {
        var all = new List<SettingDescriptor>();
        foreach (KeyValuePair<string, string> kv in SchemaParserTests.LoadFixture().Schemas)
        {
            all.AddRange(SchemaParser.Parse(kv.Value).Settings);
        }

        return all;
    }

    internal static SettingDescriptor Get(string owner, string key) => Fixture().Single(d => d.Id == new SettingId(owner, key));

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SimpleHidesAdvancedUnlessPinned()
    {
        SettingDescriptor adv = Get("Radio", "snapInterval");
        Assert.AreEqual(Tier.Advanced, adv.Tier);
        Assert.IsFalse(TierFilter.IsShown(adv, Tier.Simple, pinned: false));
        Assert.IsTrue(TierFilter.IsShown(adv, Tier.Simple, pinned: true));
        Assert.IsTrue(TierFilter.IsShown(adv, Tier.Advanced, pinned: false));
        SettingDescriptor simple = Get("Radio", "volume");
        Assert.IsTrue(TierFilter.IsShown(simple, Tier.Simple, pinned: false));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EngineInvisibleIsNeverShown()
    {
        SettingDescriptor adv = Get("Radio", "squelchMode");
        Assert.IsFalse(adv.Visible);
        Assert.AreEqual(Tier.Advanced, adv.Tier);
        Assert.IsFalse(TierFilter.IsShown(adv, Tier.Advanced, pinned: true));
        Assert.IsFalse(TierFilter.IsShown(adv, Tier.Simple, pinned: true));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ReadOnlyCannotBePinned()
    {
        SettingDescriptor ro = Get("Radio", "rdsPS");
        Assert.IsTrue(ro.ReadOnly);
        Assert.IsFalse(TierFilter.CanPin(ro));
        Assert.IsTrue(TierFilter.CanPin(Get("Radio", "snapInterval")));
        Assert.IsFalse(TierFilter.CanPin(Get("Radio", "volume")), "simple settings need no pin");
    }
}
