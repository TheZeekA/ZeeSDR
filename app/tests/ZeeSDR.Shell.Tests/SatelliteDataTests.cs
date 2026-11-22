// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using ZeeSDR.Shell.Decoders;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Satellites;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

internal static class SatTestData
{
    public static string Dir => Path.Combine(TestPaths.RepoRoot, "satellites");

    public static SatelliteCatalog Catalog(List<string>? log = null) =>
        SatelliteCatalog.LoadFile(Path.Combine(Dir, "satellites.json"), s => log?.Add(s));

    /// <summary>Sets a TLE line 1's epoch (yyDDD.DDDDDDDD, 14 characters from column 19) and fixes its checksum.</summary>
    public static string WithEpoch(string line1, string epoch14)
    {
        string body = line1[..18] + epoch14 + line1[32..68];
        return body + Checksum(body);
    }

    public static string Checksum(string first68)
    {
        int sum = 0;
        foreach (char c in first68)
        {
            sum += char.IsAsciiDigit(c) ? c - '0' : c == '-' ? 1 : 0;
        }

        return (sum % 10).ToString(CultureInfo.InvariantCulture);
    }

    public const string Iss1 = "1 25544U 98067A   26325.78470666  .00010099  00000+0  18759-3 0  9993";
    public const string Iss2 = "2 25544  51.6319 240.1895 0007379  51.3703 308.7945 15.49538290596182";
}

