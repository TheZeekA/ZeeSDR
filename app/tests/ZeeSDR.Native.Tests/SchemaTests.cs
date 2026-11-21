// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Native.Tests;

/// <summary>The shell's schema parser and settings sync against the real engine (<see cref="EngineFixture"/>).</summary>
[TestClass]
public class SchemaTests
{
    private static readonly TimeSpan Wait = TimeSpan.FromSeconds(10);

    public TestContext TestContext { get; set; } = null!;

    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task RealEngineParsesWithoutProblems()
    {
        CancellationToken ct = TestContext.CancellationToken;
        var host = EngineFixture.Host;
        EngineResult<IReadOnlyList<string>> owners = await Bounded.RunAsync(host.ListOwnersAsync, Wait, "owners", ct);
        Assert.IsTrue(owners.Ok, owners.Message);
        Assert.IsNotEmpty(owners.Value!);
        foreach (string owner in owners.Value!)
        {
            EngineResult<string> schema = await Bounded.RunAsync(() => host.GetSchemaJsonAsync(owner), Wait, "schema " + owner, ct);
            Assert.IsTrue(schema.Ok, $"{owner}: {schema.Message}");
            ParsedSchema parsed = SchemaParser.Parse(schema.Value!);
            Assert.AreEqual(owner, parsed.Owner);
            Assert.IsEmpty(parsed.Problems, $"{owner}: {string.Join("; ", parsed.Problems)}");
            Assert.IsNotEmpty(parsed.Settings, owner);
        }

        // The sync is used here only for its load: it is unsubscribed at once, because the engine is running and its
        // events arrive on the engine's thread, while the catalog is UI-thread-only.
        var catalog = new SettingsCatalog();
        var sync = new SettingsSync(host, catalog);
        sync.Dispose();
        await Bounded.RunAsync(async () =>
        {
            await sync.LoadAllAsync().ConfigureAwait(false);
            return 0;
        }, Wait, "load all", ct);
        CollectionAssert.AreEquivalent(new List<string> { "Radio" }, sync.RadioInstances.ToList());
        Assert.HasCount(owners.Value!.Count, catalog.Owners);
        Assert.IsTrue(catalog.TryGet(new SettingId("Radio", "mode"), out SettingDescriptor mode));
        Assert.AreEqual(SettingType.Enum, mode.Type);
    }

    /// <summary>
    /// Every folder setting of the real engine (the Recorder's folder, ABI 3) gets the folder control, full help, and a
    /// default the shell's own folder rules accept (they mirror the engine's).
    /// </summary>
    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public async Task RealFolderSettingsHaveControlAndFullHelp()
    {
        CancellationToken ct = TestContext.CancellationToken;
        var host = EngineFixture.Host;
        EngineResult<IReadOnlyList<string>> owners = await Bounded.RunAsync(host.ListOwnersAsync, Wait, "owners", ct);
        Assert.IsTrue(owners.Ok, owners.Message);
        var folders = new List<SettingDescriptor>();
        foreach (string owner in owners.Value!)
        {
            EngineResult<string> schema = await Bounded.RunAsync(() => host.GetSchemaJsonAsync(owner), Wait, "schema " + owner, ct);
            Assert.IsTrue(schema.Ok, $"{owner}: {schema.Message}");
            folders.AddRange(SchemaParser.Parse(schema.Value!).Settings.Where(d => d.Type == SettingType.Folder));
        }

        if (folders.Count == 0)
        {
            Assert.Inconclusive("this engine build has no folder setting (no Recorder module yet)");
        }

        foreach (SettingDescriptor d in folders)
        {
            Assert.AreEqual(ControlKind.Folder, ControlKindMapper.Map(d), d.Id.ToString());
            Assert.AreEqual(Tier.Advanced, d.Tier, d.Id.ToString());
            SettingHelp h = ZeeSDR.Shell.Help.HelpResolver.Resolve(d, ZeeSDR.Shell.Help.HelpPack.Embedded);
            Assert.IsFalse(string.IsNullOrWhiteSpace(h.Short) || string.IsNullOrWhiteSpace(h.Detail) || string.IsNullOrWhiteSpace(h.Effect)
                || string.IsNullOrWhiteSpace(h.WhenToChange), $"{d.Id} lacks full help");
            string def = d.Default.ValueKind == System.Text.Json.JsonValueKind.String ? d.Default.GetString()! : "<not a string>";
            Assert.IsNull(FolderPath.Problem(def), $"{d.Id} default '{def}'");
        }
    }
}
