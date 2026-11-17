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
}
