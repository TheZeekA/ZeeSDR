// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Frozen;

namespace ZeeSDR.Shell.Settings;

/// <summary>
/// Checks a file path the user typed or pasted for a File setting, before anything touches the disk or the engine.
/// Only a full path on a local drive letter (<c>X:\…</c>) is accepted: network (UNC), <c>\\?\</c> and device paths
/// could stall the engine or open a device, and a relative path would depend on the engine's working folder.
/// Nothing is expanded (no environment variables, no <c>~</c>). Pure; any thread.
/// </summary>
public static class LocalFilePath
{
    public const string NotFullPath = "Type the full path of a file on this computer, like C:\\Recordings\\radio.wav.";
    public const string NetworkPath = "ZeeSDR can only open files on this computer's own drives. Copy the file to this computer first.";
    public const string ReservedName = "That name is reserved by Windows. Choose another file.";
    public const string Missing = "There's no file at that path. Check the name, or choose Browse….";
    public const string Slow = "ZeeSDR couldn't check that file in time. Please try again.";

    /// <summary>The longest path accepted (characters).</summary>
    public const int MaxLength = 1024;

    private static readonly FrozenSet<string> Reserved = new[]
    {
        "CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$",
        "COM0", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
        "LPT0", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9",
    }.ToFrozenSet(StringComparer.OrdinalIgnoreCase);

    /// <summary>
    /// Trims <paramref name="raw"/> and one pair of surrounding quotes (Explorer's "Copy as path"), turns <c>/</c> into
    /// <c>\</c>, and checks it. False with a null <paramref name="error"/> when nothing is left (no path to send);
    /// false with a plain message when it can't be used.
    /// </summary>
    public static bool TryNormalize(string? raw, IReadOnlyList<string> extensions, out string path, out string? error)
    {
        ArgumentNullException.ThrowIfNull(extensions);
        path = "";
        error = null;
        string s = (raw ?? "").Trim();
        if (s.Length >= 2 && (s[0] == '"' || s[0] == '\'') && s[^1] == s[0])
        {
            s = s[1..^1].Trim();
        }

        if (s.Length == 0)
        {
            return false;
        }

        s = s.Replace('/', '\\');
        if (s.StartsWith(@"\\", StringComparison.Ordinal) || s.StartsWith(@"\??\", StringComparison.Ordinal))
        {
            error = NetworkPath;
            return false;
        }

        if (s.Length > MaxLength || s.Length < 4 || !char.IsAsciiLetter(s[0]) || s[1] != ':' || s[2] != '\\')
        {
            error = NotFullPath;
            return false;
        }

        for (int i = 2; i < s.Length; i++)
        {
            char c = s[i];
            if (c < ' ' || c is ':' or '*' or '?' or '"' or '<' or '>' or '|')
            {
                error = NotFullPath;
                return false;
            }
        }

        foreach (string segment in s[3..].Split('\\', StringSplitOptions.RemoveEmptyEntries))
        {
            // Windows maps "nul.wav" and "aux .wav" to the device too.
            int dot = segment.IndexOf('.', StringComparison.Ordinal);
            string stem = (dot < 0 ? segment : segment[..dot]).TrimEnd(' ');
            if (Reserved.Contains(stem))
            {
                error = ReservedName;
                return false;
            }
        }

        if (s.EndsWith('\\'))
        {
            error = NotFullPath;
            return false;
        }

        string[] wanted = [.. extensions.Select(e => e.Trim()).Where(e => e.Length > 0 && e != "*" && e != ".*").Select(e => e.StartsWith('.') ? e : "." + e)];
        if (wanted.Length > 0 && !wanted.Contains(Path.GetExtension(s), StringComparer.OrdinalIgnoreCase))
        {
            error = "This needs a " + string.Join(" or ", wanted) + " file.";
            return false;
        }

        path = s;
        return true;
    }
}
