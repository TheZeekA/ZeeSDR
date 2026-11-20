// SPDX-License-Identifier: GPL-3.0-or-later
using System.Buffers;
using System.Text;
using System.Text.Encodings.Web;
using System.Text.Json;
using ZeeSDR.Native.Engine;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Native.Tests;

/// <summary>Runs every post inline on the posting thread (the engine dispatcher thread, for events).</summary>
internal sealed class ImmediateDispatcher : IUiDispatcher
{
    public bool HasThreadAccess => true;

    public bool Post(Action action)
    {
        ArgumentNullException.ThrowIfNull(action);
        action();
        return true;
    }
}

/// <summary>Records every event an <see cref="EngineHost"/> delivers, for bounded waits.</summary>
internal sealed class EventRecorder
{
    private readonly object gate = new();
    private readonly List<EngineEvent> events = [];

    public EventRecorder(IEngineClient engine)
    {
        ArgumentNullException.ThrowIfNull(engine);
        engine.EventsReceived += batch =>
        {
            lock (gate)
            {
                events.AddRange(batch);
            }
        };
    }

    /// <summary>The number of events recorded so far: pass it to <see cref="WaitFor"/> to ignore older ones.</summary>
    public int Mark
    {
        get
        {
            lock (gate)
            {
                return events.Count;
            }
        }
    }

    /// <summary>Waits (bounded) for an event at index <paramref name="since"/> or later that matches.</summary>
    public EngineEvent WaitFor(Func<EngineEvent, bool> match, TimeSpan timeout, int since = 0,
        CancellationToken ct = default)
    {
        ArgumentNullException.ThrowIfNull(match);
        EngineEvent? found = null;
        Bounded.Wait(() =>
        {
            lock (gate)
            {
                for (int i = since; i < events.Count; i++)
                {
                    if (match(events[i]))
                    {
                        found = events[i];
                        return true;
                    }
                }
            }

            return false;
        }, timeout, "a matching engine event", ct);
        return found!;
    }
}

/// <summary>
/// One engine for the whole Native test assembly (zse_init succeeds once per process). It plays a generated I/Q
/// recording through the File source with the audio output set to "None", from a non-ASCII config directory.
/// </summary>
[TestClass]
public static class EngineFixture
{
    public const string WavName = "zeesdr-test_100000000Hz.wav";

    private static readonly TimeSpan StepTimeout = TimeSpan.FromSeconds(15);

    internal static EngineHost Host { get; private set; } = null!;

    internal static EventRecorder Events { get; private set; } = null!;

    internal static string RootDir { get; private set; } = "";

    internal static string ConfigDir { get; private set; } = "";

    internal static EngineResult InitResult { get; private set; }

    /// <summary>The settings owners right after zse_init, while the stream's sink was still the default "Audio".</summary>
    internal static IReadOnlyList<string> OwnersAfterInit { get; private set; } = [];

    /// <summary>The audio sinks' schemas (owners <c>sink.*</c>) right after zse_init, before the sink was set to "None" and they went away.</summary>
    internal static IReadOnlyDictionary<string, string> SinkSchemasAfterInit { get; private set; } = new Dictionary<string, string>();

