// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text.Json;
using Microsoft.Extensions.Time.Testing;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Satellites;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class ObserverLocationTests
{
    private sealed class Rig
    {
        public Rig()
        {
            Paths = new AppPaths(TestPaths.NewTempDir("loc"));
            Time = new FakeTimeProvider(new DateTimeOffset(2026, 11, 22, 8, 0, 0, TimeSpan.Zero));
            Store = new AppSettingsStore(Paths, new QueueDispatcher(), Time, Logs.Add);
            Store.Load();
            Catalog = new SettingsCatalog();
            (IReadOnlyList<SettingDescriptor> s, IReadOnlyDictionary<string, JsonElement> v) = AppSatellitesSchema.Build(Store.Current);
            Catalog.ReplaceOwner(AppSatellitesSchema.Owner, s, v);
            Backend = new AppSatellitesBackend(Store, Catalog) { Log = Logs.Add };
        }

        public List<string> Logs { get; } = [];

        public AppPaths Paths { get; }

        public FakeTimeProvider Time { get; }

        public AppSettingsStore Store { get; }

        public SettingsCatalog Catalog { get; }

        public AppSatellitesBackend Backend { get; }

        public EngineResult Set(string key, string json)
        {
            EngineResult? result = null;
            Backend.Set(new SettingId(AppSatellitesSchema.Owner, key), json, r => result = r);
            return result!.Value;
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ParsesBothSeparatorsAndRejectsRanges()
    {
        Assert.IsTrue(ObserverLocation.TryParse("-41.29", "174,78", out ObserverLocation l, out _));
        Assert.AreEqual(-41.29, l.Lat);
        Assert.AreEqual(174.78, l.Lon);
        Assert.IsTrue(ObserverLocation.TryParseLatitude(" +12,5 ", out double a, out _));
        Assert.AreEqual(12.5, a);
        Assert.IsTrue(ObserverLocation.TryParseLongitude("−12.5", out double b, out _), "the typographic minus is accepted");
        Assert.AreEqual(-12.5, b);
        foreach (string bad in new[] { "", "  ", "abc", "NaN", "Infinity", "1e3", "1,234.5", "1.2.3", "--1", "12°", "0x10", new string('1', 40) })
        {
            Assert.IsFalse(ObserverLocation.TryParseLatitude(bad, out _, out LocationProblem p), bad);
            Assert.AreEqual(LocationProblem.NotANumber, p, bad);
        }

        Assert.IsFalse(ObserverLocation.TryParseLatitude("90.01", out _, out LocationProblem lat));
        Assert.AreEqual(LocationProblem.LatitudeRange, lat);
        Assert.IsTrue(ObserverLocation.TryParseLatitude("90", out _, out _));
        Assert.IsFalse(ObserverLocation.TryParseLongitude("-180,5", out _, out LocationProblem lon));
        Assert.AreEqual(LocationProblem.LongitudeRange, lon);
        Assert.IsFalse(ObserverLocation.TryParse("10", "x", out _, out _));
        StringAssert.Contains(ObserverLocation.Sentence(LocationProblem.LatitudeRange, HelpPack.Embedded), "-90");

        // Typing never depends on the user's culture.
        foreach (string tag in new[] { "de-DE", "fr-FR", "tr-TR" })
        {
            (double, double) v = CultureSafetyTests.Under(tag, () =>
            {
                Assert.IsTrue(ObserverLocation.TryParse("-41,29", "174.78", out ObserverLocation x, out _));
                return (x.Lat, x.Lon);
            });
            Assert.AreEqual((-41.29, 174.78), v, tag);
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RoundsToTwoDecimals()
    {
        Assert.IsTrue(ObserverLocation.TryParse("-41.2949", "174.785", out ObserverLocation l, out _));
        Assert.AreEqual(-41.29, l.Lat);
        Assert.AreEqual(174.79, l.Lon, "halves round away from zero");
        Assert.AreEqual(0.0, ObserverLocation.Round(-0.001));
        Assert.IsFalse(double.IsNegative(ObserverLocation.Round(-0.001)), "no negative zero");

        var r = new Rig();
        Assert.IsTrue(r.Set(AppSatellitesSchema.LatitudeKey, "\"-41.29999\"").Ok);
        Assert.AreEqual(-41.3, r.Store.Current.SatelliteLatitude);
        Assert.AreEqual("-41.3", r.Catalog.ValueOf(new SettingId(AppSatellitesSchema.Owner, AppSatellitesSchema.LatitudeKey)).GetString());
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NeverLogged()
    {
        var r = new Rig();
        int changed = 0;
        r.Backend.Changed += () => changed++;
        Assert.IsTrue(r.Set(AppSatellitesSchema.LatitudeKey, "\"-41.29\"").Ok);
        Assert.IsFalse(r.Backend.Location.HasValue, "one number is not a location");
        Assert.IsTrue(r.Set(AppSatellitesSchema.LongitudeKey, "\"174.78\"").Ok);
        Assert.IsTrue(r.Backend.Location.HasValue);
        r.Backend.SetLocation(new ObserverLocation(-36.85, 174.76));
        Assert.IsFalse(r.Set(AppSatellitesSchema.LatitudeKey, "\"99\"").Ok);
        r.Backend.ClearLocation();
        r.Store.Flush();

        string logs = string.Join("\n", r.Logs);
        Assert.IsNotEmpty(logs, "the backend does log that a location was set or cleared");
        Assert.IsFalse(logs.Any(char.IsAsciiDigit), "no digit of a location in any log line: " + logs);
        Assert.AreEqual("(location hidden)", new ObserverLocation(-41.29, 174.78).ToString());
        Assert.IsTrue(changed >= 4);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public async Task ClearRemoves()
    {
        var r = new Rig();
        r.Backend.SetLocation(new ObserverLocation(-41.29, 174.78));
        r.Store.Flush();
        Assert.IsTrue(File.ReadAllText(r.Paths.ShellJson).Contains("174.78", StringComparison.Ordinal), "the location lives in shell.json");
        Assert.IsTrue((await r.Backend.InvokeAsync(new SettingId(AppSatellitesSchema.Owner, AppSatellitesSchema.ClearKey))).Ok);
        Assert.IsNull(r.Backend.Location);
        r.Store.Flush();
        string json = File.ReadAllText(r.Paths.ShellJson);
        Assert.DoesNotContain("174.78", json);
        Assert.DoesNotContain("41.29", json);
        Assert.AreEqual("", r.Catalog.ValueOf(new SettingId(AppSatellitesSchema.Owner, AppSatellitesSchema.LatitudeKey)).GetString());

        // Reloading a hand-edited file keeps only valid, rounded numbers.
        File.WriteAllText(r.Paths.ShellJson, "{\"satelliteLatitude\": 95.5, \"satelliteLongitude\": 10.123456, \"satelliteMinElevation\": 99, \"satellitePassHours\": 7}");
        var again = new AppSettingsStore(r.Paths, new QueueDispatcher(), r.Time, _ => { });
        again.Load();
        Assert.IsNull(again.Current.SatelliteLatitude);
        Assert.AreEqual(10.12, again.Current.SatelliteLongitude);
        Assert.AreEqual(60, again.Current.SatelliteMinElevation);
        Assert.AreEqual(24, again.Current.SatellitePassHours);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void OtherSettingsValidateAndPersist()
    {
        var r = new Rig();
        Assert.IsTrue(r.Set(AppSatellitesSchema.MinElevationKey, "25").Ok);
        Assert.AreEqual(25, r.Store.Current.SatelliteMinElevation);
        Assert.IsTrue(r.Set(AppSatellitesSchema.MinElevationKey, "500").Ok);
        Assert.AreEqual(60, r.Store.Current.SatelliteMinElevation);
        Assert.IsFalse(r.Set(AppSatellitesSchema.MinElevationKey, "\"x\"").Ok);
        Assert.IsTrue(r.Set(AppSatellitesSchema.PassHoursKey, "\"48\"").Ok);
        Assert.AreEqual(48, r.Store.Current.SatellitePassHours);
        Assert.IsFalse(r.Set(AppSatellitesSchema.PassHoursKey, "\"7\"").Ok);
        Assert.IsTrue(r.Set(AppSatellitesSchema.ShowUtcKey, "true").Ok);
        Assert.IsTrue(r.Store.Current.SatelliteShowUtc);
        Assert.IsFalse(r.Set(AppSatellitesSchema.ShowUtcKey, "1").Ok);
        Assert.AreEqual(EngineStatus.NotFound, r.Set("nope", "1").Status);
        Assert.IsFalse(r.Set(AppSatellitesSchema.LatitudeKey, "\"abc\"").Ok);
        StringAssert.Contains(r.Set(AppSatellitesSchema.LatitudeKey, "\"abc\"").Message, "not a number");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EverySatelliteSettingIsAdvancedWithFullHelp()
    {
        (IReadOnlyList<SettingDescriptor> settings, _) = AppSatellitesSchema.Build(new AppSettings());
        Assert.IsTrue(settings.All(s => s.Tier == Tier.Advanced), "the Simple view stays at ten settings");
        foreach (SettingDescriptor d in settings)
        {
            SettingHelp h = HelpResolver.Resolve(d, HelpPack.Embedded);
            Assert.IsFalse(string.IsNullOrWhiteSpace(h.Short), d.Id.ToString());
            if (d.Type != SettingType.Action)
            {
                Assert.IsFalse(string.IsNullOrWhiteSpace(h.Detail) || string.IsNullOrWhiteSpace(h.Effect) || string.IsNullOrWhiteSpace(h.WhenToChange), d.Id.ToString());
            }
        }

        Assert.AreEqual(SectionIds.Satellites, SectionMapper.Map(settings[0], new SectionContext(null, new HashSet<string>())));
    }
}
