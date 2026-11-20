// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using System.Text.Json.Nodes;
using ZeeSDR.Shell.Storage;

namespace ZeeSDR.Shell.Engine;

/// <summary>
/// <c>--mute</c> (tests only): no test may make sound on the owner's speakers. <see cref="Prepare"/> runs before
/// zse_init and sets every stream in the engine's <c>config.json</c> to the "None" sink, muted, so the Audio sink never
/// opens, not even in the moment before the shell could change it. <see cref="Correction"/> undoes a later change at
/// run time. <see cref="Restore"/> runs after the engine stopped and puts the original <c>streams</c> back, so the
/// mute is never persisted; everything else the run saved stays. Never throws: a failure is logged and the run goes on.
/// </summary>
public sealed class TestAudioMute
{
    /// <summary>The engine's main config file in its config folder.</summary>
    public const string ConfigFileName = "config.json";

    private const string StreamsKey = "streams";
    private const string StreamPrefix = "stream.";
    private const string SinkSuffix = ".sink";
    private const string MutedSuffix = ".muted";
    private const string Silent = "None";

    private readonly string path;
    private readonly JsonNode? originalStreams;
    private readonly Action<string>? log;
    private bool restored;

    private TestAudioMute(string path, JsonNode? originalStreams, Action<string>? log)
    {
        this.path = path;
        this.originalStreams = originalStreams;
        this.log = log;
    }

    /// <summary>Mutes every stream in <paramref name="engineConfigDir"/>'s config (made if missing) before zse_init.</summary>
    public static TestAudioMute Prepare(string engineConfigDir, Action<string>? log = null)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(engineConfigDir);
        string path = Path.Combine(engineConfigDir, ConfigFileName);
        JsonNode? original = null;
        try
        {
            Directory.CreateDirectory(engineConfigDir);
            JsonObject root = ReadObject(path) ?? [];
            original = root[StreamsKey]?.DeepClone();
            if (root[StreamsKey] is not JsonObject streams)
            {
                streams = [];
                root[StreamsKey] = streams;
            }

            if (!streams.ContainsKey("Radio"))
            {
                streams["Radio"] = new JsonObject { ["volume"] = 1.0 };
            }

            foreach (KeyValuePair<string, JsonNode?> s in streams.ToList())
            {
                if (s.Value is not JsonObject stream)
                {
                    stream = [];
                    streams[s.Key] = stream;
                }

                stream["sink"] = Silent;
                stream["muted"] = true;
            }

            AtomicFile.WriteAllText(path, root.ToJsonString());
        }
#pragma warning disable CA1031 // A test switch: log and go on.
        catch (Exception e)
#pragma warning restore CA1031
        {
            log?.Invoke("--mute: couldn't mute the engine config: " + e.Message);
        }

        return new TestAudioMute(path, original, log);
    }

    /// <summary>After the engine stopped: the streams as they were before <see cref="Prepare"/>. Only once.</summary>
    public void Restore()
    {
        if (restored)
        {
            return;
        }

        restored = true;
        try
        {
            JsonObject? root = ReadObject(path);
            if (root is null)
            {
                return;
            }

            if (originalStreams is null)
            {
                root.Remove(StreamsKey);
            }
            else
            {
                root[StreamsKey] = originalStreams.DeepClone();
            }

            AtomicFile.WriteAllText(path, root.ToJsonString());
        }
#pragma warning disable CA1031 // A test switch: log and go on.
        catch (Exception e)
#pragma warning restore CA1031
        {
            log?.Invoke("--mute: couldn't restore the engine config: " + e.Message);
        }
    }

    /// <summary>
    /// The value that silences core setting <paramref name="key"/> again (<c>stream.&lt;name&gt;.sink</c> not "None", or
    /// <c>stream.&lt;name&gt;.muted</c> not true), as JSON; null when it is already silent or not a stream setting.
    /// </summary>
    public static string? Correction(string key, JsonElement value)
    {
        ArgumentNullException.ThrowIfNull(key);
        if (IsStreamKey(key, SinkSuffix))
        {
            return value.ValueKind == JsonValueKind.String && value.GetString() == Silent ? null : "\"None\"";
        }

        if (IsStreamKey(key, MutedSuffix))
        {
            return value.ValueKind == JsonValueKind.True ? null : "true";
        }

        return null;
    }

    /// <summary>
    /// For a core SettingChanged event (<c>{"key": ..., "value": ...}</c>) that made a stream audible: the key and the
    /// JSON value that silences it again. Null for any other event or a malformed payload.
    /// </summary>
    public static (string Key, string Json)? Correction(EngineEvent e)
    {
        ArgumentNullException.ThrowIfNull(e);
        if (e.Type != EngineEventType.SettingChanged || e.Owner != "core")
        {
            return null;
        }

        try
        {
            using var doc = JsonDocument.Parse(e.PayloadJson);
            JsonElement root = doc.RootElement;
            if (root.ValueKind == JsonValueKind.Object && root.TryGetProperty("key", out JsonElement k) &&
                k.ValueKind == JsonValueKind.String && root.TryGetProperty("value", out JsonElement v) &&
                Correction(k.GetString()!, v) is { } json)
            {
                return (k.GetString()!, json);
            }
        }
        catch (JsonException)
        {
        }

        return null;
    }

    private static bool IsStreamKey(string key, string suffix) =>
        key.Length > StreamPrefix.Length + suffix.Length && key.StartsWith(StreamPrefix, StringComparison.Ordinal) &&
        key.EndsWith(suffix, StringComparison.Ordinal);

    private static JsonObject? ReadObject(string path)
    {
        string? text = File.Exists(path) ? AtomicFile.ReadAllTextBounded(path) : null;
        if (text is null)
        {
            return null;
        }

        try
        {
            return JsonNode.Parse(text) as JsonObject;
        }
        catch (JsonException)
        {
            return null;
        }
    }
}
