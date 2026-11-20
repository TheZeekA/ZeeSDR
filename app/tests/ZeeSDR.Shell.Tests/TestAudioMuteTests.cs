// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using System.Text.Json.Nodes;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

/// <summary>
/// <c>--mute</c> (tests only): no test may make sound on the owner's speakers. The engine config is muted before
/// zse_init, so the Audio sink never opens, and the original streams come back after shutdown, so it never persists.
/// </summary>
[TestClass]
public class TestAudioMuteTests
{
    private static JsonNode Streams(string dir) =>
        JsonNode.Parse(File.ReadAllText(Path.Combine(dir, TestAudioMute.ConfigFileName)))!["streams"]!;

    [TestMethod]
    public void NoConfigStartsWithRadioSilent()
    {
        string dir = TestPaths.NewTempDir("mute");
        TestAudioMute.Prepare(dir);

        JsonNode radio = Streams(dir)["Radio"]!;
        Assert.AreEqual("None", radio["sink"]!.GetValue<string>());
        Assert.IsTrue(radio["muted"]!.GetValue<bool>());
    }

    [TestMethod]
    public void EveryExistingStreamMutedOtherKeysKept()
    {
        string dir = TestPaths.NewTempDir("mute");
        File.WriteAllText(Path.Combine(dir, TestAudioMute.ConfigFileName),
            """{"frequency": 100000000, "streams": {"Radio": {"sink": "Audio", "muted": false, "volume": 0.5}, "Radio 2": {"sink": "Audio"}}}""");

        TestAudioMute.Prepare(dir);

        JsonNode root = JsonNode.Parse(File.ReadAllText(Path.Combine(dir, TestAudioMute.ConfigFileName)))!;
        Assert.AreEqual(100000000, root["frequency"]!.GetValue<long>());
        foreach (string name in new[] { "Radio", "Radio 2" })
        {
            Assert.AreEqual("None", root["streams"]![name]!["sink"]!.GetValue<string>(), name);
            Assert.IsTrue(root["streams"]![name]!["muted"]!.GetValue<bool>(), name);
        }

        Assert.AreEqual(0.5, root["streams"]!["Radio"]!["volume"]!.GetValue<double>(), "the volume is left alone");
    }

    [TestMethod]
    public void RestorePutsTheOriginalStreamsBackAndKeepsTheRest()
    {
        string dir = TestPaths.NewTempDir("mute");
        string path = Path.Combine(dir, TestAudioMute.ConfigFileName);
        File.WriteAllText(path, """{"frequency": 1, "streams": {"Radio": {"sink": "Audio", "muted": false, "volume": 1.0}}}""");

        TestAudioMute m = TestAudioMute.Prepare(dir);
        // The engine runs and saves: a new frequency, and the muted stream plus one made during the run.
        File.WriteAllText(path, """{"frequency": 2, "streams": {"Radio": {"sink": "None", "muted": true, "volume": 1.0}, "Radio 2": {"sink": "None"}}}""");
        m.Restore();

        JsonNode root = JsonNode.Parse(File.ReadAllText(path))!;
        Assert.AreEqual(2, root["frequency"]!.GetValue<long>(), "settings changed during the run stay");
        Assert.IsTrue(JsonNode.DeepEquals(JsonNode.Parse("""{"Radio": {"sink": "Audio", "muted": false, "volume": 1.0}}"""), root["streams"]),
            root["streams"]!.ToJsonString());
    }

    [TestMethod]
    public void RestoreDropsStreamsWhenThereWereNone()
    {
        string dir = TestPaths.NewTempDir("mute");
        TestAudioMute m = TestAudioMute.Prepare(dir);
        m.Restore();

        JsonNode root = JsonNode.Parse(File.ReadAllText(Path.Combine(dir, TestAudioMute.ConfigFileName)))!;
        Assert.IsNull(root["streams"], "the engine's defaults come back next time");
    }

    [TestMethod]
    public void CorruptConfigReplacedByAMutedOne()
    {
        string dir = TestPaths.NewTempDir("mute");
        File.WriteAllText(Path.Combine(dir, TestAudioMute.ConfigFileName), "[1, 2");

        TestAudioMute.Prepare(dir);

        Assert.AreEqual("None", Streams(dir)["Radio"]!["sink"]!.GetValue<string>());
    }

    [TestMethod]
    public void MissingFolderIsMade()
    {
        string dir = Path.Combine(TestPaths.NewTempDir("mute"), "engine");
        TestAudioMute m = TestAudioMute.Prepare(dir);
        m.Restore();
        m.Restore(); // twice is harmless

        Assert.IsTrue(File.Exists(Path.Combine(dir, TestAudioMute.ConfigFileName)));
    }

    [TestMethod]
    public void EventCorrectionOnlyForCoreSettingChanged()
    {
        const string payload = """{"key": "stream.Radio 2.sink", "value": "Audio"}""";
        Assert.AreEqual(("stream.Radio 2.sink", "\"None\""), TestAudioMute.Correction(new EngineEvent(EngineEventType.SettingChanged, "core", payload)));
        Assert.IsNull(TestAudioMute.Correction(new EngineEvent(EngineEventType.SettingChanged, "Radio", payload)));
        Assert.IsNull(TestAudioMute.Correction(new EngineEvent(EngineEventType.Telemetry, "core", payload)));
        Assert.IsNull(TestAudioMute.Correction(new EngineEvent(EngineEventType.SettingChanged, "core", "{")));
        Assert.IsNull(TestAudioMute.Correction(new EngineEvent(EngineEventType.SettingChanged, "core", "[]")));
        Assert.IsNull(TestAudioMute.Correction(new EngineEvent(EngineEventType.SettingChanged, "core", """{"key": "stream.Radio.sink", "value": "None"}""")));
    }

    [TestMethod]
    [DataRow("stream.Radio.sink", "\"Audio\"", "\"None\"")]
    [DataRow("stream.Radio 2.sink", "\"Audio\"", "\"None\"")]
    [DataRow("stream.Radio.sink", "\"None\"", null)]
    [DataRow("stream.Radio.muted", "false", "true")]
    [DataRow("stream.Radio.muted", "true", null)]
    [DataRow("stream.Radio.volume", "1.0", null)]
    [DataRow("fft.size", "65536", null)]
    [DataRow("stream..sink", "\"Audio\"", null)]
    public void CorrectionOnlyForAnAudibleStream(string key, string valueJson, string? expected)
    {
        using var doc = JsonDocument.Parse(valueJson);
        Assert.AreEqual(expected, TestAudioMute.Correction(key, doc.RootElement));
    }
}
