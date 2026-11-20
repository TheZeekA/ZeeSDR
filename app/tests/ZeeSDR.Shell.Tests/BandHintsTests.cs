// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Bookmarks;
using ZeeSDR.Shell.Palette;
using ZeeSDR.Shell.Presets;
using ZeeSDR.Shell.Waterfall;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class BandHintsTests
{
    private static string SdrppPlans => Path.Combine(TestPaths.RepoRoot, "engine", "sdrpp", "root", "res", "bandplans");

    private static string ZeeSdrPlans => Path.Combine(TestPaths.RepoRoot, "bandplans");

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void TypeNormalisation()
    {
        Assert.AreEqual("amateur", BandHints.NormalizeType("amateur1"));
        Assert.AreEqual("mobile", BandHints.NormalizeType("mobile.mno.vodafone"));
        Assert.AreEqual("lte", BandHints.NormalizeType("LTE.FDD.uplink"));
        Assert.AreEqual("lte", BandHints.NormalizeType("LTE.SDL"));
        Assert.AreEqual("pmr", BandHints.NormalizeType("PMR"));
        Assert.AreEqual(BandHints.For("amateur", "x"), BandHints.For("amateur1", "x"));
        Assert.AreEqual(BandHints.For("mobile", "x"), BandHints.For("mobile.mno.vodafone", "x"));
        Assert.IsNotNull(BandHints.For("aircraft", "x"));
        Assert.IsNull(BandHints.For("unheard-of", "x"));
        Assert.IsNull(BandHints.For(null, ""));
        StringAssert.Contains(BandHints.For("other", "Marine VHF"), "channel 16", "a band-name override wins over the type");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EveryShippedTypeHasAHint()
    {
        var missing = new SortedSet<string>(StringComparer.Ordinal);
        foreach (string file in Directory.GetFiles(SdrppPlans, "*.json").Concat(Directory.GetFiles(ZeeSdrPlans, "*.json")))
        {
            using JsonDocument doc = JsonDocument.Parse(File.ReadAllText(file), new JsonDocumentOptions { AllowTrailingCommas = true, CommentHandling = JsonCommentHandling.Skip });
            foreach (JsonElement b in doc.RootElement.GetProperty("bands").EnumerateArray())
            {
                string? type = b.TryGetProperty("type", out JsonElement t) && t.ValueKind == JsonValueKind.String ? t.GetString() : null;
                if (type is not null && BandHints.For(type, "") is null)
                {
                    missing.Add(type + " (" + Path.GetFileName(file) + ")");
                }
            }
        }

        Assert.IsEmpty(missing, "no hint for: " + string.Join(", ", missing));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void BandPlanCatalogAddsHintsOnlyWhereMissing()
    {
        string dir = TestPaths.NewTempDir("bp-hints");
        File.WriteAllText(Path.Combine(dir, "mine.json"),
            "{\"name\":\"Mine\",\"bands\":[{\"name\":\"Own\",\"type\":\"aviation\",\"hint\":\"My own words.\",\"start\":1,\"end\":2},"
            + "{\"name\":\"Bare\",\"type\":\"aviation\",\"start\":3,\"end\":4},{\"name\":\"Odd\",\"type\":\"zzz\",\"start\":5,\"end\":6}]}");
        var c = new BandPlanCatalog(TestPaths.NewTempDir("bp-empty"), dir, _ => { });
        using JsonDocument doc = JsonDocument.Parse(c.RawJson("Mine")!);
        JsonElement[] bands = [.. doc.RootElement.GetProperty("bands").EnumerateArray()];
        Assert.AreEqual("My own words.", bands[0].GetProperty("hint").GetString(), "a plan's own hint wins");
        Assert.AreEqual(BandHints.For("aviation", "Bare"), bands[1].GetProperty("hint").GetString());
        Assert.IsFalse(bands[2].TryGetProperty("hint", out _), "no hint for an unknown type");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NewZealandParsesAndHasAnchors()
    {
        var log = new List<string>();
        var c = new BandPlanCatalog(SdrppPlans, ZeeSdrPlans, log.Add);
        BandPlan nz = c.Get("New Zealand")!;
        Assert.IsNotNull(nz, string.Join("\n", log));
        Band fm = nz.Bands.Single(b => b.Name == "FM Broadcast");
        Assert.AreEqual(88_000_000d, fm.StartHz);
        Assert.AreEqual(108_000_000d, fm.EndHz);
        Band marine = nz.Bands.Single(b => b.Type == "marine");
        Assert.AreEqual(156_000_000d, marine.StartHz);
        Assert.IsTrue(nz.Bands.Any(b => b.Type == "amateur" && b.StartHz == 144_000_000 && b.EndHz == 148_000_000), "2 m");
        Assert.IsTrue(nz.Bands.Any(b => b.Type == "amateur" && b.StartHz == 430_000_000 && b.EndHz == 440_000_000), "70 cm");
        Assert.IsTrue(nz.Bands.Any(b => b.StartHz == 476_412_500), "UHF CB");
        Assert.IsTrue(nz.Bands.Any(b => b.Type == "ism" && b.StartHz == 433_050_000), "ISM 433");
        Assert.IsTrue(nz.Bands.Any(b => b.Type == "satellite" && b.StartHz == 137_000_000), "weather satellites");
        Assert.AreEqual(1_705_000d, nz.Bands.Single(b => b.Name == "Medium Wave Broadcast").EndHz);
        Assert.IsTrue(nz.Bands.Any(b => b.Type == "amateur" && b.StartHz == 50_000_000 && b.EndHz == 54_000_000), "6 m");
        Assert.AreEqual("New Zealand", RegionBandPlan.Pick("NZ", c.Names));
        Assert.IsEmpty(log.Where(l => l.Contains("new-zealand", StringComparison.OrdinalIgnoreCase)), string.Join("\n", log));
    }
}

[TestClass]
public class ShippedStarterListTests
{
    private static StarterListCatalog Shipped()
    {
        var logs = new List<string>();
        StarterListCatalog c = StarterListCatalog.LoadAsync(Path.Combine(TestPaths.RepoRoot, "stationlists"), logs.Add).GetAwaiter().GetResult();
        Assert.IsEmpty(logs, string.Join("\n", logs));
        return c;
    }

    private static Bookmark At(StarterList s, double mhz) =>
        s.List.Bookmarks.FirstOrDefault(b => Math.Abs(b.FrequencyHz - (mhz * 1e6)) < 0.5) // WWV and WWVH share frequencies
        ?? throw new AssertFailedException($"{s.Id} has nothing at {mhz} MHz");

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void LoadsShippedListsWithAnchors()
    {
        StarterListCatalog c = Shipped();
        Dictionary<string, StarterList> byId = c.All.ToDictionary(s => s.Id);
        foreach (StarterList s in c.All)
        {
            Assert.IsFalse(string.IsNullOrWhiteSpace(s.Description), s.Id);
            Assert.IsNotNull(s.List.Color, s.Id);
            foreach (Bookmark b in s.List.Bookmarks)
            {
                Assert.IsTrue(b.Mode is not null && RadioModes.All.Contains(b.Mode), $"{s.Id}: {b.Name} mode {b.Mode}");
                Assert.IsTrue(b.BandwidthHz > 0, $"{s.Id}: {b.Name} bandwidth");
                if (b.FrequencyHz < 24e6)
                {
                    StringAssert.Contains(b.Notes, "direct sampling or an upconverter", $"{s.Id}: {b.Name} is below 24 MHz");
                }
            }
        }

        StarterList marine = byId["marine-vhf"];
        StringAssert.Contains(At(marine, 156.800).Notes, "Distress and calling");
        Assert.AreEqual("Ch 16", At(marine, 156.800).Name);
        StringAssert.Contains(At(marine, 156.525).Notes, "data, not voice");
        Assert.AreEqual("Ch 70", At(marine, 156.525).Name);
        Assert.AreEqual("Ch 6", At(marine, 156.300).Name);
        Assert.AreEqual("NFM", At(marine, 156.800).Mode);
        Assert.AreEqual(12_500d, At(marine, 156.800).BandwidthHz);
        StringAssert.Contains(At(marine, 156.050).Notes, "160.650", "duplex channel 1 notes the coast frequency");

        StarterList cb = byId["uhf-cb-nz-au"];
        Assert.HasCount(80, cb.List.Bookmarks);
        Assert.AreEqual("Ch 1", At(cb, 476.425).Name);
        Assert.AreEqual("Ch 40", At(cb, 477.400).Name);
        Assert.AreEqual("Ch 41", At(cb, 476.4375).Name);
        StringAssert.Contains(At(cb, 476.525).Notes, "Emergency");
        CollectionAssert.AreEquivalent((string[])["NZ", "AU"], cb.Regions.ToArray());

        StarterList air = byId["aviation-emergency"];
        Assert.AreEqual("AM", At(air, 121.500).Mode);
        Assert.AreEqual("AM", At(air, 243.000).Mode);

        Assert.AreEqual(16, byId["pmr446"].List.Bookmarks.Count);
        At(byId["pmr446"], 446.00625);
        At(byId["pmr446"], 446.19375);
        At(byId["frs-gmrs-us"], 462.5625);
        At(byId["frs-gmrs-us"], 467.5625);
        At(byId["frs-gmrs-us"], 462.725);
        // The published NOAA channel numbers (review I2).
        StarterList wx = byId["noaa-weather-us"];
        Assert.HasCount(7, wx.List.Bookmarks);
        (string Name, double Mhz)[] noaa = [("WX1", 162.550), ("WX2", 162.400), ("WX3", 162.475), ("WX4", 162.425), ("WX5", 162.450), ("WX6", 162.500), ("WX7", 162.525)];
        foreach ((string n, double mhz) in noaa)
        {
            Assert.AreEqual(n, At(wx, mhz).Name, $"{mhz} MHz");
        }

        Assert.AreEqual("Ch 87", At(marine, 157.375).Name);
        Assert.AreEqual("Ch 88", At(marine, 157.425).Name);
        StringAssert.Contains(At(marine, 161.975).Notes, "data, not voice");
        Assert.AreEqual("AIS 2", At(marine, 162.025).Name);
        StringAssert.Contains(At(cb, 476.950).Notes, "no voice", "UHF CB channel 22");
        StringAssert.Contains(At(cb, 476.425).Notes, "Repeater output", "UHF CB channel 1");
        Assert.AreEqual("CB 1", At(byId["cb-27mhz"], 26.965).Name);
        StringAssert.Contains(At(byId["cb-27mhz"], 27.065).Notes, "Emergency");
        Assert.AreEqual("CB 19", At(byId["cb-27mhz"], 27.185).Name);
        Assert.AreEqual("CB 40", At(byId["cb-27mhz"], 27.405).Name);
        At(byId["time-signals"], 10.0);
        At(byId["time-signals"], 7.850);
        At(byId["aprs-and-iss"], 144.575);
        At(byId["aprs-and-iss"], 145.800);
        StringAssert.Contains(At(byId["aprs-and-iss"], 437.800).Notes, "repeater");
        StringAssert.Contains(At(byId["aprs-and-iss"], 144.575).Name, "New Zealand");
        StringAssert.Contains(At(byId["aprs-and-iss"], 145.175).Name, "Australia");
        StringAssert.Contains(At(byId["aprs-and-iss"], 145.800).Notes, "passes overhead");
        StringAssert.Contains(At(byId["aprs-and-iss"], 145.825).Notes, "Packet");
    }

    /// <summary>Review I3: no shipped list or band plan carries UTF-8 text mis-decoded as ANSI ("â€", "Ã").</summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ShippedDataHasNoMojibake()
    {
        string[] files = [.. Directory.GetFiles(Path.Combine(TestPaths.RepoRoot, "stationlists"), "*.json"),
            .. Directory.GetFiles(Path.Combine(TestPaths.RepoRoot, "bandplans"), "*.json")];
        Assert.IsNotEmpty(files);
        foreach (string f in files)
        {
            // JSON escapes too: parse, then look at every string value.
            using JsonDocument doc = JsonDocument.Parse(File.ReadAllText(f));
            foreach (string s in Strings(doc.RootElement))
            {
                Assert.IsFalse(s.Contains("â€", StringComparison.Ordinal) || s.Contains('Ã'), $"{Path.GetFileName(f)}: '{s}'");
            }
        }

        static IEnumerable<string> Strings(JsonElement e) => e.ValueKind switch
        {
            JsonValueKind.String => [e.GetString()!],
            JsonValueKind.Object => e.EnumerateObject().SelectMany(p => Strings(p.Value)),
            JsonValueKind.Array => e.EnumerateArray().SelectMany(Strings),
            _ => [],
        };
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RegionFirstForNewZealand()
    {
        IReadOnlyList<StarterList> nz = Shipped().For("NZ");
        Assert.AreEqual("uhf-cb-nz-au", nz[0].Id, "the NZ-tagged list first");
        Assert.IsTrue(nz.Skip(1).All(s => !s.Regions.Contains("NZ")));
    }
}
