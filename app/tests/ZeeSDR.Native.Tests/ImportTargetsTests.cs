// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Native.Engine;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Import;
using ZeeSDR.Shell.Palette;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Waterfall;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Native.Tests;

/// <summary>The SDR++ import's targets against the real engine (<see cref="EngineFixture"/>).</summary>
[TestClass]
public class ImportTargetsTests
{
    private static readonly TimeSpan Wait = TimeSpan.FromSeconds(10);

    public TestContext TestContext { get; set; } = null!;

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task MapTargetsExistInRealSchema()
    {
        CancellationToken ct = TestContext.CancellationToken;
        var schemas = new Dictionary<string, ParsedSchema>(StringComparer.Ordinal);
        foreach (string owner in SdrppMaps.Targets.Select(t => t.Id.Owner).Distinct())
        {
            if (EngineFixture.SinkSchemasAfterInit.TryGetValue(owner, out string? sink))
            {
                schemas[owner] = SchemaParser.Parse(sink); // the sink went away when the tests set it to "None"
                continue;
            }

            EngineResult<string> json = await Bounded.RunAsync(() => EngineFixture.Host.GetSchemaJsonAsync(owner), Wait, "schema " + owner, ct);
            Assert.IsTrue(json.Ok, $"{owner}: {json.Status} {json.Message}");
            schemas[owner] = SchemaParser.Parse(json.Value!);
        }

        foreach ((SettingId id, SettingType type) in SdrppMaps.Targets)
        {
            SettingDescriptor? d = schemas[id.Owner].Settings.SingleOrDefault(s => s.Id == id);
            Assert.IsNotNull(d, $"{id} is not in the engine's schema");
            Assert.AreEqual(type, d.Type, id.ToString());
            Assert.AreNotEqual(SettingType.File, d.Type, id.ToString());
        }

        // The value tables match the engine's options.
        SettingDescriptor mode = schemas[SdrppMaps.RadioOwner].Settings.Single(s => s.Id.Key == "mode");
        CollectionAssert.IsSubsetOf(SdrppMaps.Demods.ToList(), mode.Options.Select(o => o.Value).ToList());
        SettingDescriptor window = schemas[SdrppMaps.CoreOwner].Settings.Single(s => s.Id.Key == "fft.window");
        CollectionAssert.AreEquivalent(SdrppMaps.FftWindows.ToList(), window.Options.Select(o => o.Value).ToList());
        SettingDescriptor ds = schemas[SdrppMaps.RtlOwner].Settings.Single(s => s.Id.Key == "directSampling");
        CollectionAssert.AreEquivalent(SdrppMaps.DirectSampling.ToList(), ds.Options.Select(o => o.Value).ToList());
        SettingDescriptor deemp = schemas[SdrppMaps.RadioOwner].Settings.Single(s => s.Id.Key == "deemphasis");
        CollectionAssert.IsSubsetOf(SdrppMaps.Deemphasis.Values.ToList(), deemp.Options.Select(o => o.Value).ToList());
        SettingDescriptor preset = schemas[SdrppMaps.RadioOwner].Settings.Single(s => s.Id.Key == "ifNoiseReductionPreset");
        CollectionAssert.IsSubsetOf(SdrppMaps.IfNoiseReductionPresets.Values.ToList(), preset.Options.Select(o => o.Value).ToList());
        SettingDescriptor gainMode = schemas[SdrppMaps.RtlOwner].Settings.Single(s => s.Id.Key == "gainMode");
        CollectionAssert.AreEquivalent(new List<string> { "auto", "manual" }, gainMode.Options.Select(o => o.Value).ToList());
        SettingDescriptor tuning = schemas[SdrppMaps.CoreOwner].Settings.Single(s => s.Id.Key == "tuning.mode");
        CollectionAssert.IsSubsetOf(new List<string> { "center", "normal" }, tuning.Options.Select(o => o.Value).ToList());
    }

