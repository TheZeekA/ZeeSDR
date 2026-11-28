// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Net;
using Microsoft.Extensions.Time.Testing;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Satellites;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

/// <summary>The Satellites section's view-model against a fake <c>Satellite Predictor</c>, a fake clock and a stub HTTP handler (Phase 4c Task 7).</summary>
[TestClass]
public class SatellitesViewModelTests
{
    private static readonly DateTimeOffset Start = new(2026, 11, 22, 8, 0, 0, TimeSpan.Zero);

    public TestContext TestContext { get; set; } = null!;

    private sealed class Rig : IDisposable
    {
        public Rig(bool location = true, DateTimeOffset? now = null)
        {
            Paths = new AppPaths(TestPaths.NewTempDir("satvm"));
            Time = new FakeTimeProvider(now ?? Start);
            Ui = new QueueDispatcher();
            Store = new AppSettingsStore(Paths, Ui, Time, _ => { });
            Store.Load();
            Catalog = new SettingsCatalog();
            (IReadOnlyList<SettingDescriptor> s, IReadOnlyDictionary<string, System.Text.Json.JsonElement> v) = AppSatellitesSchema.Build(Store.Current);
            Catalog.ReplaceOwner(AppSatellitesSchema.Owner, s, v);
            Backend = new AppSatellitesBackend(Store, Catalog);
            Sats = SatTestData.Catalog();
            Http = new StubHandler { Respond = (_, _) => Task.FromResult(new HttpResponseMessage(HttpStatusCode.NotFound)) };
            string cache = Path.Combine(Paths.Root, "satellites", TleSnapshot.CacheFileName);
            Updater = new TleUpdater(Http, cache, () => Sats.ActiveNorads, Time, _ => { });
            Predictor = new FakeSatellitePredictor();
            if (location)
            {
                Backend.SetLocation(new ObserverLocation(-41.29, 174.78));
            }

            Vm = new SatellitesViewModel(Predictor, Backend, Store, Updater, Sats, CityCatalog.LoadFile(Path.Combine(SatTestData.Dir, "cities.json"), _ => { }),
                new SatellitePaths(SatTestData.Dir, cache), Ui, Time);
        }

        public AppPaths Paths { get; }

        public FakeTimeProvider Time { get; }

        public QueueDispatcher Ui { get; }

        public AppSettingsStore Store { get; }

        public SettingsCatalog Catalog { get; }

        public AppSatellitesBackend Backend { get; }

        public SatelliteCatalog Sats { get; }

        public StubHandler Http { get; }

        public TleUpdater Updater { get; }

        public FakeSatellitePredictor Predictor { get; }

        public SatellitesViewModel Vm { get; }

        public DateTime Now => Time.GetUtcNow().UtcDateTime;

        public void Dispose() => Vm.Dispose();

        /// <summary>Shows the section and waits for the first answer (passes, or a friendly sentence).</summary>
        public void Show(CancellationToken ct)
        {
            Vm.SetSectionVisible(true);
            Bounded.Wait(() => Vm.Passes.Count > 0 || Vm.HasEmptyText && Vm.EmptyText.Length > 0 && Predictor.Count("passes") + Predictor.Count("observer") > 0 || !Vm.HasLocation && Vm.HasEmptyText,
                TimeSpan.FromSeconds(20), "the first refresh", ct);
        }

        public void WaitIdle(int passCalls, CancellationToken ct) =>
            Bounded.Wait(() => Predictor.Count("passes") >= passCalls, TimeSpan.FromSeconds(20), $"{passCalls} pass calls", ct);
    }

    /// <summary>Passes fixed at the start of a test; like the engine, a later call lists only passes not yet over.</summary>
    private static Func<IReadOnlyList<int>, DateTime, int, int, IReadOnlyList<SatellitePass>> Fixed() =>
        (_, from, _, _) => Script(Start.UtcDateTime).Where(p => p.LosUtc > from).ToList();

