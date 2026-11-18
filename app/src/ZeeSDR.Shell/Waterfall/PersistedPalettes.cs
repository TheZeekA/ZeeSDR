// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Storage;

namespace ZeeSDR.Shell.Waterfall;

/// <summary>
/// Reads the imported palettes kept in the palettes folder (P24): the first 32 <c>*.json</c> files by name (ordinal,
/// ignoring case), each at most 4 MiB. Links and unreadable or oversized files are skipped with a log line. Blocking file
/// I/O: call it off the UI thread. Never throws for the folder's content.
/// </summary>
public static class PersistedPalettes
{
    /// <summary>The renderer's palette cap.</summary>
    public const int MaxPalettes = 32;

    /// <summary>The most directory entries listed before sorting (a bound on a folder full of junk).</summary>
    public const int MaxListed = 4096;

    public static IReadOnlyList<string> Read(string dir, Action<string> log)
    {
        ArgumentNullException.ThrowIfNull(dir);
        ArgumentNullException.ThrowIfNull(log);
        string[] files;
        try
        {
            if (!Directory.Exists(dir))
            {
                return [];
            }

            // Sorted before the cap, so the 32 kept are always the first 32 by name.
            files = [.. Directory.EnumerateFiles(dir, "*.json").Take(MaxListed).Order(StringComparer.OrdinalIgnoreCase)];
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException)
        {
            log("palettes: could not list the palettes folder: " + e.Message);
            return [];
        }

        var found = new List<string>();
        foreach (string f in files)
        {
            if (found.Count >= MaxPalettes)
            {
                log($"palettes: more than {MaxPalettes} palettes; the rest are not loaded");
                break;
            }

            if (ReadOne(f, log) is { } json)
            {
                found.Add(json);
            }
        }

        return found;
    }

    /// <summary>
    /// Renames every palette file in <paramref name="dir"/> whose content is <paramref name="json"/> to
    /// <c>&lt;name&gt;.json.bad</c>, so a palette the renderer refused is not loaded again (the file is kept for the user).
    /// Returns how many were renamed. Blocking file I/O: call it off the UI thread. Never throws for the folder's content.
    /// </summary>
    public static int MarkBad(string dir, string json, Action<string> log)
    {
        ArgumentNullException.ThrowIfNull(dir);
        ArgumentNullException.ThrowIfNull(json);
        ArgumentNullException.ThrowIfNull(log);
        string[] files;
        try
        {
            if (!Directory.Exists(dir))
            {
                return 0;
            }

            files = [.. Directory.EnumerateFiles(dir, "*.json").Take(MaxListed)];
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException)
        {
            log("palettes: could not list the palettes folder: " + e.Message);
            return 0;
        }

        int marked = 0;
        foreach (string f in files)
        {
            if (!string.Equals(Path.GetExtension(f), ".json", StringComparison.OrdinalIgnoreCase)
                || !string.Equals(ReadOne(f, _ => { }), json, StringComparison.Ordinal))
            {
                continue;
            }

            try
            {
                File.Move(f, f + ".bad", overwrite: true);
                marked++;
                log($"palettes: the display refused {Path.GetFileName(f)}; renamed it to {Path.GetFileName(f)}.bad so it is not loaded again");
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException)
            {
                log($"palettes: the display refused {Path.GetFileName(f)}, and it could not be renamed: {e.Message}");
            }
        }

        return marked;
    }

    private static string? ReadOne(string path, Action<string> log)
    {
        try
        {
            if ((File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0)
            {
                log($"palettes: skipped {Path.GetFileName(path)} (a link)");
                return null;
            }

            string? json = AtomicFile.ReadAllTextBounded(path);
            if (json is null)
            {
                log($"palettes: skipped {Path.GetFileName(path)} (unreadable or larger than 4 MiB)");
            }

            return json;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException or InvalidDataException)
        {
            log($"palettes: skipped {Path.GetFileName(path)}: {e.Message}");
            return null;
        }
    }
}