    /// <summary>
    /// The applier's per-demodulator step on the real engine: switch <c>Radio/mode</c>, set that mode's values, then the
    /// selected mode last. Switching back to a mode shows the values imported for it. The original values are restored.
    /// </summary>
    [TestMethod, Timeout(60000, CooperativeCancellation = true)]
    public async Task ModeScopedRadioSettingsApplyOnTheRealEngine()
    {
        CancellationToken ct = TestContext.CancellationToken;
        EngineHost host = EngineFixture.Host;
        string originalMode = await GetAsync("mode", ct);
        await SetAsync("mode", "\"NFM\"", ct);
        string nfmBandwidth = await GetAsync("bandwidth", ct);
        string nfmSquelch = await GetAsync("squelchLevel", ct);
        await SetAsync("mode", "\"WFM\"", ct);
        string wfmBandwidth = await GetAsync("bandwidth", ct);

        string root = TestPaths.NewTempDir("import-native");
        var paths = new AppPaths(root);
        var store = new AppSettingsStore(paths, new ImmediateDispatcher(), TimeProvider.System, _ => { });
        var applier = new ImportApplier(host, store, new BookmarkStore(paths, _ => { }),
            new BandPlanCatalog(Path.Combine(root, "shipped"), paths.BandPlansDir, _ => { }), new DeferredWaterfall(), paths);
        var plan = new ImportPlan
        {
            IsSdrppFolder = true,
            RadioMode = "WFM",
            Ops =
            [
                new(new SettingId("Radio", "bandwidth"), "12000", "test NFM bandwidth", ImportCategory.Radio, "NFM"),
                new(new SettingId("Radio", "squelchLevel"), "-55", "test NFM squelch", ImportCategory.Radio, "NFM"),
                new(new SettingId("Radio", "bandwidth"), "150000", "test WFM bandwidth", ImportCategory.Radio, "WFM"),
            ],
        };
        try
        {
            ImportReport r = await Bounded.RunAsync(() => applier.ApplyAsync(plan, new ImportSelection(true, false, false, false, false, false), null),
                Wait, "apply", ct);

            Assert.AreEqual(0, r.Skipped, string.Join("\n", r.Lines));
            Assert.AreEqual(4, r.Applied, string.Join("\n", r.Lines));
            Assert.AreEqual("\"WFM\"", await GetAsync("mode", ct), "the selected mode is applied last");
            Assert.AreEqual(150000d, Number(await GetAsync("bandwidth", ct)));
            await SetAsync("mode", "\"NFM\"", ct);
            Assert.AreEqual(12000d, Number(await GetAsync("bandwidth", ct)), "NFM kept the value imported for it");
            Assert.AreEqual(-55d, Number(await GetAsync("squelchLevel", ct)));
        }
        finally
        {
            await SetAsync("mode", "\"NFM\"", ct);
            await SetAsync("bandwidth", nfmBandwidth, ct);
            await SetAsync("squelchLevel", nfmSquelch, ct);
            await SetAsync("mode", "\"WFM\"", ct);
            await SetAsync("bandwidth", wfmBandwidth, ct);
            await SetAsync("mode", originalMode, ct);
            store.Dispose();
        }
    }

    private static double Number(string json) => double.Parse(json, System.Globalization.CultureInfo.InvariantCulture);

    private static async Task<string> GetAsync(string key, CancellationToken ct)
    {
        EngineResult<string> v = await Bounded.RunAsync(() => EngineFixture.Host.GetValueJsonAsync("Radio", key), Wait, "get " + key, ct);
        Assert.IsTrue(v.Ok, $"get {key}: {v.Status} {v.Message}");
        return v.Value!;
    }

    private static async Task SetAsync(string key, string json, CancellationToken ct)
    {
        EngineResult r = await Bounded.RunAsync(() => EngineFixture.Host.SetValueAsync("Radio", key, json), Wait, "set " + key, ct);
        Assert.IsTrue(r.Ok, $"set {key} = {json}: {r.Status} {r.Message}");
    }
}