    private static IReadOnlyList<SatellitePass> Script(DateTime now) =>
    [
        FakeSatellitePredictor.Pass(44909, now, TimeSpan.FromMinutes(60), TimeSpan.FromMinutes(12), 44),
        FakeSatellitePredictor.Pass(25544, now, TimeSpan.FromMinutes(4), TimeSpan.FromMinutes(10), 62),
        FakeSatellitePredictor.Pass(27607, now, TimeSpan.FromMinutes(-2), TimeSpan.FromMinutes(8), 14.99),
    ];

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void NoLocationShowsPrompt()
    {
        using var r = new Rig(location: false);
        r.Show(TestContext.CancellationToken);
        Assert.IsFalse(r.Vm.HasLocation);
        Assert.AreEqual("Set your location above to see when satellites pass over you.", r.Vm.EmptyText);
        Assert.IsEmpty(r.Vm.Passes);
        Assert.AreEqual(0, r.Predictor.Count("passes"), "nothing to compute without a location");
        Assert.IsFalse(r.Vm.TimerActive);
        Assert.IsNotEmpty(r.Vm.Satellites, "the satellite list shows regardless");
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void NothingRunsUntilTheSectionIsShown()
    {
        using var r = new Rig();
        r.Time.Advance(TimeSpan.FromMinutes(5));
        r.Ui.RunAll();
        Assert.IsEmpty(r.Predictor.Calls, "constructing and waiting calls nothing");
        Assert.IsFalse(r.Vm.TimerActive);
        Assert.AreEqual(0, r.Http.Calls);
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void PassesSortedAndFlagged()
    {
        using var r = new Rig();
        r.Predictor.PassesFunc = (_, from, _, _) => Script(from);
        r.Show(TestContext.CancellationToken);
        Assert.HasCount(3, r.Vm.Passes);
        CollectionAssert.AreEqual((int[])[27607, 25544, 44909], r.Vm.Passes.Select(p => p.Pass.Norad).ToArray(), "sorted by AOS, the pass in progress first");
        PassRowViewModel iss = r.Vm.Passes[1];
        Assert.AreEqual("International Space Station", iss.Name);
        Assert.IsTrue(iss.IsGood);
        CollectionAssert.AreEqual((string[])["Good pass"], iss.Chips.ToArray());
        Assert.AreEqual("Highest point 62 degrees", iss.MaxElevationText);
        Assert.AreEqual("10 min", iss.DurationText);
        Assert.AreEqual("Rises in 4 min", iss.Countdown);
        StringAssert.Contains(iss.Summary, "Rises in 4 min");
        Assert.AreEqual(new ObserverLocation(-41.29, 174.78), r.Predictor.Observers.Last());
        (IReadOnlyList<int> ids, _, int hours, int minEl) = r.Predictor.PassCalls[0];
        Assert.AreEqual(24, hours);
        Assert.AreEqual(10, minEl);
        Assert.IsTrue(ids.Count == 7 && ids.Distinct().Count() == 7 && !ids.Contains(25338), "only the catalog's listed satellites, never a retired one");
        Assert.IsTrue(r.Vm.TimerActive);
        Assert.IsFalse(r.Vm.HasEmptyText);
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void LowAndGoodChipsAtThresholds()
    {
        using var r = new Rig();
        (double el, string? chip)[] cases = [(0, "Low pass: may be weak"), (14.99, "Low pass: may be weak"), (15, null), (29.99, null), (30, "Good pass"), (88, "Good pass")];
        r.Predictor.PassesFunc = (_, from, _, _) => cases.Select((c, i) => FakeSatellitePredictor.Pass(25544, from, TimeSpan.FromMinutes(10 + 20 * i), TimeSpan.FromMinutes(9), c.el)).ToList();
        r.Show(TestContext.CancellationToken);
        Assert.HasCount(cases.Length, r.Vm.Passes);
        for (int i = 0; i < cases.Length; i++)
        {
            string[] expected = cases[i].chip is { } c ? [c] : [];
            CollectionAssert.AreEqual(expected, r.Vm.Passes[i].Chips.ToArray(), $"{cases[i].el} degrees");
        }
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void CountdownTextAndInProgress()
    {
        using var r = new Rig();
        r.Predictor.PassesFunc = Fixed();
        r.Show(TestContext.CancellationToken);
        PassRowViewModel Row(int norad) => r.Vm.Passes.First(p => p.Pass.Norad == norad); // a refresh replaces the rows, so look them up each time
        Assert.IsTrue(Row(27607).InProgress);
        Assert.AreEqual("Overhead now: ends in 6 min", Row(27607).Countdown);
        StringAssert.StartsWith(Row(27607).Times, "Now to ");
        Assert.IsFalse(Row(25544).InProgress);

        r.Time.Advance(TimeSpan.FromMinutes(3));
        r.Vm.Tick();
        Assert.AreEqual("Overhead now: ends in 3 min", Row(27607).Countdown);
        Assert.AreEqual("Rises in 1 min", Row(25544).Countdown);
        Assert.IsFalse(Row(25544).InProgress);

        r.Time.Advance(TimeSpan.FromSeconds(150)); // 30 s left on the first pass
        r.Vm.Tick();
        Assert.AreEqual("Overhead now: ends in 30 s", Row(27607).Countdown);
        Assert.IsTrue(Row(25544).InProgress);

        r.Time.Advance(TimeSpan.FromMinutes(1));
        r.Vm.Tick();
        Assert.IsFalse(r.Vm.Passes.Any(p => p.Pass.Norad == 27607), "an ended pass leaves the list");
        Assert.AreEqual("1 h 5 min", r.Vm.Duration(TimeSpan.FromMinutes(65)));
        Assert.AreEqual("45 s", r.Vm.Countdown(TimeSpan.FromSeconds(45)));
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void TimerStopsWhenHidden()
    {
        using var r = new Rig();
        r.Predictor.PassesFunc = Fixed();
        r.Show(TestContext.CancellationToken);
        Assert.IsTrue(r.Vm.TimerActive);
        r.Vm.SetSectionVisible(false);
        Assert.IsFalse(r.Vm.TimerActive, "the countdown timer is gone while the section is hidden");
        int calls = r.Predictor.Calls.Length;
        r.Time.Advance(TimeSpan.FromMinutes(10));
        r.Ui.RunAll();
        Assert.AreEqual(calls, r.Predictor.Calls.Length, "a hidden section computes nothing");
        r.Vm.Tick();
        Assert.AreEqual(calls, r.Predictor.Calls.Length, "even a stray tick does nothing when hidden");

        r.Vm.SetSectionVisible(true);
        r.WaitIdle(2, TestContext.CancellationToken);
        Bounded.Wait(() => r.Vm.TimerActive, TimeSpan.FromSeconds(20), "the timer after showing again", TestContext.CancellationToken);
        r.Vm.Dispose();
        Assert.IsFalse(r.Vm.TimerActive);
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void RefreshOnLocationChange()
    {
        using var r = new Rig();
        r.Predictor.PassesFunc = (_, from, _, _) => Script(from);
        r.Show(TestContext.CancellationToken);
        Assert.AreEqual(1, r.Predictor.Count("passes"));

        r.Backend.SetLocation(new ObserverLocation(-36.85, 174.76));
        r.WaitIdle(2, TestContext.CancellationToken);
        Bounded.Wait(() => r.Predictor.Observers.Last() == new ObserverLocation(-36.85, 174.76), TimeSpan.FromSeconds(20), "the new observer", TestContext.CancellationToken);
        Assert.AreEqual("-36.85", r.Vm.LatitudeText);

        int before = r.Predictor.Count("passes");
        r.Backend.ClearLocation();
        Bounded.Wait(() => r.Vm.EmptyText == r.Vm.Text(HelpKeys.SatellitesEmptyNoLocation), TimeSpan.FromSeconds(20), "the prompt after clearing", TestContext.CancellationToken);
        Assert.IsEmpty(r.Vm.Passes);
        Assert.AreEqual(before, r.Predictor.Count("passes"));
        Assert.IsFalse(r.Vm.HasLocation);

        r.Store.Update(a => a.SatellitePassHours = 48);
        Assert.IsTrue(r.Backend.Location is null);
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void WindowAndMinimumHeightComeFromSettings()
    {
        using var r = new Rig();
        r.Store.Update(a =>
        {
            a.SatellitePassHours = 48;
            a.SatelliteMinElevation = 25;
        });
        r.Show(TestContext.CancellationToken);
        Bounded.Wait(() => r.Predictor.PassCalls.Count > 0, TimeSpan.FromSeconds(20), "a pass call", TestContext.CancellationToken);
        Assert.AreEqual(48, r.Predictor.PassCalls[0].Hours);
        Assert.AreEqual(25, r.Predictor.PassCalls[0].MinElevation);
        Assert.AreEqual("No passes in the next 48 hours above 25 degrees. Try a lower minimum height in Settings.", r.Vm.EmptyText);
        Assert.IsFalse(r.Vm.TimerActive, "no passes, no timer");
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void StaleBannerFollowsStaleness()
    {
        using var fresh = new Rig(now: new DateTimeOffset(2026, 11, 23, 12, 0, 0, TimeSpan.Zero));
        fresh.Show(TestContext.CancellationToken);
        Bounded.Wait(() => fresh.Vm.Data.Records.Count > 0, TimeSpan.FromSeconds(20), "data", TestContext.CancellationToken);
        Assert.AreEqual(StalenessLevel.Fresh, fresh.Vm.Staleness.Level);
        StringAssert.Contains(fresh.Vm.DataBanner, "Satellite data from 21 Nov 2026");
        Assert.IsFalse(fresh.Vm.HasNotice);

        foreach ((int days, StalenessLevel level, string? sentence) in new (int, StalenessLevel, string?)[]
        {
            (5, StalenessLevel.Ageing, null), (9, StalenessLevel.Old, "a minute or more"), (30, StalenessLevel.VeryOld, "Update satellite data"),
        })
        {
            using var r = new Rig(now: Start.AddDays(days));
            r.Show(TestContext.CancellationToken);
            Bounded.Wait(() => r.Vm.Data.Records.Count > 0, TimeSpan.FromSeconds(20), "data", TestContext.CancellationToken);
            Assert.AreEqual(level, r.Vm.Staleness.Level, $"{days} days");
            StringAssert.Contains(r.Vm.DataBanner, "days old");
            if (sentence is null)
            {
                Assert.IsFalse(r.Vm.HasNotice);
            }
            else
            {
                StringAssert.Contains(r.Vm.Notice, sentence);
            }
        }

        using var early = new Rig(now: new DateTimeOffset(2026, 11, 1, 0, 0, 0, TimeSpan.Zero));
        early.Show(TestContext.CancellationToken);
        Bounded.Wait(() => early.Vm.Data.Records.Count > 0, TimeSpan.FromSeconds(20), "data", TestContext.CancellationToken);
        StringAssert.Contains(early.Vm.Notice, "Check the clock");
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void DecodeFlagTextForEachKind()
    {
        using var r = new Rig(location: false);
        Assert.AreEqual("Pictures", r.Vm.FlagText(DecodeKind.Pictures));
        Assert.AreEqual("Pictures (experimental)", r.Vm.FlagText(DecodeKind.Pictures, "meteor_demodulator"));
        Assert.AreEqual("Decoder", r.Vm.FlagText(DecodeKind.Decoder, "sstv_decoder"));
        Assert.AreEqual("Listen only", r.Vm.FlagText(DecodeKind.Listen));
        Assert.AreEqual("Can't decode", r.Vm.FlagText(DecodeKind.None));

        SatelliteRowViewModel Row(int norad) => r.Vm.Satellites.Single(s => s.Info.Norad == norad);
        Assert.AreEqual("Pictures (experimental)", Row(57166).Flag);
        Assert.AreEqual("Decoder", Row(25544).Flag);
        Assert.AreEqual("Listen only", Row(27607).Flag);
        StringAssert.Contains(Row(57166).Why, "80 000");
        Assert.IsTrue(Row(25544).DownlinkLines.Any(l => l.Contains("145.825 MHz", StringComparison.Ordinal) && l.EndsWith("(Decoder)", StringComparison.Ordinal)));
        Assert.IsTrue(Row(25544).DownlinkLines.Any(l => l.StartsWith("Crew voice (FM): 145.800 MHz", StringComparison.Ordinal) && l.EndsWith("(Listen only)", StringComparison.Ordinal)));
        Assert.IsFalse(r.Vm.Satellites.Any(s => s.Info.Retired));
        StringAssert.Contains(r.Vm.RetiredNote, "stopped sending");
        Assert.IsTrue(r.Vm.Satellites.All(s => s.Description.Contains(s.Why, StringComparison.Ordinal)));
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void DaylightChipOnlyForPictureSatellites()
    {
        using var r = new Rig();
        r.Predictor.LookFunc = (_, _, _) => new LookResult(10, 50, 900, 0, 0, true);
        r.Predictor.PassesFunc = (_, from, _, _) =>
        [
            FakeSatellitePredictor.Pass(57166, from, TimeSpan.FromMinutes(20), TimeSpan.FromMinutes(12), 40),
            FakeSatellitePredictor.Pass(25544, from, TimeSpan.FromMinutes(50), TimeSpan.FromMinutes(9), 40),
        ];
        r.Show(TestContext.CancellationToken);
        Bounded.Wait(() => r.Vm.Passes.Count >= 2, TimeSpan.FromSeconds(20), "both passes listed", TestContext.CancellationToken);
        Bounded.Wait(() => r.Vm.Passes[0].IsDaylight, TimeSpan.FromSeconds(20), "the daylight answer", TestContext.CancellationToken);
        Assert.IsTrue(r.Vm.Passes[0].IsDaylight);
        CollectionAssert.Contains(r.Vm.Passes[0].Chips.ToArray(), "Daylight");
        Assert.IsFalse(r.Vm.Passes[1].IsDaylight);
        Assert.AreEqual(1, r.Predictor.Count("look"), "only the weather satellite asks whether the pass is in daylight");
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void MissingPredictorIsFriendly()
    {
        using var r = new Rig();
        r.Predictor.Ready = new EngineResult(EngineStatus.NotFound, "no satellite predictor in this engine");
        r.Vm.SetSectionVisible(true);
        Bounded.Wait(() => r.Vm.HasEmptyText && r.Vm.EmptyText != r.Vm.Text(HelpKeys.SatellitesEmptyNoLocation), TimeSpan.FromSeconds(20), "the unavailable sentence", TestContext.CancellationToken);
        Assert.AreEqual("Satellite times are not available in this version of ZeeSDR.", r.Vm.EmptyText);
        Assert.AreEqual(0, r.Predictor.Count("passes"));
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public async Task UpdateConfirmShowsNoteAndCancelSendsNothing()
    {
        using var r = new Rig();
        string? shown = null;
        r.Vm.ConfirmUpdate = note =>
        {
            shown = note;
            return Task.FromResult(false);
        };
        await r.Vm.UpdateCommand.ExecuteAsync(null);
        StringAssert.Contains(shown, "celestrak.org");
        StringAssert.Contains(shown, "Nothing about you or your location is sent.");
        Assert.AreEqual(0, r.Http.Calls, "Cancel sends nothing");
        Assert.AreEqual("", r.Vm.UpdateStatus);
        Assert.IsFalse(r.Vm.IsUpdating);

        r.Vm.ConfirmUpdate = null;
        await r.Vm.UpdateCommand.ExecuteAsync(null);
        Assert.AreEqual(0, r.Http.Calls, "no dialog available, no update");
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public async Task UpdateRefreshesDataAndPasses()
    {
        using var r = new Rig();
        r.Predictor.PassesFunc = (_, from, _, _) => Script(from);
        r.Show(TestContext.CancellationToken);
        TleData bundled = TleSnapshot.Load(Path.Combine(SatTestData.Dir, "tle-snapshot.txt"), Path.Combine(r.Paths.Root, "none"), _ => { });
        r.Http.Respond = (req, _) =>
        {
            string group = req.RequestUri!.Query;
            bool weather = group.Contains("WEATHER", StringComparison.Ordinal);
            var sb = new System.Text.StringBuilder();
            foreach (TleRecord t in bundled.Records.Where(t => t.Name.StartsWith("METEOR", StringComparison.Ordinal) == weather))
            {
                sb.Append(t.Name).Append('\n').Append(SatTestData.WithEpoch(t.Line1, "26326.50000000")).Append('\n').Append(t.Line2).Append('\n');
            }

            return Task.FromResult(StubHandler.Text(sb.ToString()));
        };
        r.Vm.ConfirmUpdate = _ => Task.FromResult(true);
        int loadsBefore = r.Predictor.Count("load");
        await r.Vm.UpdateCommand.ExecuteAsync(null);
        Assert.AreEqual(3, r.Http.Calls);
        StringAssert.StartsWith(r.Vm.UpdateStatus, "Satellite data updated for");
        Assert.IsTrue(r.Vm.Data.CacheUsed);
        StringAssert.Contains(r.Vm.DataBanner, "22 Nov 2026");
        Assert.IsTrue(r.Predictor.Count("load") > loadsBefore, "the engine got the new data");
        Assert.IsFalse(r.Vm.IsUpdating);

        // A second press makes no request.
        await r.Vm.UpdateCommand.ExecuteAsync(null);
        Assert.AreEqual(3, r.Http.Calls);
        Assert.AreEqual("Your satellite data is already up to date.", r.Vm.UpdateStatus);
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public async Task DisposeCancelsAnUpdateInFlight()
    {
        using var r = new Rig();
        var entered = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        r.Http.Respond = async (_, ct) =>
        {
            entered.TrySetResult();
            await Task.Delay(Timeout.Infinite, ct).ConfigureAwait(false);
            return new HttpResponseMessage(HttpStatusCode.OK);
        };
        r.Vm.ConfirmUpdate = _ => Task.FromResult(true);
        Task run = r.Vm.UpdateCommand.ExecuteAsync(null);
        await entered.Task.WaitAsync(TimeSpan.FromSeconds(20));
        Assert.IsFalse(run.IsCompleted);
        r.Vm.Dispose();
        await run.WaitAsync(TimeSpan.FromSeconds(20)); // the request was aborted, not waited out
        Assert.AreEqual(1, r.Http.Calls);
        Assert.IsFalse(File.Exists(Path.Combine(r.Paths.Root, "satellites", TleSnapshot.CacheFileName)), "nothing is saved");
    }
    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void LocationTextsAndCityPicker()
    {
        using var r = new Rig(location: false);
        Assert.AreEqual("Cape Reinga (North Island)", r.Vm.Cities[0].Label, "New Zealand first when nothing is typed");
        r.Vm.LatitudeText = "-45,03";
        r.Vm.LongitudeText = "168.66";
        r.Vm.SetLocationCommand.Execute(null);
        Assert.IsTrue(r.Vm.HasLocation);
        Assert.AreEqual(-45.03, r.Store.Current.SatelliteLatitude);
        Assert.AreEqual("Queenstown (South Island)", r.Vm.Cities[0].Label, "nearest first once a location is typed");

        r.Vm.LatitudeText = "95";
        r.Vm.SetLocationCommand.Execute(null);
        StringAssert.Contains(r.Vm.LocationError, "between -90 and 90");
        Assert.AreEqual(-45.03, r.Store.Current.SatelliteLatitude, "a refused value changes nothing");

        r.Vm.SelectCityCommand.Execute(r.Vm.Cities.First(c => c.City.Name == "Dunedin"));
        Assert.AreEqual(-45.87, r.Store.Current.SatelliteLatitude);
        Assert.IsNull(r.Vm.LocationError);
        Assert.AreEqual("-45.87", r.Vm.LatitudeText);
        r.Vm.ClearLocationCommand.Execute(null);
        Assert.IsFalse(r.Vm.HasLocation);
        Assert.AreEqual("", r.Vm.LatitudeText);
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void NumbersAndTimesAreCultureSafe()
    {
        foreach (string tag in new[] { "de-DE", "fr-FR", "ar-SA" })
        {
            string text = CultureSafetyTests.Under(tag, () =>
            {
                using var r = new Rig(location: false);
                return r.Vm.Satellites.Single(s => s.Info.Norad == 25544).DownlinkLines[2] + "|" + r.Vm.Countdown(TimeSpan.FromMinutes(7)) + "|" + r.Vm.Duration(TimeSpan.FromMinutes(75));
            });
            Assert.IsTrue(text.Contains("145", StringComparison.Ordinal), tag);
        }

        string de = CultureSafetyTests.Under("de-DE", () =>
        {
            using var r = new Rig(location: false);
            return r.Vm.Satellites.Single(s => s.Info.Norad == 25544).DownlinkLines[2];
        });
        StringAssert.Contains(de, "145,825 MHz", "the display follows the user's culture; files and the engine stay invariant");
        Assert.AreEqual("2026-11-22T08:00:00Z", EngineSatellitePredictor.Iso(Start.UtcDateTime));
        Assert.IsTrue(CultureSafetyTests.Under("tr-TR", () => EngineSatellitePredictor.TryParseIso("2026-11-22T08:00:00Z", out _)));
    }

    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public void SelectingAPassLoadsItsSkyTrack()
    {
        using var r = new Rig();
        r.Predictor.PassesFunc = Fixed();
        r.Predictor.TrackFunc = (_, _, _, _) => [new TrackPoint(0, 200, 0), new TrackPoint(300, 300, 62), new TrackPoint(600, 20, 0)];
        r.Show(TestContext.CancellationToken);
        Assert.IsFalse(r.Vm.Sky.HasPass);
        r.Vm.SelectedPass = r.Vm.Passes.First(p => p.Pass.Norad == 25544);
        Bounded.Wait(() => r.Vm.Sky.Model.HasTrack, TimeSpan.FromSeconds(20), "the track", TestContext.CancellationToken);
        Assert.AreEqual(1, r.Predictor.Count("track"));
        StringAssert.StartsWith(r.Vm.Sky.Summary, "Rises in the south");
        StringAssert.Contains(r.Vm.Sky.Summary, "peaks at 62 degrees");

        r.Vm.SelectedPass = null;
        Bounded.Wait(() => !r.Vm.Sky.HasPass, TimeSpan.FromSeconds(20), "the cleared view", TestContext.CancellationToken);
    }
}