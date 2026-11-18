// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text;

namespace ZeeSDR.Shell.Storage;

/// <summary>Crash-safe file writes (temp file, flush, rename) and size-bounded reads.</summary>
public static class AtomicFile
{
    /// <summary>The largest file the shell reads (untrusted input).</summary>
    public const long MaxBytes = 4 << 20;

    private static readonly int[] RetryDelaysMs = [50, 100, 200];
    private static readonly UTF8Encoding Utf8 = new(false);

    /// <summary>
    /// Writes <paramref name="utf8"/> to <c>path.tmp-&lt;pid&gt;-&lt;guid&gt;</c>, flushes it to disk, then renames it over
    /// <paramref name="path"/>. The rename is retried 3 times (50/100/200 ms) on an <see cref="IOException"/> or
    /// <see cref="UnauthorizedAccessException"/>. The temp file is deleted on failure, then the exception is rethrown.
    /// </summary>
    public static void WriteAllText(string path, string utf8)
    {
        ArgumentException.ThrowIfNullOrEmpty(path);
        ArgumentNullException.ThrowIfNull(utf8);
        // Unique per write: two writers of one file in this process (a flush beside a queued save) never share a temp file.
        string tmp = path + ".tmp-" + Environment.ProcessId.ToString(CultureInfo.InvariantCulture) + "-" + Guid.NewGuid().ToString("N");
        try
        {
            string? dir = Path.GetDirectoryName(path);
            if (!string.IsNullOrEmpty(dir))
            {
                Directory.CreateDirectory(dir);
            }

            using (var fs = new FileStream(tmp, FileMode.Create, FileAccess.Write, FileShare.None))
            {
                byte[] bytes = Utf8.GetBytes(utf8);
                fs.Write(bytes, 0, bytes.Length);
                fs.Flush(true);
            }

            for (int attempt = 0; ; attempt++)
            {
                try
                {
                    File.Move(tmp, path, overwrite: true);
                    return;
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException && attempt < RetryDelaysMs.Length)
                {
                    Thread.Sleep(RetryDelaysMs[attempt]);
                }
            }
        }
        catch
        {
            try
            {
                File.Delete(tmp);
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException)
            {
                // Best effort: the original failure is what the caller needs to see.
            }

            throw;
        }
    }

    /// <summary>
    /// Reads a UTF-8 text file. Returns null when it does not exist; throws <see cref="InvalidDataException"/> when it is larger
    /// than <paramref name="maxBytes"/>.
    /// </summary>
    public static string? ReadAllTextBounded(string path, long maxBytes = MaxBytes)
    {
        ArgumentException.ThrowIfNullOrEmpty(path);
        FileStream fs;
        try
        {
            fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
        }
        catch (Exception e) when (e is FileNotFoundException or DirectoryNotFoundException)
        {
            return null;
        }

        using (fs)
        {
            return ReadAllTextBounded(fs, Path.GetFileName(path), maxBytes);
        }
    }

    /// <summary>
    /// Reads an open stream as UTF-8 text (a BOM is skipped); throws <see cref="InvalidDataException"/> when it is larger than
    /// <paramref name="maxBytes"/>. <paramref name="name"/> is used in the message only. The stream is not disposed.
    /// </summary>
    internal static string ReadAllTextBounded(Stream fs, string name, long maxBytes = MaxBytes)
    {
        ArgumentNullException.ThrowIfNull(fs);
        if (fs.CanSeek && fs.Length > maxBytes)
        {
            throw new InvalidDataException($"{name} is larger than {maxBytes} bytes.");
        }

        using var ms = new MemoryStream();
        byte[] buf = new byte[81920];
        int n;
        while ((n = fs.Read(buf, 0, buf.Length)) > 0)
        {
            ms.Write(buf, 0, n);
            if (ms.Length > maxBytes)
            {
                throw new InvalidDataException($"{name} is larger than {maxBytes} bytes.");
            }
        }

        byte[] all = ms.GetBuffer();
        int len = (int)ms.Length;
        int skip = len >= 3 && all[0] == 0xEF && all[1] == 0xBB && all[2] == 0xBF ? 3 : 0;
        return Utf8.GetString(all, skip, len - skip);
    }
}

/// <summary>Moves a damaged file aside as <c>name.corrupt-YYYYMMDD-HHMMSS[-N]</c> and keeps the newest 3 of them.</summary>
internal static class CorruptFile
{
    private const int Keep = 3;
    private const int StampLength = 15;

    /// <summary>Renames <paramref name="path"/>. Returns the backup's path, or null if it could not be moved (then logged).</summary>
    public static string? MoveAside(string path, TimeProvider time, Action<string> log) => Aside(path, time, log, copy: false);

    /// <summary>Copies <paramref name="path"/> to a backup name (the original stays). Returns the copy's path, or null (then logged).</summary>
    public static string? CopyAside(string path, TimeProvider time, Action<string> log) => Aside(path, time, log, copy: true);

    /// <summary>Deletes <c>path.tmp-*</c> files older than a minute (left by a crash mid-save).</summary>
    public static void SweepTemps(string path, TimeProvider time)
    {
        try
        {
            string? dir = Path.GetDirectoryName(path);
            if (dir is null || !Directory.Exists(dir))
            {
                return;
            }

            DateTime cutoff = time.GetUtcNow().UtcDateTime - TimeSpan.FromMinutes(1);
            foreach (string f in Directory.GetFiles(dir, Path.GetFileName(path) + ".tmp-*"))
            {
                try
                {
                    if (File.GetLastWriteTimeUtc(f) < cutoff)
                    {
                        File.Delete(f);
                    }
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException)
                {
                    // Leave it; a later start retries.
                }
            }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            // Sweeping is housekeeping only.
        }
    }

    private static string? Aside(string path, TimeProvider time, Action<string> log, bool copy)
    {
        try
        {
            string stamp = time.GetUtcNow().ToString("yyyyMMdd-HHmmss", CultureInfo.InvariantCulture);
            string baseName = path + ".corrupt-" + stamp;
            string target = baseName;
            for (int n = 2; File.Exists(target) || Directory.Exists(target); n++)
            {
                target = baseName + "-" + n.ToString(CultureInfo.InvariantCulture);
            }

            if (copy)
            {
                File.Copy(path, target);
            }
            else
            {
                File.Move(path, target);
            }

            Prune(path);
            return target;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            log($"Could not set aside {Path.GetFileName(path)}: {e.Message}");
            return null;
        }
    }

    private static void Prune(string path)
    {
        string? dir = Path.GetDirectoryName(path);
        if (dir is null)
        {
            return;
        }

        string prefix = Path.GetFileName(path) + ".corrupt-";
        List<(string Stamp, int Suffix, string Full)> found = [];
        foreach (string f in Directory.GetFiles(dir, prefix + "*"))
        {
            string rest = Path.GetFileName(f)[prefix.Length..];
            if (rest.Length < StampLength)
            {
                continue;
            }

            int suffix = 1;
            if (rest.Length > StampLength)
            {
                if (rest[StampLength] != '-' || !int.TryParse(rest.AsSpan(StampLength + 1), NumberStyles.None, CultureInfo.InvariantCulture, out suffix))
                {
                    continue;
                }
            }

            found.Add((rest[..StampLength], suffix, f));
        }

        foreach ((string Stamp, int Suffix, string Full) old in found.OrderByDescending(x => x.Stamp, StringComparer.Ordinal).ThenByDescending(x => x.Suffix).Skip(Keep))
        {
            try
            {
                File.Delete(old.Full);
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException)
            {
                // A leftover backup is harmless.
            }
        }
    }
}
