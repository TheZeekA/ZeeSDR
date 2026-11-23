// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class SectionMapperTests
{
    private static SectionContext Ctx(string? src) => new(src, new HashSet<string> { "Radio" });

    // Section id -> the shown settings ("key", or "owner/key" for core).
    private static Dictionary<string, HashSet<string>> Sections(IEnumerable<SettingDescriptor> all, SectionContext ctx, Tier tier)
    {
        var res = new Dictionary<string, HashSet<string>>();
        foreach (SettingDescriptor d in all)
        {
            string? s = SectionMapper.Map(d, ctx);
            if (s is null || !TierFilter.IsShown(d, tier, pinned: false))
            {
                continue;
            }

            if (!res.TryGetValue(s, out HashSet<string>? set))
            {
                res[s] = set = [];
            }

            set.Add(d.Id.Owner == "core" ? "core/" + d.Id.Key : d.Id.Key);
        }

        return res;
    }

    private static void AssertSet(Dictionary<string, HashSet<string>> s, string section, params string[] keys)
    {
        HashSet<string> actual = s.TryGetValue(section, out HashSet<string>? v) ? v : [];
        CollectionAssert.AreEquivalent(keys, actual.ToArray(), section);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RealSchemaInSimpleWithFileSelected()
    {
        var all = TierFilterTests.Fixture().ToList();
        SectionContext ctx = Ctx("File");
        Dictionary<string, HashSet<string>> s = Sections(all, ctx, Tier.Simple);
        AssertSet(s, SectionIds.Radio, "bandwidth", "squelchEnabled", "volume", "noiseReduction");
        AssertSet(s, SectionIds.Source, "path");
        AssertSet(s, SectionIds.Audio, "core/stream.Radio.muted", "core/stream.Radio.sink", "device", "refresh");
        AssertSet(s, SectionIds.General);
        AssertSet(s, SectionIds.Display);
        Assert.IsFalse(s.Keys.Any(k => k.StartsWith(SectionIds.OwnerPrefix, StringComparison.Ordinal)));

        (IReadOnlyList<SettingDescriptor> settings, _) = AppDisplaySchema.Build(["Aurora", "Ember"], ["General"], DisplayPrefs.Default);
        all.AddRange(settings);
        s = Sections(all, ctx, Tier.Simple);
        AssertSet(s, SectionIds.Display, "palette", "autoLevels");
        AssertSet(s, SectionIds.General);

        // 1d: app.help is in General and advanced only, so Simple still shows exactly 11 (R37; 10 before "Reduce hiss & static").
        (IReadOnlyList<SettingDescriptor> help, _) = AppHelpSchema.Build(new AppSettings());
        all.AddRange(help);
        s = Sections(all, ctx, Tier.Simple);
        AssertSet(s, SectionIds.General);
        Assert.AreEqual(11, s.Values.Sum(v => v.Count), string.Join(", ", s.Values.SelectMany(v => v)));
        Assert.IsTrue(Sections(all, ctx, Tier.Advanced)[SectionIds.General].IsSupersetOf(["coaching", "resetTips"]));

        Assert.IsNull(SectionMapper.Map(TierFilterTests.Get("core", "ui.tier"), ctx));
        Assert.IsNull(SectionMapper.Map(TierFilterTests.Get("Radio", "mode"), ctx));
        Assert.IsNull(SectionMapper.Map(TierFilterTests.Get("core", "stream.Radio.volume"), ctx));
        Assert.IsNull(SectionMapper.Map(TierFilterTests.Get("Radio", "signalDbfs"), ctx));
        Assert.IsNull(SectionMapper.Map(TierFilterTests.Get("Radio", "snrDb"), ctx));
        Assert.IsNull(SectionMapper.Map(TierFilterTests.Get("source.RTL-SDR", "gainMode"), ctx));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AppHelpInGeneral()
    {
        (IReadOnlyList<SettingDescriptor> help, _) = AppHelpSchema.Build(new AppSettings());
        foreach (SettingDescriptor d in help)
        {
            Assert.AreEqual(SectionIds.General, SectionMapper.Map(d, Ctx("File")), d.Id.ToString());
            Assert.AreEqual(SectionIds.General, SectionMapper.Map(d, Ctx(null)), d.Id.ToString());
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void UnknownOwnerGetsOwnSection()
    {
        SettingDescriptor d = TierFilterTests.Get("Radio", "volume") with { Id = new SettingId("Logbook", "x") };
        string? id = SectionMapper.Map(d, Ctx("File"));
        Assert.AreEqual("owner:Logbook", id);
        Assert.AreEqual("Logbook", SectionMapper.TitleOf(id!));
        Assert.AreEqual(SectionIds.Recorder, SectionMapper.Map(TierFilterTests.Get("Recorder", "folder"), Ctx("File")), "the recorder has its own section");
        Assert.AreEqual("Recorder", SectionMapper.TitleOf(SectionIds.Recorder));
        Assert.AreEqual("owner:Scanner", SectionMapper.Map(TierFilterTests.Get("Scanner", "stepHz"), Ctx("File")));
        Assert.AreEqual("Radio", SectionMapper.TitleOf(SectionIds.Radio));
        Assert.AreEqual("General", SectionMapper.TitleOf(SectionIds.General));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SelectedSourceOnly()
    {
        SettingDescriptor gm = TierFilterTests.Get("source.RTL-SDR", "gainMode");
        SettingDescriptor path = TierFilterTests.Get("source.File", "path");
        Assert.AreEqual(SectionIds.Source, SectionMapper.Map(path, Ctx("File")));
        Assert.IsNull(SectionMapper.Map(gm, Ctx("File")));
        Assert.AreEqual(SectionIds.Source, SectionMapper.Map(gm, Ctx("RTL-SDR")));
        Assert.IsNull(SectionMapper.Map(path, Ctx("RTL-SDR")));
        Assert.IsNull(SectionMapper.Map(gm, Ctx(null)));
        Assert.IsNull(SectionMapper.Map(TierFilterTests.Get("source.RTL-SDR", "overloadFraction"), Ctx("RTL-SDR")));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CoreGroupsAndDefaultOrder()
    {
        Assert.AreEqual(SectionIds.Display, SectionMapper.Map(TierFilterTests.Get("core", "fft.size"), Ctx("File")));
        Assert.AreEqual(SectionIds.General, SectionMapper.Map(TierFilterTests.Get("core", "tuning.mode"), Ctx("File")));
        Assert.AreEqual("radio,source,audio,display,bookmarks,signals,recorder,decoders,satellites,connections,general", string.Join(",", SectionIds.DefaultOrder));
        Assert.IsTrue(SectionIds.AlwaysShown(SectionIds.Signals), "the Signals section holds a list and a switch, so Simple shows it too");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ScannerShowsWhatItIsDoingNotTheBareFrequency()
    {
        // Owner bug (0.2.0-beta.4): the bare "Now checking" row made a working scan look stuck; "Doing" (activity) stays.
        SettingDescriptor current = TierFilterTests.Get("Scanner", "currentHz");
        Assert.IsNull(SectionMapper.Map(current, Ctx("File")));
        SettingDescriptor state = TierFilterTests.Get("Scanner", "state");
        SettingDescriptor activity = state with { Id = new SettingId("Scanner", "activity") };
        Assert.IsNotNull(SectionMapper.Map(activity, Ctx("File")));
        Assert.AreEqual(SectionMapper.Map(state, Ctx("File")), SectionMapper.Map(activity, Ctx("File")), "beside the status");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SatellitePredictorHasNoCardOfItsOwn()
    {
        // beta.15 owner trial: the predictor's two read-only rows made a technical "Satellite Predictor" card beside Satellites.
        SettingDescriptor row = TierFilterTests.Get("Scanner", "stepHz") with { Id = new SettingId("Satellite Predictor", "orbitCount") };
        Assert.IsNull(SectionMapper.Map(row, Ctx("File")));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void OnlySelectedRadioInRadioSection()
    {
        // 3c receivers: with several radios, only the selected one's settings are in the Radio section.
        SettingDescriptor bw = TierFilterTests.Get("Radio", "bandwidth");
        SettingDescriptor bw2 = bw with { Id = new SettingId("Radio 2", "bandwidth") };
        var radios = new HashSet<string> { "Radio", "Radio 2" };
        Assert.AreEqual(SectionIds.Radio, SectionMapper.Map(bw2, new SectionContext("File", radios, "Radio 2")));
        Assert.IsNull(SectionMapper.Map(bw, new SectionContext("File", radios, "Radio 2")));
        Assert.AreEqual(SectionIds.Radio, SectionMapper.Map(bw, new SectionContext("File", radios, "Radio")));
        Assert.IsNull(SectionMapper.Map(bw2, new SectionContext("File", radios, "Radio")));
        // Not known yet, or a selection that isn't a radio (a decoder's VFO): every radio, as before.
        Assert.AreEqual(SectionIds.Radio, SectionMapper.Map(bw2, new SectionContext("File", radios)));
        Assert.AreEqual(SectionIds.Radio, SectionMapper.Map(bw2, new SectionContext("File", radios, "Pager Decoder")));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NonRadioStreamVolumeIsAudioAndOverloadFollowsSelection()
    {
        SettingDescriptor v = TierFilterTests.Get("core", "stream.Radio.volume") with { Id = new SettingId("core", "stream.Other.volume") };
        Assert.AreEqual(SectionIds.Audio, SectionMapper.Map(v, Ctx("File")));
        SettingDescriptor o = TierFilterTests.Get("source.RTL-SDR", "overloadFraction");
        Assert.IsNull(SectionMapper.Map(o, Ctx("File")));
        Assert.IsNull(SectionMapper.Map(o, Ctx("RTL-SDR")));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CoreIqSettingsInSourceSection()
    {
        var all = TierFilterTests.Fixture().ToList();
        Dictionary<string, HashSet<string>> s = Sections(all, Ctx("File"), Tier.Advanced);
        HashSet<string> source = s[SectionIds.Source];
        foreach (string key in new[] { "core/iq.dcBlock", "core/iq.invert", "core/iq.decimation" })
        {
            Assert.IsTrue(source.Contains(key), $"{key} not in the source section: {string.Join(", ", source)}");
        }

        Assert.IsFalse(s[SectionIds.General].Any(k => k.StartsWith("core/iq.", StringComparison.Ordinal)));
        // Advanced-tier: never in Simple (the Simple count stays 10, R37)
        Dictionary<string, HashSet<string>> simple = Sections(all, Ctx("File"), Tier.Simple);
        Assert.IsFalse(simple.Values.Any(set => set.Any(k => k.StartsWith("core/iq.", StringComparison.Ordinal))));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RtlTcpRowsWhenSelected()
    {
        var all = TierFilterTests.Fixture().ToList();
        Dictionary<string, HashSet<string>> s = Sections(all, Ctx("RTL-TCP"), Tier.Simple);
        AssertSet(s, SectionIds.Source, "host", "port", "gainMode");
        // Not selected: none of its rows show
        Assert.IsNull(SectionMapper.Map(TierFilterTests.Get("source.RTL-TCP", "host"), Ctx("File")));
        Assert.IsNull(SectionMapper.Map(TierFilterTests.Get("source.RTL-TCP", "overloadFraction"), Ctx("RTL-TCP")));
    }
}
