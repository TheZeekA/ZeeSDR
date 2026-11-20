// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Reflection;
using System.Text.Json;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.Tests;

/// <summary>Culture-aware packs, the pseudo transform and the resolver's pseudo path (5a Task 5).</summary>
[TestClass]
public class HelpPackCultureTests
{
    private const string Head = "{\"schema\":\"zeesdr-help/1\",";

    private static IEnumerable<string> TextKeys() =>
        typeof(HelpKeys).GetFields(BindingFlags.Public | BindingFlags.Static)
            .Where(f => f.IsLiteral && f.FieldType == typeof(string) && !f.Name.EndsWith("Steps", StringComparison.Ordinal))
            .Select(f => (string)f.GetRawConstantValue()!)
            .Where(k => HelpPack.Embedded.HasText(k));

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ForCultureFallsBackToEnglish()
    {
        var logs = new List<string>();
        Action<string>? old = HelpPack.Log;
        HelpPack.Log = logs.Add;
        try
        {
            Assert.AreSame(HelpPack.Embedded, HelpPack.ForCulture(new CultureInfo("de-AT")));
            Assert.AreSame(HelpPack.Embedded, HelpPack.ForCulture(new CultureInfo("de-AT")));
            Assert.AreSame(HelpPack.Embedded, HelpPack.ForCulture(new CultureInfo("en-US")));
            Assert.AreSame(HelpPack.Embedded, HelpPack.ForCulture(new CultureInfo("en-GB")));
            Assert.AreSame(HelpPack.Embedded, HelpPack.ForCulture(CultureInfo.InvariantCulture));
            Assert.AreSame(HelpPack.Embedded, HelpPack.ForTag("zz-unknown"));
            Assert.HasCount(2, logs, "one line per unknown tag (de-AT, zz-unknown), none for English regions: " + string.Join("; ", logs));
        }
        finally
        {
            HelpPack.Log = old;
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void PseudoTagGivesThePseudoPack()
    {
        HelpPack p = HelpPack.ForCulture(new CultureInfo(PseudoLocale.Tag));
        Assert.IsTrue(p.IsPseudo);
        Assert.AreSame(p, HelpPack.ForTag(PseudoLocale.Tag));
        Assert.AreSame(p, p.Pseudo());
        Assert.IsFalse(HelpPack.Embedded.IsPseudo);
        Assert.IsTrue(PseudoLocale.IsSegment(p.Text(HelpKeys.SignalsCount)));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void LocalisedPackFallsBackPerKey()
    {
        HelpPack en = HelpPack.Embedded;
        HelpPack de = HelpPack.ParseLocalised(Head + "\"text\":{\"" + HelpKeys.SignalsCount + "\":\"{n} gefunden\"}}", en);
        Assert.AreEqual("{n} gefunden", de.Text(HelpKeys.SignalsCount));
        int others = 0;
        foreach (string k in TextKeys().Where(k => k != HelpKeys.SignalsCount))
        {
            Assert.AreEqual(en.Text(k), de.Text(k), k);
            Assert.IsFalse(string.IsNullOrEmpty(de.Text(k)), k);
            others++;
        }

        Assert.IsGreaterThan(20, others);
        Assert.AreEqual(en.Toolbar(ToolbarHelpIds.Start), de.Toolbar(ToolbarHelpIds.Start));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void PlaceholdersMatchAcrossLocales()
    {
        HelpPackException ex = Assert.ThrowsExactly<HelpPackException>(() =>
            HelpPack.ParseLocalised(Head + "\"text\":{\"" + HelpKeys.SignalsCount + "\":\"gefunden\"}}", HelpPack.Embedded));
        StringAssert.Contains(ex.Message, HelpKeys.SignalsCount);
        ex = Assert.ThrowsExactly<HelpPackException>(() =>
            HelpPack.ParseLocalised(Head + "\"text\":{\"" + HelpKeys.SignalsCount + "\":\"{n} {extra}\"}}", HelpPack.Embedded));
        StringAssert.Contains(ex.Message, HelpKeys.SignalsCount);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AKeyEnglishLacksIsRefused()
    {
        HelpPackException ex = Assert.ThrowsExactly<HelpPackException>(() =>
            HelpPack.ParseLocalised(Head + "\"text\":{\"no.such.key\":\"x\"}}", HelpPack.Embedded));
        StringAssert.Contains(ex.Message, "no.such.key");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SettingOverridesMayAddAnyId()
    {
        HelpPack p = HelpPack.ParseLocalised(Head + "\"settings\":{\"Radio/volume\":{\"short\":\"Lautstärke\"}}}", HelpPack.Embedded);
        Assert.AreEqual("Lautstärke", p.Override(new SettingId("Radio", "volume"))!.Short);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void PseudoCoversEverySection()
    {
        HelpPack en = HelpPack.Embedded;
        HelpPack ps = en.Pseudo();
        string[] english = [.. en.AllStrings()];
        string[] pseudo = [.. ps.AllStrings()];
        Assert.HasCount(english.Length, pseudo);
        Assert.IsGreaterThan(100, pseudo.Length);
        for (int i = 0; i < pseudo.Length; i++)
        {
            if (english[i].Length == 0)
            {
                Assert.AreEqual("", pseudo[i]);
                continue;
            }

            Assert.IsTrue(PseudoLocale.IsSegment(pseudo[i]), $"not a segment: {pseudo[i]}");
            Assert.AreEqual(1, pseudo[i].Count(c => c == PseudoLocale.Open), pseudo[i]);
            CollectionAssert.AreEquivalent(TextTemplate.Tokens(english[i]).ToArray(), TextTemplate.Tokens(pseudo[i]).ToArray(), english[i]);
        }
    }

    private static SettingDescriptor Descriptor()
    {
        using var doc = JsonDocument.Parse("0");
        return new SettingDescriptor(new SettingId("Radio", "volume"), "Radio", "Volume", "", SettingType.Float, "float", 0, 1, 0.1,
            [new SettingOption("a", "Alpha", "First")], doc.RootElement.Clone(), Tier.Simple, "", new SettingHelp("Sets the loudness.", "d", "e", "w"), [], true, false, []);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void PseudoAppliesToDescriptorHelp()
    {
        SettingDescriptor d = Descriptor();
        SettingHelp plain = HelpResolver.Resolve(d, HelpPack.Embedded);
        Assert.AreEqual("Sets the loudness.", plain.Short);
        Assert.AreEqual("Volume", HelpResolver.Label(d, HelpPack.Embedded));

        HelpPack ps = HelpPack.Embedded.Pseudo();
        SettingHelp h = HelpResolver.Resolve(d, ps);
        Assert.IsTrue(PseudoLocale.IsSegment(h.Short), h.Short);
        Assert.IsTrue(PseudoLocale.IsSegment(h.WhenToChange));
        Assert.IsTrue(PseudoLocale.IsSegment(HelpResolver.Label(d, ps)));
        SettingOption o = HelpResolver.Option(d.Options[0], ps);
        Assert.AreEqual("a", o.Value);
        Assert.IsTrue(PseudoLocale.IsSegment(o.Label));
        Assert.IsTrue(PseudoLocale.IsSegment(o.Help));
        Assert.AreEqual("Alpha", HelpResolver.Option(d.Options[0], HelpPack.Embedded).Label);
    }
}
