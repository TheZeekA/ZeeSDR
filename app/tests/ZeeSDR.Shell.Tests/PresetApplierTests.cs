// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Palette;
using ZeeSDR.Shell.Presets;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

/// <summary>
/// A <see cref="MainViewModelTests.MainRig"/> initialised over the fake engine, with the real band plans, the shipped presets,
/// an <see cref="AppDisplayBackend"/> and a <see cref="PresetApplier"/>. The engine's mode echo goes through the UI queue
/// (R17), and <see cref="Run{T}"/> pumps that queue with a single-threaded synchronization context, as in the app.
/// </summary>
internal sealed class PresetRig : IDisposable
{
    private readonly CancellationToken ct;

    public PresetRig(TestContext tc, string region = "DE", Action<FakeEngine>? setup = null)
    {
        ct = tc.CancellationToken;
        Main = new MainViewModelTests.MainRig(tc, setup);
        Main.Engine.Post = a => Main.Ui.Post(a);
        Assert.IsTrue(Main.Init().Ok);
        Bands = new BandPlanCatalog(Path.Combine(TestPaths.RepoRoot, "engine", "sdrpp", "root", "res", "bandplans"),
            TestPaths.NewTempDir("bands"), _ => { });
        (IReadOnlyList<SettingDescriptor> s, IReadOnlyDictionary<string, JsonElement> v) =
            AppDisplaySchema.Build(["Aurora"], Bands.Names, Main.Store.Current.Display);
        Main.Catalog.ReplaceOwner(AppDisplaySchema.Owner, s, v);
        Display = new AppDisplayBackend(Main.Store, Main.Catalog, () => { });
        Presets = PresetCatalogTests.LoadShipped();
        Applier = new PresetApplier(Main.Engine, Main.Main, Main.Catalog, Display, Bands, region, Main.Time);
        Main.Engine.ClearCalls();
    }

    public MainViewModelTests.MainRig Main { get; }

    public FakeEngine Engine => Main.Engine;

    public BandPlanCatalog Bands { get; }

    public AppDisplayBackend Display { get; }

    public PresetCatalog Presets { get; }

    public PresetApplier Applier { get; }

    public Preset Get(string id) => Presets.Get(id) ?? throw new AssertFailedException("no preset " + id);

    public PresetResult Apply(string id) => Run(() => Applier.ApplyAsync(Get(id)));

    public PresetResult Apply(Preset p) => Run(() => Applier.ApplyAsync(p));

    /// <summary>Starts <paramref name="start"/> on the "UI thread" and pumps the UI queue until it completes.</summary>
    public T Run<T>(Func<Task<T>> start)
    {
        Task<T> t = Start(start);
        Pump(() => t.IsCompleted, "task");
        return t.GetAwaiter().GetResult();
    }

    public void Run(Func<Task> start) => Run(async () =>
    {
        await start().ConfigureAwait(true);
        return 0;
    });

    /// <summary>Starts <paramref name="start"/> under the dispatcher context without waiting.</summary>
    public Task<T> Start<T>(Func<Task<T>> start)
    {
        SynchronizationContext? before = SynchronizationContext.Current;
        SynchronizationContext.SetSynchronizationContext(new DispatcherContext(Main.Ui));
        try
        {
            return start();
        }
        finally
        {
            SynchronizationContext.SetSynchronizationContext(before);
        }
    }

    /// <summary>Runs the UI queue (under the dispatcher context) until <paramref name="done"/>.</summary>
    public void Pump(Func<bool> done, string what)
    {
        SynchronizationContext? before = SynchronizationContext.Current;
        SynchronizationContext.SetSynchronizationContext(new DispatcherContext(Main.Ui));
        try
        {
            Bounded.Wait(() =>
            {
                Main.Ui.RunAll();
                return done();
            }, Bounded.Io, what + "; calls: " + string.Join(" | ", Engine.Calls), ct);
        }
        finally
        {
            SynchronizationContext.SetSynchronizationContext(before);
        }
    }

