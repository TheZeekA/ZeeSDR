// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using System.Globalization;
using System.Text;

namespace ZeeSDR.Shell.Storage;

/// <summary>A thread-safe daily log file (<c>zeesdr-YYYYMMDD.log</c>). The newest 7 files are kept. It never throws.</summary>
public sealed class FileLog
{
    private const int KeepFiles = 7;

    private static readonly UTF8Encoding Utf8 = new(false);

    private readonly object gate = new();
    private readonly string dir;
    private readonly TimeProvider time;
    private string? prunedFor;

    public FileLog(string dir, TimeProvider time)
    {
        this.dir = dir ?? throw new ArgumentNullException(nameof(dir));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
    }

    public void Info(string text) => Write("INFO", text);

    public void Warn(string text) => Write("WARN", text);

    public void Error(string text) => Write("ERROR", text);

    private void Write(string level, string? text)
    {
        try
        {
            DateTimeOffset now = time.GetLocalNow();
            string oneLine = (text ?? "").ReplaceLineEndings(" | ");
            string line = string.Create(CultureInfo.InvariantCulture, $"{now:yyyy-MM-dd HH:mm:ss.fff} [{level}] {oneLine}{Environment.NewLine}");
            string day = now.ToString("yyyyMMdd", CultureInfo.InvariantCulture);
            lock (gate)
            {
                Directory.CreateDirectory(dir);
                string path = Path.Combine(dir, "zeesdr-" + day + ".log");
                using (var fs = new FileStream(path, FileMode.Append, FileAccess.Write, FileShare.ReadWrite | FileShare.Delete))
                {
                    byte[] bytes = Utf8.GetBytes(line);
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
