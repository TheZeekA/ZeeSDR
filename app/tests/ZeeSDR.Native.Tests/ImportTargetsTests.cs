// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Import;
using ZeeSDR.Shell.Settings;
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
    }
}