    /// <summary>Sets a radio setting as another control would, and lets its (asynchronous) echo arrive.</summary>
    public void SetRadio(string key, string json)
    {
        EngineResult r = Run(() => Engine.SetValueAsync("Radio", key, json));
        Assert.IsTrue(r.Ok, r.Message);
        Main.Ui.RunAll();
    }

    public string ValueOf(string owner, string key) => Main.Catalog.ValueOf(new SettingId(owner, key)).GetRawText();

    public bool IsVisible(string owner, string key) => Main.Catalog.TryGet(new SettingId(owner, key), out SettingDescriptor d) && d.Visible;

    /// <summary>The settings and tunes sent, in order.</summary>
    public string[] Sent() => Main.CallsOf("SetValueAsync", "SetValueCoalesced", "TuneVfoAsync");

    public void Dispose() => Main.Dispose();

    /// <summary>A single-threaded context: continuations are queued on the test's dispatcher and run by its pump.</summary>
    private sealed class DispatcherContext(QueueDispatcher ui) : SynchronizationContext
    {
        public override void Post(SendOrPostCallback d, object? state) => ui.Post(() => d(state));

        public override void Send(SendOrPostCallback d, object? state) => d(state);

        public override SynchronizationContext CreateCopy() => this;
    }
}

[TestClass]
public class PresetApplierTests
{
    private static string[] A(params string[] items) => items;

    public TestContext TestContext { get; set; } = null!;

