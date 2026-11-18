// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using System.Globalization;
using System.Text;

namespace ZeeSDR.Shell.Storage;

/// <summary>
/// A thread-safe daily log file (<c>zeesdr-YYYYMMDD.log</c>). The newest 7 files are kept, and each day's file stops at
/// <see cref="MaxBytesPerDay"/> with one closing line, so a module that logs in a loop can't fill the disk. It never throws.
/// </summary>
public sealed class FileLog
{
    /// <summary>The default daily size limit (16 MiB).</summary>
    public const long DefaultMaxBytesPerDay = 16L << 20;

    /// <summary>The line written once when a day's file reaches its limit.</summary>
    public const string LimitReached = "The log reached its size limit for today; later lines are not written.";

    private const int KeepFiles = 7;

    private static readonly UTF8Encoding Utf8 = new(false);

    private readonly object gate = new();
    private readonly string dir;
    private readonly TimeProvider time;
    private string? prunedFor;
    private string? fullFor;

    public FileLog(string dir, TimeProvider time)
    {
        this.dir = dir ?? throw new ArgumentNullException(nameof(dir));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
    }

    /// <summary>The most a day's file grows to (plus the one <see cref="LimitReached"/> line).</summary>
    public long MaxBytesPerDay { get; init; } = DefaultMaxBytesPerDay;

    public void Info(string text) => Write("INFO", text);

    public void Warn(string text) => Write("WARN", text);

    public void Error(string text) => Write("ERROR", text);

    private void Write(string level, string? text)
    {
        try
        {
            DateTimeOffset now = time.GetLocalNow();
            string oneLine = (text ?? "").ReplaceLineEndings(" | ");
            string day = now.ToString("yyyyMMdd", CultureInfo.InvariantCulture);
            lock (gate)
            {
                if (fullFor == day)
                {
                    return; // no file I/O at all once today's file is full
                }

                Directory.CreateDirectory(dir);
                string path = Path.Combine(dir, "zeesdr-" + day + ".log");
                using (var fs = new FileStream(path, FileMode.Append, FileAccess.Write, FileShare.ReadWrite | FileShare.Delete))
                {
                    byte[] bytes = Utf8.GetBytes(Line(now, level, oneLine));
                    if (fs.Length + bytes.Length > MaxBytesPerDay)
                    {
                        fullFor = day;
                        bytes = Utf8.GetBytes(Line(now, "WARN", LimitReached));
                    }

                    fs.Write(bytes, 0, bytes.Length);
                }

                if (prunedFor != day)
                {
                    prunedFor = day;
                    Prune();
                }
            }
        }
        catch (Exception e)
        {
            Debug.WriteLine($"FileLog: {e.Message}");
        }
    }

    private static string Line(DateTimeOffset now, string level, string text) =>
        string.Create(CultureInfo.InvariantCulture, $"{now:yyyy-MM-dd HH:mm:ss.fff} [{level}] {text}{Environment.NewLine}");

    private void Prune()
    {
        foreach (string old in Directory.GetFiles(dir, "zeesdr-????????.log").OrderByDescending(f => f, StringComparer.Ordinal).Skip(KeepFiles))
        {
            try
            {
                File.Delete(old);
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException)
            {
                Debug.WriteLine($"FileLog: could not delete {old}: {e.Message}");
            }
        }
    }
}