    [AssemblyInitialize]
    public static async Task InitAsync(TestContext context)
    {
        ArgumentNullException.ThrowIfNull(context);
        CancellationToken ct = context.CancellationToken;
        Environment.SetEnvironmentVariable(TestPaths.NoAudioVariable, "1"); // in-process engine: never a sound device
        Environment.SetEnvironmentVariable(TestPaths.NoRtlSdrVariable, "1"); // nor the owner's RTL-SDR
        RootDir = TestPaths.NewTempDir("zeesdr-tëst-ζ");
        ConfigDir = Path.Combine(RootDir, "engine");
        string wav = Path.Combine(RootDir, WavName);
        await Bounded.RunAsync(() =>
        {
            IqWavWriter.Write(wav, 1_024_000, 2.0, 200_000, 0.4f, 0.013f, 0x2E5DA7);
            return Task.FromResult(0);
        }, StepTimeout, "writing the test recording", ct);

        Host = new EngineHost(new ImmediateDispatcher());
        Events = new EventRecorder(Host);
        string modules = Path.Combine(AppContext.BaseDirectory, "modules");
        InitResult = await Step(() => Host.InitAsync(ConfigDir, modules), "zse_init", ct);
        Expect(InitResult, "zse_init");

        // The audio sink's owner exists only while "Audio" is the stream's sink, so the owners are listed before the
        // sink is set to "None" (nothing plays yet: no source has started).
        EngineResult<IReadOnlyList<string>> owners = await Step(() => Host.ListOwnersAsync(), "owners after init", ct);
        Expect(new EngineResult(owners.Status, owners.Message), "owners after init");
        OwnersAfterInit = owners.Value!;
        var sinkSchemas = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach (string owner in OwnersAfterInit.Where(o => o.StartsWith("sink.", StringComparison.Ordinal)))
        {
            EngineResult<string> schema = await Step(() => Host.GetSchemaJsonAsync(owner), "schema " + owner, ct);
            Expect(new EngineResult(schema.Status, schema.Message), "schema " + owner);
            sinkSchemas[owner] = schema.Value!;
        }

        SinkSchemasAfterInit = sinkSchemas;
        Expect(await Step(() => Host.SetValueAsync("core", "stream.Radio.sink", "\"None\""), "sink None", ct), "sink None");
        Expect(await Step(() => Host.SelectSourceAsync("File"), "select File", ct), "select File");
        Expect(await Step(() => Host.SetValueAsync("source.File", "float32", "false"), "float32", ct), "float32");
        Expect(await Step(() => Host.SetValueAsync("source.File", "path", JsonString(wav)), "path", ct), "path");
        Expect(await Step(() => Host.StartAsync(), "zse_start", ct), "zse_start");
    }

    [AssemblyCleanup]
    public static async Task CleanupAsync(TestContext context)
    {
        ArgumentNullException.ThrowIfNull(context);
        try
        {
            if (Host is not null)
            {
                EngineResult r = await Bounded.RunAsync(() => Host.ShutdownAsync(TimeSpan.FromSeconds(20)),
                    TimeSpan.FromSeconds(30), "engine shutdown", context.CancellationToken);
                Assert.IsTrue(r.Ok, $"shutdown: {r.Status} {r.Message}");
            }
        }
        finally
        {
            TestPaths.DeleteTempDirs();
        }
    }

    /// <summary>
    /// Tunes the Radio VFO to 100 MHz (offset 0) and waits until the engine reports it there. A test that expects a
    /// VfoChanged calls this first: tuning to where the VFO already is may emit nothing.
    /// </summary>
    internal static async Task ResetVfoAsync(CancellationToken ct = default)
    {
        EngineResult r = await Step(() => Host.TuneVfoAsync("Radio", 100_000_000), "tune Radio to 100 MHz", ct);
        Expect(r, "tune Radio to 100 MHz");
        var deadline = DateTime.UtcNow + StepTimeout;
        while (true)
        {
            EngineResult<string> vfos = await Step(() => Host.ListVfosJsonAsync(), "zse_list_vfos", ct);
            Expect(new EngineResult(vfos.Status, vfos.Message), "zse_list_vfos");
            if (RadioOffset(vfos.Value!) is double off && Math.Abs(off) <= 1)
            {
                return;
            }

            if (DateTime.UtcNow > deadline)
            {
                Assert.Fail($"the Radio VFO did not reach offset 0: {vfos.Value}");
            }

            await Task.Delay(20, ct);
        }
    }

    /// <summary>A JSON string literal, keeping non-ASCII characters as raw UTF-8.</summary>
    internal static string JsonString(string s)
    {
        var buffer = new ArrayBufferWriter<byte>();
        using (var w = new Utf8JsonWriter(buffer, new JsonWriterOptions { Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping }))
        {
            w.WriteStringValue(s);
        }

        return Encoding.UTF8.GetString(buffer.WrittenSpan);
    }

    internal static Task<T> Step<T>(Func<Task<T>> f, string what, CancellationToken ct) =>
        Bounded.RunAsync(f, StepTimeout, what, ct);

    internal static void Expect(EngineResult r, string what) =>
        Assert.IsTrue(r.Ok, $"{what}: {r.Status} {r.Message}");

    private static double? RadioOffset(string vfosJson)
    {
        using var doc = JsonDocument.Parse(vfosJson);
        foreach (JsonElement v in doc.RootElement.EnumerateArray())
        {
            if (v.TryGetProperty("name", out JsonElement n) && n.GetString() == "Radio")
            {
                return v.GetProperty("offsetHz").GetDouble();
            }
        }

        return null;
    }
}