[TestClass]
public class SatelliteCatalogTests
{
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EveryEntryHasHonestFlag()
    {
        var log = new List<string>();
        SatelliteCatalog c = SatTestData.Catalog(log);
        Assert.IsEmpty(log, string.Join("; ", log));
        Assert.IsNotEmpty(c.Active);
        foreach (SatelliteInfo s in c.Active)
        {
            Assert.IsFalse(string.IsNullOrWhiteSpace(s.Why), $"{s.Name} has no why");
            Assert.IsTrue(DateTime.TryParseExact(s.VerifiedOn, "yyyy-MM-dd", CultureInfo.InvariantCulture, DateTimeStyles.None, out _), $"{s.Name} verifiedOn");
            Assert.IsNotEmpty(s.Downlinks, $"{s.Name} has no downlink");
            foreach (SatelliteDownlink d in s.Downlinks)
            {
                Assert.IsTrue(d.Hz is >= 100_000_000 and <= 500_000_000, $"{s.Name} {d.Label} frequency {d.Hz}");
                if (d.Decode is DecodeKind.Pictures or DecodeKind.Decoder)
                {
                    Assert.IsNotNull(d.Decoder, $"{s.Name} {d.Label} promises a decode without a decoder");
                }
                else
                {
                    Assert.IsNull(d.Decoder, $"{s.Name} {d.Label} names a decoder but is {d.Decode}");
                }
            }
        }

        // Pictures only where the decoder says Experimental stays honest: the why text says so.
        foreach (SatelliteInfo m in c.Active.Where(s => s.Decode == DecodeKind.Pictures))
        {
            StringAssert.Contains(m.Why, "Experimental");
            StringAssert.Contains(m.Why, "80 000");
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void DecoderFieldsMatchDecoderCatalog()
    {
        foreach (SatelliteInfo s in SatTestData.Catalog().Active)
        {
            foreach ((string? decoder, string? preset) in s.Downlinks.Select(d => (d.Decoder, d.Preset)).Append((s.Decoder, s.Preset)))
            {
                if (decoder is not null)
                {
                    Assert.IsNotNull(DecoderCatalog.ByModule(decoder), $"{s.Name}: unknown decoder {decoder}");
                }

                if (preset is not null)
                {
                    Assert.IsTrue(File.Exists(Path.Combine(TestPaths.RepoRoot, "presets", preset + ".json")), $"{s.Name}: no preset {preset}");
                }
            }
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RetiredNeverListed()
    {
        SatelliteCatalog c = SatTestData.Catalog();
        Assert.IsTrue(c.Retired.Count >= 3);
        Assert.IsTrue(c.Retired.All(r => r.Retired && r.Downlinks.Count == 0));
        foreach (int noaa in new[] { 25338, 28654, 33591 })
        {
            Assert.IsNull(c.Get(noaa));
            Assert.IsFalse(c.Active.Any(a => a.Norad == noaa));
            Assert.IsFalse(c.ActiveNorads.Contains(noaa));
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void BadEntriesAreDroppedNeverThrown()
    {
        var log = new List<string>();
        SatelliteCatalog c = SatelliteCatalog.Parse("[{\"norad\":1},{\"norad\":\"x\"},5,{\"norad\":2,\"name\":\"A\",\"why\":\"w\",\"verifiedOn\":\"2026-01-01\",\"decode\":\"bogus\"}]", log.Add);
        Assert.IsEmpty(c.All);
        Assert.HasCount(4, log);
        Assert.IsEmpty(SatelliteCatalog.Parse("{not json", _ => { }).All);
        Assert.IsEmpty(SatelliteCatalog.LoadFile(Path.Combine(TestPaths.NewTempDir("cat"), "none.json"), _ => { }).All);
    }
}

[TestClass]
public class TleTextTests
{
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ParsesValidAndRejectsBadChecksum()
    {
        string good = "ISS\n" + SatTestData.Iss1 + "\n" + SatTestData.Iss2 + "\n";
        List<TleRecord> ok = TleText.Parse(good, out int bad0);
        Assert.AreEqual(0, bad0);
        Assert.AreEqual(25544, ok.Single().Norad);
        Assert.IsTrue(Math.Abs((ok[0].EpochUtc - new DateTime(2026, 11, 21, 18, 49, 58, DateTimeKind.Utc)).TotalSeconds) < 2, "epoch is day 325 of 2026, 18:49:58 UTC");

        string flipped = good.Replace("18759-3 0  9993", "18759-3 0  9994", StringComparison.Ordinal);
        Assert.IsEmpty(TleText.Parse(flipped, out int bad1));
        Assert.AreEqual(1, bad1);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EpochsMoreThanTwoDaysAheadAreRejected()
    {
        var now = new DateTimeOffset(2026, 11, 22, 0, 0, 0, TimeSpan.Zero); // day 326.0
        string Rec(string epoch) => "A\n" + SatTestData.WithEpoch(SatTestData.Iss1, epoch) + "\n" + SatTestData.Iss2;
        Assert.HasCount(1, TleText.Parse(Rec("26327.90000000"), out int ok, now), "1.9 days ahead is believable");
        Assert.AreEqual(0, ok);
        Assert.IsEmpty(TleText.Parse(Rec("26328.10000000"), out int bad, now), "2.1 days ahead is not");
        Assert.AreEqual(1, bad);
        Assert.IsEmpty(TleText.Parse(Rec("26360.00000000"), out _, now));
        Assert.HasCount(1, TleText.Parse(Rec("26360.00000000"), out _), "without a clock there is no check");
        Assert.HasCount(1, TleText.Parse(Rec("26100.00000000"), out _, now), "old data is the staleness check's business");

        string dir = TestPaths.NewTempDir("future");
        File.WriteAllText(Path.Combine(dir, "c.txt"), Rec("26340.50000000"));
        TleData d = TleSnapshot.Load(Path.Combine(SatTestData.Dir, "tle-snapshot.txt"), Path.Combine(dir, "c.txt"), _ => { }, new Microsoft.Extensions.Time.Testing.FakeTimeProvider(now));
        Assert.IsFalse(d.CacheUsed, "a cache with a future epoch is ignored");
    }
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void YearRule()
    {
        string l1 = SatTestData.WithEpoch(SatTestData.Iss1, "98001.50000000");
        TleRecord old = TleText.Parse("A\n" + l1 + "\n" + SatTestData.Iss2, out _).Single();
        Assert.AreEqual(1998, old.EpochUtc.Year);
        string l1b = SatTestData.WithEpoch(SatTestData.Iss1, "56365.50000000");
        Assert.AreEqual(2056, TleText.Parse("A\n" + l1b + "\n" + SatTestData.Iss2, out _).Single().EpochUtc.Year);
        string l1c = SatTestData.WithEpoch(SatTestData.Iss1, "57001.50000000");
        Assert.AreEqual(1957, TleText.Parse("A\n" + l1c + "\n" + SatTestData.Iss2, out _).Single().EpochUtc.Year);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RejectsControlCharsLongNamesAndOversize()
    {
        Assert.IsEmpty(TleText.Parse("BAD\u0007NAME\n" + SatTestData.Iss1 + "\n" + SatTestData.Iss2, out int r1));
        Assert.AreEqual(1, r1);
        Assert.IsEmpty(TleText.Parse(new string('N', 25) + "\n" + SatTestData.Iss1 + "\n" + SatTestData.Iss2, out int r2));
        Assert.AreEqual(1, r2);
        Assert.IsEmpty(TleText.Parse(new string('x', TleText.MaxChars + 1), out int r3));
        Assert.AreEqual(1, r3);
        Assert.IsEmpty(TleText.Parse(SatTestData.Iss1 + "\n" + SatTestData.Iss1, out _));
    }

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void FuzzNeverThrows()
    {
        var rng = new Random(0x4C);
        string seed = "ISS\n" + SatTestData.Iss1 + "\n" + SatTestData.Iss2 + "\n";
        for (int i = 0; i < 3000; i++)
        {
            char[] chars = seed.ToCharArray();
            for (int k = rng.Next(1, 6); k > 0; k--)
            {
                chars[rng.Next(chars.Length)] = (char)rng.Next(0, 256);
            }

            string s = new string(chars)[..rng.Next(0, chars.Length + 1)];
            _ = TleText.Parse(s, out _);
        }
    }
}

[TestClass]
public class TleSnapshotTests
{
    private static string Bundled => Path.Combine(SatTestData.Dir, "tle-snapshot.txt");

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void BundledParsesAndCoversCatalog()
    {
        var log = new List<string>();
        TleData d = TleSnapshot.Load(Bundled, Path.Combine(TestPaths.NewTempDir("tle"), "none.txt"), log.Add);
        Assert.IsEmpty(log, string.Join("; ", log));
        Assert.IsFalse(d.CacheUsed);
        Assert.AreEqual(new DateTime(2026, 11, 22), d.SnapshotDateUtc);
        foreach (int id in SatTestData.Catalog().ActiveNorads)
        {
            Assert.IsTrue(d.Records.Any(r => r.Norad == id), $"snapshot lacks {id}");
        }

        Assert.IsTrue(d.Records.All(r => r.Line1.Length == 69 && r.Line2.Length == 69));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NewerCacheWins()
    {
        string dir = TestPaths.NewTempDir("tle");
        string cache = Path.Combine(dir, "tle-cache.txt");
        string newer = SatTestData.WithEpoch(SatTestData.Iss1, "26330.50000000");
        File.WriteAllText(cache, "# snapshot 2026-11-26 source celestrak.org\nISS (ZARYA)\n" + newer + "\n" + SatTestData.Iss2 + "\n");
        TleData d = TleSnapshot.Load(Bundled, cache, _ => { });
        Assert.IsTrue(d.CacheUsed);
        Assert.AreEqual(newer, d.Records.Single(r => r.Norad == 25544).Line1);
        Assert.AreEqual(new DateTime(2026, 11, 26), d.SnapshotDateUtc);
        Assert.IsTrue(d.Records.Count > 1, "the other satellites stay from the bundled file");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void OlderCacheNeverWinsEvenWithNewerFileTime()
    {
        string cache = Path.Combine(TestPaths.NewTempDir("tle"), "tle-cache.txt");
        string older = SatTestData.WithEpoch(SatTestData.Iss1, "26300.50000000");
        File.WriteAllText(cache, "ISS\n" + older + "\n" + SatTestData.Iss2 + "\n");
        TleData d = TleSnapshot.Load(Bundled, cache, _ => { });
        Assert.IsFalse(d.CacheUsed);
        Assert.AreEqual(SatTestData.Iss1, d.Records.Single(r => r.Norad == 25544).Line1);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CorruptCacheFallsBackToBundled()
    {
        string dir = TestPaths.NewTempDir("tle");
        string cache = Path.Combine(dir, "tle-cache.txt");
        File.WriteAllBytes(cache, [0xFF, 0x00, 0x13, 0x37, 0xFE]);
        var log = new List<string>();
        TleData d = TleSnapshot.Load(Bundled, cache, log.Add);
        Assert.IsFalse(d.CacheUsed);
        Assert.IsTrue(d.Records.Count >= 7);
        Assert.IsNotEmpty(log);
        File.WriteAllText(cache, new string('x', TleText.MaxChars + 10));
        Assert.IsFalse(TleSnapshot.Load(Bundled, cache, _ => { }).CacheUsed);
    }
}

[TestClass]
public class StalenessTests
{
    private static readonly DateTimeOffset Now = new(2026, 11, 22, 12, 0, 0, TimeSpan.Zero);

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ThresholdsAndSentences()
    {
        (double days, StalenessLevel level)[] cases =
        [
            (0.5, StalenessLevel.Fresh), (3.0, StalenessLevel.Fresh), (3.1, StalenessLevel.Ageing), (7.0, StalenessLevel.Ageing),
            (7.1, StalenessLevel.Old), (14.0, StalenessLevel.Old), (14.1, StalenessLevel.VeryOld), (400, StalenessLevel.VeryOld),
        ];
        foreach ((double days, StalenessLevel level) in cases)
        {
            Assert.AreEqual(level, Staleness.Assess(Now.UtcDateTime.AddDays(-days), null, Now).Level, $"{days} days");
        }

        HelpPack help = HelpPack.Embedded;
        StalenessInfo two = Staleness.Assess(new DateTime(2026, 11, 20, 12, 0, 0, DateTimeKind.Utc), null, Now);
        Assert.AreEqual("Satellite data from 20 Nov 2026 (2 days old)", Staleness.Banner(two, help, CultureInfo.InvariantCulture));
        Assert.IsNull(Staleness.Notice(two, help));
        Assert.AreEqual("Satellite data from 22 Nov 2026 (today)", Staleness.Banner(Staleness.Assess(Now.UtcDateTime, null, Now), help, CultureInfo.InvariantCulture));
        StringAssert.Contains(Staleness.Notice(Staleness.Assess(Now.UtcDateTime.AddDays(-10), null, Now), help)!, "a minute or more");
        StringAssert.Contains(Staleness.Notice(Staleness.Assess(Now.UtcDateTime.AddDays(-20), null, Now), help)!, "Update satellite data");
        Assert.AreEqual(StalenessLevel.VeryOld, Staleness.Assess(null, null, Now).Level);
        Assert.AreEqual(help.Text(HelpKeys.SatellitesNoData), Staleness.Banner(Staleness.Assess(null, null, Now), help));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ClockEarlierThanSnapshotWarns()
    {
        var epoch = new DateTime(2026, 11, 21, 0, 0, 0, DateTimeKind.Utc);
        StalenessInfo wrong = Staleness.Assess(epoch, new DateTime(2026, 11, 22), new DateTimeOffset(2026, 10, 1, 0, 0, 0, TimeSpan.Zero));
        Assert.IsTrue(wrong.ClockLooksWrong);
        Assert.IsNotNull(Staleness.ClockWarning(wrong, HelpPack.Embedded));
        Assert.AreEqual(0, wrong.AgeDays, "a data epoch in the future is age 0, not negative");
        StalenessInfo fine = Staleness.Assess(epoch, new DateTime(2026, 11, 22), Now);
        Assert.IsFalse(fine.ClockLooksWrong);
        Assert.IsNull(Staleness.ClockWarning(fine, HelpPack.Embedded));
    }
}

[TestClass]
public class CityCatalogTests
{
    private static CityCatalog Load(List<string>? log = null) => CityCatalog.LoadFile(Path.Combine(SatTestData.Dir, "cities.json"), s => log?.Add(s));

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AllCoordinatesInRange()
    {
        var log = new List<string>();
        CityCatalog c = Load(log);
        Assert.IsEmpty(log);
        Assert.IsTrue(c.All.Count >= 75);
        foreach (City city in c.All)
        {
            Assert.IsTrue(city.Lat is >= -90 and <= 90 && city.Lon is >= -180 and <= 180, city.Name);
            Assert.AreEqual(Math.Round(city.Lat, 2), city.Lat, city.Name + " is rounded to 2 decimals");
            Assert.AreEqual(Math.Round(city.Lon, 2), city.Lon);
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NzFirstAndNoDuplicates()
    {
        CityCatalog c = Load();
        int firstOther = c.All.ToList().FindIndex(x => !CityCatalog.IsNewZealand(x));
        Assert.IsTrue(firstOther >= 40, "about 40 New Zealand places");
        Assert.IsTrue(c.All.Skip(firstOther).All(x => !CityCatalog.IsNewZealand(x)), "no New Zealand place after the others begin");
        Assert.AreEqual("Cape Reinga", c.All[0].Name);
        Assert.IsTrue(c.All.Any(x => x.Name == "Bluff") && c.All.Any(x => x.Region == "Chatham Islands") && c.All.Any(x => x.Region == "Stewart Island"));
        Assert.AreEqual(c.All.Count, c.All.Select(x => x.Name).Distinct(StringComparer.Ordinal).Count());
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NearestFirst()
    {
        CityCatalog c = Load();
        IReadOnlyList<City> near = c.Nearest(-41.3, 174.8, 3); // beside Wellington
        Assert.AreEqual("Wellington", near[0].Name);
        Assert.HasCount(3, near);
        Assert.IsTrue(CityCatalog.DistanceKm(-41.3, 174.8, near[0].Lat, near[0].Lon) <= CityCatalog.DistanceKm(-41.3, 174.8, near[1].Lat, near[1].Lon));
        Assert.AreEqual("Auckland", c.Nearest(-36.9, 174.7, 1)[0].Name);
        Assert.AreEqual(0, c.Nearest(0, 0, 0).Count);
    }
}
