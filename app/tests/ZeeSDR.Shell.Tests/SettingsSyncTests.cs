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

    private static readonly TimeSpan Wait = Bounded.Io;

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

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public async Task LoadAllLoadsOwnersSchemasAndTelemetry()
    {
        var engine = new FakeEngine();
        engine.SetTelemetry("Radio", "signalDbfs", "-61.5");
        var catalog = new SettingsCatalog();
        using var sync = new SettingsSync(engine, catalog);
        int resynced = 0;
        sync.Resynced += () => resynced++;
        await Bounded.RunAsync(async () => { await sync.LoadAllAsync().ConfigureAwait(false); return 0; }, Wait, "load", TestContext.CancellationToken);

        Assert.HasCount(12, catalog.Owners);
        Assert.AreEqual(1, resynced);
        Assert.AreEqual(-61.5, catalog.TelemetryOf(new SettingId("Radio", "signalDbfs")).GetDouble());
        Assert.AreEqual("WFM", catalog.ValueOf(new SettingId("Radio", "mode")).GetString());
        Assert.AreEqual(1, engine.CountCalls("GetTelemetryJsonAsync(Radio)"), "telemetry is read only for owners with readOnly settings");
        Assert.AreEqual(0, engine.CountCalls("GetTelemetryJsonAsync(core)"));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public async Task SchemaChangedRefetchesOnlyThatOwner()
    {
        (FakeEngine engine, _, SettingsSync sync) = await LoadedAsync();
        using (sync)
        {
            engine.Emit(Evt(EngineEventType.SchemaChanged, "source.RTL-SDR"));
            Bounded.Wait(() => engine.CountCalls("GetSchemaJsonAsync") >= 1, Wait, "refetch", TestContext.CancellationToken);
            Assert.AreEqual(1, engine.CountCalls("GetSchemaJsonAsync"));
            Assert.AreEqual(1, engine.CountCalls("GetSchemaJsonAsync(source.RTL-SDR)"));
            Assert.AreEqual(0, engine.CountCalls("ListOwnersAsync"));
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public async Task SchemaChangedForVanishedOwnerRemovesIt()
    {
        (FakeEngine engine, SettingsCatalog catalog, SettingsSync sync) = await LoadedAsync();
        using (sync)
        {
            int removed = 0;
            catalog.Changed += c => { if (c.Kind == SettingsChangeKind.OwnerRemoved) { Interlocked.Increment(ref removed); } };
            engine.Owners.Remove("sink.Radio.Audio");
            engine.Emit(Evt(EngineEventType.SchemaChanged, "sink.Radio.Audio"));
            Bounded.Wait(() => Volatile.Read(ref removed) == 1, Wait, "owner removed", TestContext.CancellationToken);
            Assert.DoesNotContain("sink.Radio.Audio", catalog.Owners);
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public async Task OwnersAppearAndDisappearOnResync()
    {
        (FakeEngine engine, SettingsCatalog catalog, SettingsSync sync) = await LoadedAsync();
        using (sync)
        {
            int resynced = 0;
            sync.Resynced += () => Interlocked.Increment(ref resynced);

            // Sink switched to "None": the Audio owner is gone.
            engine.Owners.Remove("sink.Radio.Audio");
            engine.Emit(Evt(EngineEventType.ModulesChanged, "core"));
            Bounded.Wait(() => Volatile.Read(ref resynced) == 1, Wait, "owner gone", TestContext.CancellationToken);
            Assert.DoesNotContain("sink.Radio.Audio", catalog.Owners);

            // ...and back to "Audio".
            engine.Owners.Add("sink.Radio.Audio");
            engine.Emit(Evt(EngineEventType.ModulesChanged, "core"));
            Bounded.Wait(() => Volatile.Read(ref resynced) == 2, Wait, "owner back", TestContext.CancellationToken);
            Assert.Contains("sink.Radio.Audio", catalog.Owners);
            Assert.IsNotEmpty(catalog.SettingsOf("sink.Radio.Audio"));
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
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
            Assert.AreEqual(12, engine.CountCalls("GetSchemaJsonAsync"));
            Assert.AreEqual(1, engine.CountCalls("ListModulesJsonAsync"));
            Assert.AreEqual("WFM", catalog.ValueOf(new SettingId("Radio", "mode")).GetString(), "stale value replaced");
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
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

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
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

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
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
            Assert.HasCount(13, catalog.Owners);

            engine.Emit(Evt(EngineEventType.SchemaChanged, "app.display"));
            Assert.AreEqual(0, engine.CountCalls("GetSchemaJsonAsync(app.display)"), "app owners are never fetched");
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public async Task ForwardsOtherEventsToTheCatalog()
    {
        (FakeEngine engine, SettingsCatalog catalog, SettingsSync sync) = await LoadedAsync();
        using (sync)
        {
            engine.Emit(Evt(EngineEventType.SettingChanged, "Radio", "{\"key\":\"mode\",\"value\":\"AM\"}"));
            Assert.AreEqual("AM", catalog.ValueOf(new SettingId("Radio", "mode")).GetString());
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public async Task FailedListOwnersKeepsTheCatalog()
    {
        (FakeEngine engine, SettingsCatalog catalog, SettingsSync sync) = await LoadedAsync();
        using (sync)
        {
            engine.FailNext("ListOwnersAsync", EngineStatus.Unavailable, "shutting down");
            await Bounded.RunAsync(async () => { await sync.LoadAllAsync().ConfigureAwait(false); return 0; }, Wait, "reload", TestContext.CancellationToken);
            Assert.HasCount(12, catalog.Owners);
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public async Task SchemaChangedIsDeduplicatedPerBatch()
    {
        (FakeEngine engine, _, SettingsSync sync) = await LoadedAsync();
        using (sync)
        {
            engine.Emit(
            [
                Evt(EngineEventType.SchemaChanged, "source.RTL-SDR"),
                Evt(EngineEventType.SchemaChanged, "Radio"),
                Evt(EngineEventType.SchemaChanged, "source.RTL-SDR"),
                Evt(EngineEventType.SchemaChanged, "source.RTL-SDR"),
            ]);
            Bounded.Wait(() => engine.CountCalls("GetSchemaJsonAsync") >= 2, Wait, "refetches", TestContext.CancellationToken);
            Assert.AreEqual(2, engine.CountCalls("GetSchemaJsonAsync"));
            Assert.AreEqual(1, engine.CountCalls("GetSchemaJsonAsync(source.RTL-SDR)"));
            Assert.AreEqual(1, engine.CountCalls("GetSchemaJsonAsync(Radio)"));
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public async Task UnchangedResyncDoesNotRebuildOrBlink()
    {
        var engine = new FakeEngine();
        engine.SetTelemetry("Radio", "signalDbfs", "-61.5");
        var catalog = new SettingsCatalog();
        using var sync = new SettingsSync(engine, catalog);
        await Bounded.RunAsync(async () => { await sync.LoadAllAsync().ConfigureAwait(false); return 0; }, Wait, "load", TestContext.CancellationToken);
        var changes = new List<SettingsCatalogChange>();
        catalog.Changed += c => { lock (changes) { changes.Add(c); } };
        int resynced = 0;
        sync.Resynced += () => Interlocked.Increment(ref resynced);

        engine.Emit(Evt(EngineEventType.EventsDropped, "core"));
        Bounded.Wait(() => Volatile.Read(ref resynced) == 1, Wait, "resynced", TestContext.CancellationToken);
        lock (changes)
        {
            Assert.IsEmpty(changes, string.Join(", ", changes.Select(c => c.Kind + ":" + c.Owner)));
        }

        Assert.AreEqual(-61.5, catalog.TelemetryOf(new SettingId("Radio", "signalDbfs")).GetDouble());
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public async Task ChangedSchemaRebuildsButKeepsReadouts()
    {
        var engine = new FakeEngine();
        engine.SetTelemetry("Radio", "signalDbfs", "-61.5");
        var catalog = new SettingsCatalog();
        using var sync = new SettingsSync(engine, catalog);
        await Bounded.RunAsync(async () => { await sync.LoadAllAsync().ConfigureAwait(false); return 0; }, Wait, "load", TestContext.CancellationToken);
        var kinds = new List<SettingsChangeKind>();
        catalog.Changed += c => { lock (kinds) { kinds.Add(c.Kind); } };
        int resynced = 0;
        sync.Resynced += () => Interlocked.Increment(ref resynced);

        // A different mode label: the owner really changed.
        string schema = SchemaParserTests.LoadFixture().Schemas["Radio"].Replace("\"label\": \"Mode\"", "\"label\": \"Radio mode\"", StringComparison.Ordinal);
        Assert.AreNotEqual(SchemaParserTests.LoadFixture().Schemas["Radio"], schema, "the fixture still has that label");
        engine.SetSchema("Radio", schema);
        engine.Emit(Evt(EngineEventType.ModulesChanged, "core"));
        Bounded.Wait(() => Volatile.Read(ref resynced) == 1, Wait, "resynced", TestContext.CancellationToken);
        lock (kinds)
        {
            Assert.Contains(SettingsChangeKind.OwnerReplaced, kinds);
            Assert.DoesNotContain(SettingsChangeKind.Telemetry, kinds, "unchanged readouts are not re-announced");
        }

        Assert.AreEqual("Radio mode", catalog.SettingsOf("Radio").Single(d => d.Id.Key == "mode").Label);
        Assert.AreEqual(-61.5, catalog.TelemetryOf(new SettingId("Radio", "signalDbfs")).GetDouble());
    }

    /// <summary>
    /// Regression (the self-test's flaky preset-apply): a schema read that was answered before a setting changed reaches
    /// the shell after that change's own event (the reply goes through the worker and thread-pool hops, the event
    /// through the pump). It must not put the old value back; the catalog would show it until the next resync.
    /// </summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public async Task LateSchemaReplyDoesNotUndoANewerChange()
    {
        (FakeEngine engine, SettingsCatalog catalog, SettingsSync sync) = await LoadedAsync();
        using (sync)
        {
            var mode = new SettingId("Radio", "mode");
            Assert.AreEqual("WFM", catalog.ValueOf(mode).GetString());

            var gate = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
            engine.SchemaReplyGate = gate.Task;
            engine.Emit(Evt(EngineEventType.SchemaChanged, "Radio")); // a refetch starts: its snapshot says WFM
            Bounded.Wait(() => engine.CountCalls("GetSchemaJsonAsync(Radio)") >= 1, Wait, "the refetch started", TestContext.CancellationToken);

            EngineResult r = await Bounded.RunAsync(() => engine.SetValueAsync("Radio", "mode", "\"AM\""), Wait, "set", TestContext.CancellationToken);
            Assert.IsTrue(r.Ok, r.Message);
            Bounded.Wait(() => catalog.ValueOf(mode).GetString() == "AM", Wait, "the echo reached the catalog", TestContext.CancellationToken);

            engine.SchemaReplyGate = null; // a later read answers at once
            gate.SetResult(); // the late reply arrives

            await Task.Delay(500, TestContext.CancellationToken); // let the replies be applied
            Assert.AreEqual("AM", catalog.ValueOf(mode).GetString(), "the stale reply put WFM back");
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public async Task ThrowingSubscriberDoesNotAbortResync()
    {
        var engine = new FakeEngine();
        var catalog = new SettingsCatalog();
        var logs = new List<string>();
        catalog.Log = logs.Add;
        catalog.Changed += _ => throw new InvalidOperationException("boom");
        using var sync = new SettingsSync(engine, catalog);
        await Bounded.RunAsync(async () => { await sync.LoadAllAsync().ConfigureAwait(false); return 0; }, Wait, "load", TestContext.CancellationToken);
        Assert.HasCount(12, catalog.Owners);
        Assert.IsNotEmpty(logs);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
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
