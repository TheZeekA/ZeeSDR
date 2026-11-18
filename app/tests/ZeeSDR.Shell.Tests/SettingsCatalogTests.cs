// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class SettingsCatalogTests
{
    private static SettingsCatalog Loaded(out List<SettingsCatalogChange> changes)
    {
        var cat = new SettingsCatalog();
        foreach (KeyValuePair<string, string> kv in SchemaParserTests.LoadFixture().Schemas)
        {
            cat.ReplaceOwner(SchemaParser.Parse(kv.Value));
        }

        var list = new List<SettingsCatalogChange>();
        cat.Changed += list.Add;
        changes = list;
        return cat;
    }

    private static JsonElement J(string json) => JsonDocument.Parse(json).RootElement.Clone();

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AppliesSettingChanged()
    {
        SettingsCatalog cat = Loaded(out List<SettingsCatalogChange> changes);
        var id = new SettingId("source.RTL-SDR", "gain");
        Assert.IsTrue(cat.Apply(new EngineEvent(EngineEventType.SettingChanged, "source.RTL-SDR", "{\"key\":\"gain\",\"value\":42.5}")));
        Assert.AreEqual(42.5, cat.ValueOf(id).GetDouble());
        Assert.HasCount(1, changes);
        Assert.AreEqual(SettingsChangeKind.Values, changes[0].Kind);
        Assert.AreEqual("source.RTL-SDR", changes[0].Owner);
        CollectionAssert.AreEqual(new List<string> { "gain" }, changes[0].Keys.ToArray());

        // Malformed payloads and unknown keys change nothing.
        Assert.IsFalse(cat.Apply(new EngineEvent(EngineEventType.SettingChanged, "source.RTL-SDR", "{\"key\":\"nope\",\"value\":1}")));
        Assert.IsFalse(cat.Apply(new EngineEvent(EngineEventType.SettingChanged, "source.RTL-SDR", "{\"value\":1}")));
        Assert.IsFalse(cat.Apply(new EngineEvent(EngineEventType.SettingChanged, "source.RTL-SDR", "not json")));
        Assert.AreEqual(42.5, cat.ValueOf(id).GetDouble());
        Assert.HasCount(1, changes);
        Assert.AreEqual(JsonValueKind.Undefined, cat.ValueOf(new SettingId("nope", "x")).ValueKind);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void AppliesVisibilityFlipsOnlyNamedKeys()
    {
        SettingsCatalog cat = Loaded(out List<SettingsCatalogChange> changes);
        var gain = new SettingId("source.RTL-SDR", "gain");
        var agc = new SettingId("source.RTL-SDR", "gainMode");
        Assert.IsTrue(cat.TryGet(agc, out SettingDescriptor before));
        Assert.IsTrue(cat.TryGet(gain, out SettingDescriptor g));
        Assert.IsFalse(g.Visible);

        Assert.IsTrue(cat.Apply(new EngineEvent(EngineEventType.VisibilityChanged, "source.RTL-SDR", "{\"visible\":{\"gain\":true,\"ghost\":true}}")));
        Assert.IsTrue(cat.TryGet(gain, out g));
        Assert.IsTrue(g.Visible);
        Assert.IsTrue(cat.TryGet(agc, out SettingDescriptor after));
        Assert.AreEqual(before.Visible, after.Visible);
        Assert.HasCount(1, changes);
        Assert.AreEqual(SettingsChangeKind.Visibility, changes[0].Kind);
        CollectionAssert.AreEqual(new List<string> { "gain" }, changes[0].Keys.ToArray());

        Assert.IsFalse(cat.Apply(new EngineEvent(EngineEventType.VisibilityChanged, "source.RTL-SDR", "{\"visible\":5}")));
        Assert.IsFalse(cat.Apply(new EngineEvent(EngineEventType.VisibilityChanged, "source.RTL-SDR", "{\"visible\":{\"gain\":\"yes\"}}")));
        Assert.HasCount(1, changes);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void TelemetryNullMeansUnavailable()
    {
        SettingsCatalog cat = Loaded(out List<SettingsCatalogChange> changes);
        var id = new SettingId("Radio", "signalDbfs");
        Assert.AreEqual(JsonValueKind.Null, cat.TelemetryOf(id).ValueKind);
        Assert.IsTrue(cat.Apply(new EngineEvent(EngineEventType.Telemetry, "Radio", "{\"owner\":\"Radio\",\"key\":\"signalDbfs\",\"value\":-42.5}")));
        Assert.AreEqual(-42.5, cat.TelemetryOf(id).GetDouble());
        Assert.IsTrue(cat.Apply(new EngineEvent(EngineEventType.Telemetry, "Radio", "{\"owner\":\"Radio\",\"key\":\"signalDbfs\",\"value\":null}")));
        Assert.AreEqual(JsonValueKind.Null, cat.TelemetryOf(id).ValueKind);
        Assert.HasCount(2, changes);
        Assert.AreEqual(SettingsChangeKind.Telemetry, changes[1].Kind);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void UnknownOwnerIsIgnored()
    {
        SettingsCatalog cat = Loaded(out List<SettingsCatalogChange> changes);
        Assert.IsFalse(cat.Apply(new EngineEvent(EngineEventType.SettingChanged, "ghost", "{\"key\":\"a\",\"value\":1}")));
        Assert.IsFalse(cat.Apply(new EngineEvent(EngineEventType.VisibilityChanged, "ghost", "{\"visible\":{\"a\":true}}")));
        Assert.IsFalse(cat.Apply(new EngineEvent(EngineEventType.Telemetry, "ghost", "{\"key\":\"a\",\"value\":1}")));
        Assert.IsFalse(cat.Apply(new EngineEvent(EngineEventType.VfoChanged, "Radio", "{}")));
        Assert.IsEmpty(changes);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void OwnersAppearAndDisappear()
    {
        SettingsCatalog cat = Loaded(out List<SettingsCatalogChange> changes);
        Assert.Contains("sink.Radio.Audio", cat.Owners);
        cat.RemoveOwner("sink.Radio.Audio");
        Assert.DoesNotContain("sink.Radio.Audio", cat.Owners);
        Assert.IsEmpty(cat.SettingsOf("sink.Radio.Audio"));
        Assert.IsFalse(cat.TryGet(new SettingId("sink.Radio.Audio", "device"), out _));
        Assert.AreEqual(SettingsChangeKind.OwnerRemoved, changes[^1].Kind);
        Assert.IsFalse(cat.Apply(new EngineEvent(EngineEventType.SettingChanged, "sink.Radio.Audio", "{\"key\":\"device\",\"value\":\"none\"}")));

        int n = changes.Count;
        cat.RemoveOwner("sink.Radio.Audio");
        Assert.HasCount(n, changes, "removing an absent owner is silent");

        cat.ReplaceOwner("app.display", [], new Dictionary<string, JsonElement>());
        Assert.Contains("app.display", cat.Owners);
        Assert.AreEqual(SettingsChangeKind.OwnerReplaced, changes[^1].Kind);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ThrowingSubscriberIsIsolatedAndLogged()
    {
        SettingsCatalog cat = Loaded(out List<SettingsCatalogChange> changes);
        var logs = new List<string>();
        cat.Log = logs.Add;
        cat.Changed += _ => throw new InvalidOperationException("boom");
        var late = new List<SettingsCatalogChange>();
        cat.Changed += late.Add;

        Assert.IsTrue(cat.Apply(new EngineEvent(EngineEventType.SettingChanged, "Radio", "{\"key\":\"mode\",\"value\":\"AM\"}")));
        Assert.AreEqual("AM", cat.ValueOf(new SettingId("Radio", "mode")).GetString());
        Assert.HasCount(1, late, "subscribers after the throwing one still run");
        Assert.HasCount(1, changes);
        Assert.IsNotEmpty(logs);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void IdenticalReplaceIsSilentAndKeepsReadouts()
    {
        SettingsCatalog cat = Loaded(out List<SettingsCatalogChange> changes);
        var sig = new SettingId("Radio", "signalDbfs");
        cat.SetTelemetry(sig, J("-50"));
        changes.Clear();

        cat.ReplaceOwner(SchemaParser.Parse(SchemaParserTests.LoadFixture().Schemas["Radio"]));
        Assert.IsEmpty(changes);

        string edited = SchemaParserTests.LoadFixture().Schemas["Radio"].Replace("\"label\": \"Mode\"", "\"label\": \"Other\"", StringComparison.Ordinal);
        cat.ReplaceOwner(SchemaParser.Parse(edited));
        Assert.HasCount(1, changes);
        Assert.AreEqual(SettingsChangeKind.OwnerReplaced, changes[0].Kind);
        Assert.AreEqual(-50, cat.TelemetryOf(sig).GetDouble(), "readouts carry over a rebuild");

        // A changed value alone also counts as a change.
        changes.Clear();
        cat.SetValue(new SettingId("Radio", "mode"), J("\"AM\""));
        changes.Clear();
        cat.ReplaceOwner(SchemaParser.Parse(edited));
        Assert.HasCount(1, changes);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ReplaceOwnerResetsValues()
    {
        SettingsCatalog cat = Loaded(out _);
        var id = new SettingId("Radio", "mode");
        cat.SetValue(id, J("\"AM\""));
        Assert.AreEqual("AM", cat.ValueOf(id).GetString());
        cat.ReplaceOwner(SchemaParser.Parse(SchemaParserTests.LoadFixture().Schemas["Radio"]));
        Assert.AreEqual("WFM", cat.ValueOf(id).GetString());
    }
}
