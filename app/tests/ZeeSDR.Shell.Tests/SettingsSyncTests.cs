// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class SettingsSyncTests
{
    public TestContext TestContext { get; set; } = null!;

    private static readonly TimeSpan Wait = TimeSpan.FromSeconds(5);

    private static EngineEvent Evt(EngineEventType t, string owner, string payload = "{}") => new(t, owner, payload);

    private async Task<(FakeEngine Engine, SettingsCatalog Catalog, SettingsSync Sync)> LoadedAsync()
    {
        var engine = new FakeEngine();
        var catalog = new SettingsCatalog();
        var sync = new SettingsSync(engine, catalog);
        await Bounded.RunAsync(async () => { await sync.LoadAllAsync().ConfigureAwait(false); return 0; }, Wait, "initial load", TestContext.CancellationToken);
        engine.ClearCalls();
        return (engine, catalog, sync);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public async Task LoadAllLoadsOwnersSchemasAndTelemetry()
    {
        var engine = new FakeEngine();
        engine.SetTelemetry("Radio", "signalDbfs", "-61.5");
        var catalog = new SettingsCatalog();
        using var sync = new SettingsSync(engine, catalog);
        int resynced = 0;
        sync.Resynced += () => resynced++;
        await Bounded.RunAsync(async () => { await sync.LoadAllAsync().ConfigureAwait(false); return 0; }, Wait, "load", TestContext.CancellationToken);

        Assert.HasCount(5, catalog.Owners);
        Assert.AreEqual(1, resynced);
        Assert.AreEqual(-61.5, catalog.TelemetryOf(new SettingId("Radio", "signalDbfs")).GetDouble());
        Assert.AreEqual("WFM", catalog.ValueOf(new SettingId("Radio", "mode")).GetString());
        Assert.AreEqual(1, engine.CountCalls("GetTelemetryJsonAsync(Radio)"), "telemetry is read only for owners with readOnly settings");
        Assert.AreEqual(0, engine.CountCalls("GetTelemetryJsonAsync(core)"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public async Task SchemaChangedRefetchesOnlyThatOwner()
    {
        (FakeEngine engine, SettingsCatalog catalog, SettingsSync sync) = await LoadedAsync();
        using (sync)
        {
            engine.Emit(Evt(EngineEventType.SchemaChanged, "source.RTL-SDR"));
            Bounded.Wait(() => engine.CountCalls("GetSchemaJsonAsync") >= 1, Wait, "refetch", TestContext.CancellationToken);
            Assert.AreEqual(1, engine.CountCalls("GetSchemaJsonAsync"));
            Assert.AreEqual(1, engine.CountCalls("GetSchemaJsonAsync(source.RTL-SDR)"));
            Assert.AreEqual(0, engine.CountCalls("ListOwnersAsync"));
            Assert.Contains("Radio", catalog.Owners);
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public async Task SchemaChangedForVanishedOwnerRemovesIt()
    {
        (FakeEngine engine, SettingsCatalog catalog, SettingsSync sync) = await LoadedAsync();
        using (sync)
        {
            engine.Owners.Remove("sink.Radio.Audio");
            engine.Emit(Evt(EngineEventType.SchemaChanged, "sink.Radio.Audio"));
            Bounded.Wait(() => !catalog.Owners.Contains("sink.Radio.Audio"), Wait, "owner removed", TestContext.CancellationToken);
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public async Task OwnersAppearAndDisappearOnResync()
    {
        (FakeEngine engine, SettingsCatalog catalog, SettingsSync sync) = await LoadedAsync();
        using (sync)
        {
            // Sink switched to "None": the Audio owner is gone.
            engine.Owners.Remove("sink.Radio.Audio");
            engine.Emit(Evt(EngineEventType.ModulesChanged, "core"));
            Bounded.Wait(() => !catalog.Owners.Contains("sink.Radio.Audio"), Wait, "owner gone", TestContext.CancellationToken);

            // ...and back to "Audio".
            engine.Owners.Add("sink.Radio.Audio");
            engine.Emit(Evt(EngineEventType.ModulesChanged, "core"));
            Bounded.Wait(() => catalog.Owners.Contains("sink.Radio.Audio"), Wait, "owner back", TestContext.CancellationToken);
            Assert.IsNotEmpty(catalog.SettingsOf("sink.Radio.Audio"));
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public async Task EventsDroppedResyncsEverything()
    {
        (FakeEngine engine, SettingsCatalog catalog, SettingsSync sync) = await LoadedAsync();
        using (sync)
        {
            int resynced = 0;
            sync.Resynced += () => Interlocked.Increment(ref resynced);
            catalog.SetValue(new SettingId("Radio", "mode"), JsonDocument.Parse("\"AM\"").RootElement.Clone());
            engine.Emit(Evt(EngineEventType.EventsDropped, "core", "{\"dropped\":12}"));
            Bounded.Wait(() => Volatile.Read(ref resynced) == 1, Wait, "resynced", TestContext.CancellationToken);
            Assert.AreEqual(1, engine.CountCalls("ListOwnersAsync"));
            Assert.AreEqual(5, engine.CountCalls("GetSchemaJsonAsync"));
            Assert.AreEqual(1, engine.CountCalls("ListModulesJsonAsync"));
            Assert.AreEqual("WFM", catalog.ValueOf(new SettingId("Radio", "mode")).GetString(), "stale value replaced");
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public async Task ConcurrentResyncsCollapse()
    {
        (FakeEngine engine, _, SettingsSync sync) = await LoadedAsync();
        using (sync)
        {
            var release = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
            engine.ListOwnersGate = release.Task;
            int resynced = 0;
            sync.Resynced += () => Interlocked.Increment(ref resynced);
            for (int i = 0; i < 10; i++)
            {
                engine.Emit(Evt(EngineEventType.ModulesChanged, "core"));
            }

            Bounded.Wait(() => engine.CountCalls("ListOwnersAsync") == 1, Wait, "first resync running", TestContext.CancellationToken);
            engine.ListOwnersGate = null;
            release.SetResult();
            Bounded.Wait(() => Volatile.Read(ref resynced) >= 2, Wait, "both resyncs finished", TestContext.CancellationToken);
            Assert.AreEqual(2, engine.CountCalls("ListOwnersAsync"), "one running plus one queued");
            Assert.AreEqual(2, Volatile.Read(ref resynced));
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public async Task RadioInstancesFromModules()
    {
        (FakeEngine engine, _, SettingsSync sync) = await LoadedAsync();
        using (sync)
        {
            CollectionAssert.AreEquivalent(new List<string> { "Radio" }, sync.RadioInstances.ToArray());

            engine.RadioInstanceStates["Radio"] = false;
            engine.RadioInstanceStates["Radio 2"] = true;
            await Bounded.RunAsync(async () => { await sync.LoadAllAsync().ConfigureAwait(false); return 0; }, Wait, "reload", TestContext.CancellationToken);
            CollectionAssert.AreEquivalent(new List<string> { "Radio 2" }, sync.RadioInstances.ToArray(), "disabled instances are excluded");
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public async Task ResyncKeepsAppOwners()
    {
        (FakeEngine engine, SettingsCatalog catalog, SettingsSync sync) = await LoadedAsync();
        using (sync)
        {
            var display = SchemaParser.Parse("{\"owner\":\"app.display\",\"settings\":[{\"key\":\"palette\",\"type\":\"enum\",\"label\":\"Colours\"}]}");
            catalog.ReplaceOwner(display);
            int resynced = 0;
            sync.Resynced += () => Interlocked.Increment(ref resynced);
            engine.Emit(Evt(EngineEventType.EventsDropped, "core"));
            Bounded.Wait(() => Volatile.Read(ref resynced) == 1, Wait, "resynced", TestContext.CancellationToken);
            Assert.Contains("app.display", catalog.Owners);
            Assert.HasCount(1, catalog.SettingsOf("app.display"));
            Assert.HasCount(6, catalog.Owners);

            engine.Emit(Evt(EngineEventType.SchemaChanged, "app.display"));
            Assert.AreEqual(0, engine.CountCalls("GetSchemaJsonAsync(app.display)"), "app owners are never fetched");
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public async Task ForwardsOtherEventsToTheCatalog()
    {
        (FakeEngine engine, SettingsCatalog catalog, SettingsSync sync) = await LoadedAsync();
        using (sync)
        {
            engine.Emit(Evt(EngineEventType.SettingChanged, "Radio", "{\"key\":\"mode\",\"value\":\"AM\"}"));
            Assert.AreEqual("AM", catalog.ValueOf(new SettingId("Radio", "mode")).GetString());
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public async Task FailedListOwnersKeepsTheCatalog()
    {
        (FakeEngine engine, SettingsCatalog catalog, SettingsSync sync) = await LoadedAsync();
        using (sync)
        {
            engine.FailNext("ListOwnersAsync", EngineStatus.Unavailable, "shutting down");
            await Bounded.RunAsync(async () => { await sync.LoadAllAsync().ConfigureAwait(false); return 0; }, Wait, "reload", TestContext.CancellationToken);
            Assert.HasCount(5, catalog.Owners);
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FakeEngineRejectsBareWords()
    {
        var engine = new FakeEngine();
        EngineResult bare = Bounded.RunAsync(() => engine.SetValueAsync("core", "ui.tier", "advanced"), Wait, "set", TestContext.CancellationToken).GetAwaiter().GetResult();
        Assert.AreEqual(EngineStatus.TypeMismatch, bare.Status);
        EngineResult quoted = Bounded.RunAsync(() => engine.SetValueAsync("core", "ui.tier", "\"advanced\""), Wait, "set", TestContext.CancellationToken).GetAwaiter().GetResult();
        Assert.AreEqual(EngineStatus.Ok, quoted.Status);
        EngineResult bad = Bounded.RunAsync(() => engine.SetValueAsync("core", "ui.tier", "\"expert\""), Wait, "set", TestContext.CancellationToken).GetAwaiter().GetResult();
        Assert.AreEqual(EngineStatus.OutOfRange, bad.Status);
    }
}