    private static Preset Parse(string json)
    {
        Preset? p = PresetCatalog.Parse(json, shipped: true, out string? problem);
        Assert.IsNotNull(p, problem);
        return p;
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void AppliesInOrder()
    {
        using var rig = new PresetRig(TestContext);

        PresetResult r = rig.Apply("airband");

        Assert.AreEqual(PresetOutcome.Applied, r.Outcome, r.Message);
        CollectionAssert.AreEqual(A(
            "SetValueAsync(Radio, mode, \"AM\")",
            "SetValueAsync(Radio, bandwidth, 10000)",
            "SetValueAsync(Radio, snapInterval, 25000)",
            "SetValueAsync(Radio, noiseReduction, \"light\")", // after the mode shows its own settings; Airband asks for Light
            "TuneVfoAsync(Radio, 125000000)"), rig.Sent());
        Assert.AreEqual(125_000_000d, rig.Main.Main.TunedHz);
        Assert.AreEqual(1, rig.Applier.AppliedCount);
        StringAssert.Contains(r.Message, "Airband");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void KeepsFrequencyInsideRange()
    {
        using var rig = new PresetRig(TestContext);
        rig.Run(() => rig.Main.Main.TuneAsync(101_100_000));
        Assert.AreEqual(101_100_000d, rig.Main.Main.TunedHz);
        rig.Engine.ClearCalls();

        PresetResult r = rig.Apply("fm-broadcast");

        Assert.AreEqual(PresetOutcome.Applied, r.Outcome, r.Message);
        Assert.AreEqual(0, rig.Engine.CountCalls("TuneVfoAsync"), string.Join(" | ", rig.Sent()));
        Assert.AreEqual(101_100_000d, rig.Main.Main.TunedHz, "the station you're on survives");
        CollectionAssert.Contains(rig.Sent(), "SetValueAsync(Radio, mode, \"WFM\")");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void FmBroadcastTurnsOnRds()
    {
        using var rig = new PresetRig(TestContext);
        Assert.AreEqual("false", rig.ValueOf("Radio", "rds"), "RDS starts off");

        PresetResult r = rig.Apply("fm-broadcast");

        Assert.AreEqual(PresetOutcome.Applied, r.Outcome, r.Message);
        string[] sent = rig.Sent();
        int de = Array.IndexOf(sent, "SetValueAsync(Radio, deemphasis, \"50us\")");
        int rds = Array.IndexOf(sent, "SetValueAsync(Radio, rds, true)");
        Assert.IsGreaterThanOrEqualTo(0, rds, string.Join(" | ", sent));
        Assert.IsGreaterThan(de, rds, "RDS comes after the de-emphasis: " + string.Join(" | ", sent));
        rig.Main.Ui.RunAll();
        Assert.AreEqual("true", rig.ValueOf("Radio", "rds"));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void RdsOnlyWhenVisibleAndReportsFailure()
    {
        using (var rig = new PresetRig(TestContext))
        {
            Preset amWithRds = Parse("{\"schema\":\"zeesdr-preset/1\",\"id\":\"am-rds\",\"label\":\"AM\",\"description\":\"x\"," +
                "\"rangesHz\":[[118000000,137000000]],\"mode\":\"AM\",\"rds\":true}");
            PresetResult r = rig.Apply(amWithRds);
            Assert.AreEqual(PresetOutcome.Applied, r.Outcome, r.Message);
            Assert.IsFalse(rig.Sent().Any(c => c.Contains("rds", StringComparison.Ordinal)), "RDS is hidden outside WFM: " + string.Join(" | ", rig.Sent()));
        }

        using (var rig = new PresetRig(TestContext))
        {
            rig.SetRadio("mode", "\"AM\"");
            bool armed = false;
            rig.Main.Catalog.Changed += c =>
            {
                if (!armed && c.Kind == SettingsChangeKind.Values && c.Keys.Contains("mode") && rig.ValueOf("Radio", "mode") == "\"WFM\"")
                {
                    armed = true;
                    rig.Engine.FailNext("SetValueAsync", EngineStatus.Rejected, "no RDS here");
                }
            };
            rig.Engine.ClearCalls();
            Preset wfmRds = Parse("{\"schema\":\"zeesdr-preset/1\",\"id\":\"wfm-rds\",\"label\":\"FM\",\"description\":\"x\"," +
                "\"rangesHz\":[[87500000,108000000]],\"tuneHz\":100000000,\"mode\":\"WFM\",\"rds\":true}");

            PresetResult r = rig.Apply(wfmRds);

            Assert.AreEqual(PresetOutcome.Failed, r.Outcome);
            Assert.AreEqual("Changed the mode to WFM, but couldn't set RDS decoding: no RDS here", r.Message);
            Assert.AreEqual("false", rig.ValueOf("Radio", "rds"));
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void DeemphasisOnlyWhenVisible()
    {
        using (var rig = new PresetRig(TestContext))
        {
            Preset amWithDeemphasis = Parse("{\"schema\":\"zeesdr-preset/1\",\"id\":\"am-de\",\"label\":\"AM\",\"description\":\"x\"," +
                "\"rangesHz\":[[118000000,137000000]],\"mode\":\"AM\",\"deemphasis\":\"50us\"}");
            PresetResult r = rig.Apply(amWithDeemphasis);
            Assert.AreEqual(PresetOutcome.Applied, r.Outcome, r.Message);
            Assert.IsFalse(rig.Sent().Any(c => c.Contains("deemphasis", StringComparison.Ordinal)), string.Join(" | ", rig.Sent()));
            Assert.IsFalse(rig.IsVisible("Radio", "deemphasis"));
        }

        using (var us = new PresetRig(TestContext, region: "US"))
        {
            us.Apply("fm-broadcast");
            CollectionAssert.Contains(us.Sent(), "SetValueAsync(Radio, deemphasis, \"75us\")");
        }
    }

    /// <summary>Owner request (0.2.0-beta.7): picking a preset leaves nothing of the previous one behind.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ApplyingAPresetResetsLeftoverRadioSettings()
    {
        using var rig = new PresetRig(TestContext);
        rig.Apply("fm-broadcast");
        rig.SetRadio("squelchEnabled", "true");
        rig.SetRadio("noiseBlankerEnabled", "true");
        rig.SetRadio("highPass", "true");
        Assert.AreEqual("true", rig.ValueOf("Radio", "rds"));
        rig.Engine.ClearCalls();

        PresetResult r = rig.Apply("marine-vhf");
        rig.Main.Ui.RunAll();

        Assert.AreEqual(PresetOutcome.Applied, r.Outcome, r.Message);
        Assert.AreEqual("false", rig.ValueOf("Radio", "squelchEnabled"), string.Join(" | ", rig.Sent()));
        if (rig.IsVisible("Radio", "noiseBlankerEnabled"))
        {
            Assert.AreEqual("false", rig.ValueOf("Radio", "noiseBlankerEnabled"));
        }

        if (rig.IsVisible("Radio", "highPass"))
        {
            Assert.AreEqual("false", rig.ValueOf("Radio", "highPass"));
        }

        Assert.AreEqual("false", rig.ValueOf("Radio", "rds"), "RDS goes off outside FM broadcast");
        Assert.AreEqual("\"none\"", rig.ValueOf("Radio", "deemphasis"), "NFM has no de-emphasis");
        CollectionAssert.Contains(rig.Sent(), "SetValueAsync(Radio, snapInterval, 25000)");
    }

    /// <summary>Phase 4b: the ISS picture and APRS presets tune and offer their decoder; nothing is ever turned on.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NewDecoderPresetsOnlyOffer()
    {
        using var rig = new PresetRig(TestContext);
        PresetResult sstv = rig.Apply("iss-sstv");
        Assert.AreEqual(PresetOutcome.Applied, sstv.Outcome, sstv.Message);
        Assert.AreEqual("sstv_decoder", sstv.OfferDecoder);
        PresetResult aprs = rig.Apply("aprs-nz");
        Assert.AreEqual(PresetOutcome.Applied, aprs.Outcome, aprs.Message);
        Assert.AreEqual("aprs_decoder", aprs.OfferDecoder);
        Assert.AreEqual(0, rig.Engine.CountCalls("EnableInstanceAsync"), "a preset only offers a decoder: " + string.Join(" | ", rig.Sent()));
    }

    /// <summary>"Reduce hiss &amp; static": a preset sets its level, and the next preset that names none puts it back to Off.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ApplyingAPresetSetsAndThenResetsTheNoiseReductionLevel()
    {
        using var rig = new PresetRig(TestContext);
        Assert.AreEqual(PresetOutcome.Applied, rig.Apply("airband").Outcome);
        Assert.AreEqual("\"light\"", rig.ValueOf("Radio", "noiseReduction"), "airband asks for Light: " + string.Join(" | ", rig.Sent()));

        Assert.AreEqual(PresetOutcome.Applied, rig.Apply("shortwave-broadcast").Outcome);
        Assert.AreEqual("\"medium\"", rig.ValueOf("Radio", "noiseReduction"));

        Assert.AreEqual(PresetOutcome.Applied, rig.Apply("pagers").Outcome);
        Assert.AreEqual("\"off\"", rig.ValueOf("Radio", "noiseReduction"), "a preset that names no level leaves nothing of the last one behind");

        rig.SetRadio("noiseReduction", "\"strong\"");
        Assert.AreEqual(PresetOutcome.Applied, rig.Apply("fm-broadcast").Outcome);
        Assert.AreEqual("\"off\"", rig.ValueOf("Radio", "noiseReduction"), "FM broadcast is Off");
    }

    /// <summary>The old mode is put back to Off first, so a level chosen there does not wait for the way back.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void TheOldModesLevelIsClearedBeforeTheModeChanges()
    {
        using var rig = new PresetRig(TestContext);
        rig.Apply("airband");
        rig.SetRadio("noiseReduction", "\"strong\"");
        rig.Engine.ClearCalls();
        rig.Apply("pagers");
        string[] sent = rig.Sent();
        int off = Array.FindIndex(sent, c => c.Contains("noiseReduction, \"off\"", StringComparison.Ordinal));
        int mode = Array.FindIndex(sent, c => c.Contains(", mode,", StringComparison.Ordinal));
        Assert.IsTrue(off >= 0 && mode >= 0 && off < mode, string.Join(" | ", sent));
    }
    /// <summary>Owner bug (beta.10): FM broadcast after another preset must end exactly as a fresh FM broadcast does.</summary>
    [TestMethod, Timeout(120000, CooperativeCancellation = true)]
    public void FmBroadcastAfterAnyPresetEndsLikeAFreshApply()
    {
        string[] keys = ["mode", "bandwidth", "snapInterval", "deemphasis", "rds", "squelchEnabled", "noiseBlankerEnabled", "highPass", "noiseReduction", "stereo"];
        string[] fresh;
        double freshHz;
        string[] ids;
        using (var rig = new PresetRig(TestContext))
        {
            Assert.AreEqual(PresetOutcome.Applied, rig.Apply("fm-broadcast").Outcome);
            fresh = keys.Select(k => k + "=" + rig.ValueOf("Radio", k)).ToArray();
            freshHz = rig.Main.Main.TunedHz;
            ids = rig.Presets.All.Where(p => !p.InfoOnly && p.Id != "fm-broadcast").Select(p => p.Id).ToArray();
        }

        foreach (string id in ids)
        {
            using var rig = new PresetRig(TestContext);
            Assert.AreEqual(PresetOutcome.Applied, rig.Apply(id).Outcome, id);
            rig.SetRadio("squelchEnabled", "true");
            rig.SetRadio("noiseReduction", "\"strong\"");
            Assert.AreEqual(PresetOutcome.Applied, rig.Apply("fm-broadcast").Outcome, id);
            string[] got = keys.Select(k => k + "=" + rig.ValueOf("Radio", k)).ToArray();
            CollectionAssert.AreEqual(fresh, got, "after " + id + ": " + string.Join(" | ", rig.Sent()));
            Assert.IsTrue(rig.Get("fm-broadcast").Covers(rig.Main.Main.TunedHz, "DE"), $"after {id} tuned to {rig.Main.Main.TunedHz}");
            Assert.AreEqual(freshHz, rig.Main.Main.TunedHz, 1e6, "after " + id);
        }
    }

    /// <summary>A preset that already matches sends no reset (no needless chatter to the radio).</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NoResetIsSentWhenTheRadioAlreadyMatches()
    {
        using var rig = new PresetRig(TestContext);
        rig.Apply("airband");
        Assert.IsFalse(rig.Sent().Any(c => c.Contains("squelchEnabled", StringComparison.Ordinal) || c.Contains("noiseBlanker", StringComparison.Ordinal)
            || c.Contains("highPass", StringComparison.Ordinal)), string.Join(" | ", rig.Sent()));
    }

    /// <summary>Single sideband follows the band convention: LSB below 10 MHz, USB from 10 MHz.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SidebandFollowsTheBandConvention()
    {
        using (var rig = new PresetRig(TestContext))
        {
            rig.Apply("hf-ham-ssb");
            CollectionAssert.Contains(rig.Sent(), "SetValueAsync(Radio, mode, \"USB\")", "tunes to 14.2 MHz: USB");
        }

        using (var rig = new PresetRig(TestContext))
        {
            Assert.IsTrue(rig.Run(() => rig.Main.Main.TuneAsync(7_100_000)).Ok);
            Assert.AreEqual(7_100_000d, rig.Main.Main.TunedHz);
            rig.Engine.ClearCalls();
            rig.Apply("hf-ham-ssb");
            CollectionAssert.Contains(rig.Sent(), "SetValueAsync(Radio, mode, \"LSB\")", "on 7.1 MHz inside the preset: LSB");
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void FixedCentreSourceAppliesModeAndSaysSo()
    {
        using var rig = new PresetRig(TestContext, setup: e => e.CenterLocked = true);
        Assert.IsTrue(rig.Main.Main.CenterLocked, "the File source has a fixed centre");

        PresetResult r = rig.Apply("airband");

        Assert.AreEqual(PresetOutcome.AppliedNotTuned, r.Outcome, r.Message);
        StringAssert.Contains(r.Message, "can't be tuned");
        StringAssert.Contains(r.Message, "125 MHz");
        Assert.AreEqual("\"AM\"", rig.ValueOf("Radio", "mode"));
        CollectionAssert.Contains(rig.Sent(), "SetValueAsync(Radio, bandwidth, 10000)");
        CollectionAssert.Contains(rig.Sent(), "TuneVfoAsync(Radio, 125000000)");
        Assert.AreEqual(1, rig.Applier.AppliedCount);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ModeFailureStopsAndReports()
    {
        using var rig = new PresetRig(TestContext);
        rig.Engine.FailNext("SetValueAsync", EngineStatus.Rejected, "nope");

        PresetResult r = rig.Apply("airband");

        Assert.AreEqual(PresetOutcome.Failed, r.Outcome);
        Assert.AreEqual("nope", r.Message);
        CollectionAssert.AreEqual(A("SetValueAsync(Radio, mode, \"AM\")"), rig.Sent(), "nothing after the failure is sent");
        Assert.AreEqual(0, rig.Applier.AppliedCount);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void BandwidthRefusalLeavesItAndAppliesTheRest()
    {
        using var rig = new PresetRig(TestContext);
        bool armed = false;
        rig.Main.Catalog.Changed += c =>
        {
            if (!armed && c.Kind == SettingsChangeKind.Values && c.Keys.Contains("mode") && rig.ValueOf("Radio", "mode") == "\"AM\"")
            {
                armed = true;
                rig.Engine.FailNext("SetValueAsync", EngineStatus.OutOfRange, "too wide");
            }
        };

        PresetResult r = rig.Apply("airband");

        // Owner bug (0.2.0-beta.2): a refused bandwidth stopped the whole preset (no tune, no decoder offer).
        Assert.AreEqual(PresetOutcome.Applied, r.Outcome, r.Message);
        StringAssert.EndsWith(r.Message, " The bandwidth was left as before (too wide).");
        CollectionAssert.IsSubsetOf(A("SetValueAsync(Radio, mode, \"AM\")", "SetValueAsync(Radio, bandwidth, 10000)"), rig.Sent());
        Assert.IsTrue(rig.Sent().Any(c => c.StartsWith("SetValueAsync(Radio, snapInterval", StringComparison.Ordinal)), "the step still applies: " + string.Join(" | ", rig.Sent()));
        Assert.AreEqual(1, rig.Applier.AppliedCount);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void StepFailureListsEverythingApplied()
    {
        using var rig = new PresetRig(TestContext);
        rig.Main.Catalog.Changed += c =>
        {
            if (c.Kind == SettingsChangeKind.Values && c.Keys.Contains("bandwidth"))
            {
                rig.Engine.FailNext("SetValueAsync", EngineStatus.Rejected, "");
            }
        };

        PresetResult r = rig.Apply("airband");

        Assert.AreEqual(PresetOutcome.Failed, r.Outcome);
        Assert.AreEqual("Changed the mode to AM and set the bandwidth, but couldn't set the tuning step: the radio refused it", r.Message);
        Assert.AreEqual(0, rig.Engine.CountCalls("TuneVfoAsync"));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ModeThatNeverShowsLeavesModeSettingsAndSaysSo()
    {
        using var rig = new PresetRig(TestContext);
        var log = new List<string>();
        rig.Applier.Log = log.Add;
        rig.Engine.Post = _ => { }; // the mode's echo (and its visibility flips) never arrive
        Assert.IsTrue(rig.IsVisible("Radio", "bandwidth"), "WFM shows the bandwidth row");

        Task<PresetResult> apply = rig.Start(() => rig.Applier.ApplyAsync(rig.Get("airband")));
        rig.Main.Ui.RunAll();
        Assert.IsFalse(apply.IsCompleted, "it waits for the mode");
        rig.Main.Time.Advance(PresetApplier.ModeWait);
        rig.Pump(() => apply.IsCompleted, "apply after the mode wait");

        PresetResult r = apply.Result;
        Assert.AreEqual(PresetOutcome.Applied, r.Outcome, r.Message);
        StringAssert.Contains(r.Message, "didn't confirm the new mode");
        StringAssert.Contains(r.Message, "bandwidth was left as before");
        Assert.IsFalse(rig.Sent().Any(c => c.Contains("bandwidth", StringComparison.Ordinal)), string.Join(" | ", rig.Sent()));
        CollectionAssert.Contains(rig.Sent(), "SetValueAsync(Radio, snapInterval, 25000)", "the step doesn't depend on the mode");
        string[] warnings = log.Where(l => l.Contains("didn't show the mode", StringComparison.Ordinal)).ToArray();
        Assert.HasCount(1, warnings);
        StringAssert.Contains(warnings[0], "airband");
        StringAssert.Contains(warnings[0], "AM");
        Assert.IsTrue(log.Any(l => l.Contains("presets: airband: applying;", StringComparison.Ordinal)), "the apply logs the radio's state");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void WaitsForPendingSourceSwitch()
    {
        using var rig = new PresetRig(TestContext);
        rig.Engine.SelectDelay = TimeSpan.FromSeconds(1);
        Task<int> select = rig.Start(async () =>
        {
            await rig.Main.Main.SelectSourceAsync("RTL-SDR").ConfigureAwait(true);
            return 0;
        });
        Assert.IsTrue(rig.Main.Main.IsSourceSwitching);

        Task<PresetResult> apply = rig.Start(() => rig.Applier.ApplyAsync(rig.Get("airband")));
        rig.Main.Ui.RunAll();
        Assert.IsFalse(apply.IsCompleted, "it waits for the switch");
        Assert.AreEqual(0, rig.Engine.CountCalls("SetValueAsync"), "nothing is sent while the source switches");

        rig.Main.Time.Advance(TimeSpan.FromSeconds(1));
        rig.Pump(() => apply.IsCompleted && select.IsCompleted, "apply after the switch");

        Assert.AreEqual(PresetOutcome.Applied, apply.Result.Outcome, apply.Result.Message);
        string[] calls = rig.Engine.Calls.ToArray();
        int selected = Array.FindIndex(calls, c => c.StartsWith("SelectSourceAsync(RTL-SDR", StringComparison.Ordinal));
        int mode = Array.IndexOf(calls, "SetValueAsync(Radio, mode, \"AM\")");
        Assert.IsTrue(selected >= 0 && mode > selected, string.Join(" | ", calls));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void WaitsForPendingSourceSwitchAtMostTenSeconds()
    {
        using var rig = new PresetRig(TestContext);
        rig.Engine.SelectDelay = TimeSpan.FromSeconds(30);
        rig.Start(async () =>
        {
            await rig.Main.Main.SelectSourceAsync("RTL-SDR").ConfigureAwait(true);
            return 0;
        });
        Task<PresetResult> apply = rig.Start(() => rig.Applier.ApplyAsync(rig.Get("airband")));
        rig.Main.Ui.RunAll();
        rig.Main.Time.Advance(PresetApplier.SwitchWait);
        rig.Pump(() => apply.IsCompleted, "apply gives up");

        Assert.AreEqual(PresetOutcome.Failed, apply.Result.Outcome);
        Assert.AreEqual(0, rig.Engine.CountCalls("SetValueAsync"));
        rig.Main.Time.Advance(TimeSpan.FromSeconds(30));
        rig.Pump(() => !rig.Main.Main.IsSourceSwitching, "switch ends");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void InfoOnlySendsNothing()
    {
        using var rig = new PresetRig(TestContext);

        Preset info = PresetCatalog.Parse(
            "{\"schema\":\"zeesdr-preset/1\",\"id\":\"info\",\"label\":\"Info\",\"description\":\"Just words.\",\"rangesHz\":[[1000000,2000000]],\"infoOnly\":true}",
            shipped: false, out string? problem)!;
        Assert.IsNotNull(info, problem);

        PresetResult r = rig.Apply(info);

        Assert.AreEqual(PresetOutcome.InfoOnly, r.Outcome);
        Assert.AreEqual(info.Description, r.Message);
        Assert.IsEmpty(rig.Engine.Calls);
        Assert.AreEqual(0, rig.Applier.AppliedCount);
        Assert.AreEqual("\"General\"", rig.ValueOf("app.display", "bandPlan"));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void AppliesDeemphasisAfterModeSwitch()
    {
        using var rig = new PresetRig(TestContext, region: "US");
        Task<EngineResult> set = rig.Engine.SetValueAsync("Radio", "mode", "\"AM\"");
        Assert.IsTrue(set.IsCompleted);
        EngineResult am = set.Result;
        Assert.IsTrue(am.Ok);
        Assert.AreEqual("\"WFM\"", rig.ValueOf("Radio", "mode"), "the echo is asynchronous: it hasn't arrived yet");
        rig.Main.Ui.RunAll();
        Assert.AreEqual("\"AM\"", rig.ValueOf("Radio", "mode"));
        Assert.IsFalse(rig.IsVisible("Radio", "deemphasis"), "de-emphasis is hidden in AM");
        rig.Engine.ClearCalls();

        PresetResult r = rig.Apply("fm-broadcast");

        Assert.AreEqual(PresetOutcome.Applied, r.Outcome, r.Message);
        CollectionAssert.Contains(rig.Sent(), "SetValueAsync(Radio, deemphasis, \"75us\")");
        Assert.IsTrue(rig.IsVisible("Radio", "deemphasis"));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void BandPlanOnlyReplacesDefaultGeneral()
    {
        using var rig = new PresetRig(TestContext, region: "GB");
        Assert.AreEqual("\"General\"", rig.ValueOf("app.display", "bandPlan"));

        rig.Apply("fm-broadcast");
        Assert.AreEqual("\"UK\"", rig.ValueOf("app.display", "bandPlan"));
        Assert.AreEqual("UK", rig.Main.Store.Current.Display.BandPlan);

        foreach (string chosen in new[] { "None", "Germany" })
        {
            EngineResult set = EngineResult.Success;
            rig.Display.Set(new SettingId("app.display", "bandPlan"), "\"" + chosen + "\"", r => set = r);
            Assert.IsTrue(set.Ok, set.Message);
            rig.Apply("airband");
            Assert.AreEqual("\"" + chosen + "\"", rig.ValueOf("app.display", "bandPlan"), "a chosen plan is never overridden");
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NeverTouchesSourceOrFileSettings()
    {
        using var rig = new PresetRig(TestContext, region: "US");
        foreach (Preset p in rig.Presets.All)
        {
            rig.Apply(p);
        }

        string[] sets = rig.Main.CallsOf("SetValueAsync", "SetValueCoalesced", "InvokeActionAsync", "SelectSourceAsync", "StartAsync", "StopAsync");
        Assert.IsNotEmpty(sets);
        foreach (string c in sets)
        {
            Assert.StartsWith("SetValueAsync(", c, StringComparison.Ordinal, c);
            string[] parts = c["SetValueAsync(".Length..].Split(", ");
            Assert.IsFalse(parts[0].StartsWith("source.", StringComparison.Ordinal), c);
            Assert.AreEqual("Radio", parts[0], c);
            Assert.IsTrue(rig.Main.Catalog.TryGet(new SettingId(parts[0], parts[1]), out SettingDescriptor d), c);
            Assert.AreNotEqual(SettingType.File, d.Type, c);
        }
    }
}

[TestClass]
public class RegionBandPlanTests
{
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void EveryMappedNameExists()
    {
        var bands = new BandPlanCatalog(Path.Combine(TestPaths.RepoRoot, "engine", "sdrpp", "root", "res", "bandplans"),
            Path.Combine(TestPaths.RepoRoot, "bandplans"), _ => { }); // ZeeSDR's own plans (New Zealand) sit beside SDR++'s in the app
        var missing = RegionBandPlan.Map.Keys.Where(r => RegionBandPlan.Pick(r, bands.Names) is null).ToList();
        Assert.IsEmpty(missing, "no plan for: " + string.Join(", ", missing) + "; names: " + string.Join(", ", bands.Names));
        Assert.IsNull(RegionBandPlan.Pick("BR", bands.Names), "Brazil's plan is ham bands only");
        Assert.AreEqual("UK", RegionBandPlan.Pick("gb", bands.Names));
        Assert.IsNull(RegionBandPlan.Pick("US", ["General"]), "a plan that isn't installed");
        Assert.IsNull(RegionBandPlan.Pick("", bands.Names));
    }
}
