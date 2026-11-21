// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using System.Globalization;
using System.Text.Json;

namespace ZeeSDR.Shell.Storage;

/// <summary>A process as the session marker records it: its PID and start time.</summary>
public readonly record struct SessionIdentity(int Pid, DateTimeOffset Started)
{
    /// <summary>This process.</summary>
    public static SessionIdentity Current()
    {
        using Process p = Process.GetCurrentProcess();
        return new SessionIdentity(p.Id, new DateTimeOffset(p.StartTime));
    }
}

/// <summary>
/// The unclean-exit marker (5a P13, ruling I7): <c>logs\session.running</c> holds the PID, the process start time and the
/// boot time. It is written at startup, after the single-instance check, and deleted at the end of a clean shutdown. A
/// marker found at the next start counts as an unclean exit only if that PID isn't running with that start time and it
/// started after the current boot (a restart or power loss is not ZeeSDR's crash). It never throws.
/// </summary>
public sealed class SessionMarker
{
    public const string FileName = "session.running";

    private readonly string path;
    private readonly SessionIdentity me;

    private SessionMarker(string path, SessionIdentity me, bool unclean, DateTimeOffset? previousStart)
    {
        this.path = path;
        this.me = me;
        PreviousEndedUnexpectedly = unclean;
        PreviousStart = previousStart;
    }

    /// <summary>True when the session before this one ended without a clean shutdown (a crash or a kill).</summary>
    public bool PreviousEndedUnexpectedly { get; }

    /// <summary>When the previous session started, if its marker was read.</summary>
    public DateTimeOffset? PreviousStart { get; }

    /// <summary>For this process, with the real process table and boot time.</summary>
    public static SessionMarker Begin(string logsDir) => Begin(logsDir, SessionIdentity.Current(), IsRunning, BootTime());

    /// <summary>Reads the previous marker, then writes this session's.</summary>
    public static SessionMarker Begin(string logsDir, SessionIdentity me, Func<int, DateTimeOffset, bool> isRunning, DateTimeOffset bootTime)
    {
        ArgumentNullException.ThrowIfNull(logsDir);
        ArgumentNullException.ThrowIfNull(isRunning);
        string path = Path.Combine(logsDir, FileName);
        bool unclean = false;
        DateTimeOffset? previous = null;
        try
        {
            if (Read(path) is { } prev)
            {
                previous = prev.Started;
                unclean = prev.Started > bootTime && !isRunning(prev.Pid, prev.Started);
            }

            Directory.CreateDirectory(logsDir);
            AtomicFile.WriteAllText(path, JsonSerializer.Serialize(new Dictionary<string, object>
            {
                ["pid"] = me.Pid,
                ["started"] = me.Started.ToString("O", CultureInfo.InvariantCulture),
                ["boot"] = bootTime.ToString("O", CultureInfo.InvariantCulture),
            }));
        }
#pragma warning disable CA1031 // The marker is a courtesy: never a reason to fail the start.
        catch (Exception e)
#pragma warning restore CA1031
        {
            Debug.WriteLine("SessionMarker: " + e.Message);
        }

        return new SessionMarker(path, me, unclean, previous);
    }

    /// <summary>At the end of a clean shutdown: removes the marker if it is still this session's.</summary>
    public void EndCleanly()
    {
        try
        {
            if (Read(path) is { } m && m == me)
            {
                File.Delete(path);
            }
        }
#pragma warning disable CA1031 // See Begin.
        catch (Exception e)
#pragma warning restore CA1031
        {
            Debug.WriteLine("SessionMarker: " + e.Message);
        }
    }

    /// <summary>True when process <paramref name="pid"/> runs and started at <paramref name="started"/> (within a second).</summary>
    public static bool IsRunning(int pid, DateTimeOffset started)
    {
        try
        {
            using Process p = Process.GetProcessById(pid);
            return Math.Abs((new DateTimeOffset(p.StartTime) - started).TotalSeconds) < 1;
        }
#pragma warning disable CA1031 // Gone, or not ours to look at: not that session.
        catch (Exception)
#pragma warning restore CA1031
        {
            return false;
        }
    }

    /// <summary>When Windows last started.</summary>
    public static DateTimeOffset BootTime() => DateTimeOffset.Now - TimeSpan.FromMilliseconds(Environment.TickCount64);

    private static SessionIdentity? Read(string path)
    {
        if (!File.Exists(path) || AtomicFile.ReadAllTextBounded(path, 4096) is not { } text)
        {
            return null;
        }

        try
        {
            using var doc = JsonDocument.Parse(text);
            JsonElement r = doc.RootElement;
            return r.ValueKind == JsonValueKind.Object
                && r.TryGetProperty("pid", out JsonElement pid) && pid.TryGetInt32(out int id)
                && r.TryGetProperty("started", out JsonElement s) && s.ValueKind == JsonValueKind.String
                && DateTimeOffset.TryParse(s.GetString(), CultureInfo.InvariantCulture, DateTimeStyles.RoundtripKind, out DateTimeOffset started)
                ? new SessionIdentity(id, started)
                : null;
        }
        catch (JsonException)
        {
            return null;
        }
    }
}
