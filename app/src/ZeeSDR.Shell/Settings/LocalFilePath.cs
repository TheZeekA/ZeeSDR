// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Frozen;

namespace ZeeSDR.Shell.Settings;

/// <summary>
/// Checks a file or folder path the user typed or pasted (a File setting, the SDR++ import folder), before anything
/// touches the disk or the engine. Only a full path on a local drive letter (<c>X:\…</c>) is accepted: network (UNC),
/// <c>\\?\</c> and device paths could stall a read or open a device, and a relative path would depend on the working
/// folder. Nothing is expanded (no environment variables, no <c>~</c>). Pure; any thread.
/// </summary>
public static class LocalFilePath
{
    public const string NotFullPath = "Type the full path of a file on this computer, like C:\\Recordings\\radio.wav.";
    public const string NetworkPath = "ZeeSDR can only open files on this computer's own drives. Copy the file to this computer first.";
    public const string ReservedName = "That name is reserved by Windows. Choose another file.";
    public const string Missing = "There's no file at that path. Check the name, or choose Browse….";
    public const string Slow = "ZeeSDR couldn't check that file in time. Please try again.";

    public const string NotFullFolder = "Type the full path of a folder on this computer, like C:\\Users\\you\\Downloads\\sdrpp_windows_x64.";
    public const string NetworkFolder = "ZeeSDR can only read folders on this computer's own drives. Copy the folder to this computer first.";
    public const string ReservedFolderName = "That name is reserved by Windows. Choose another folder.";

    /// <summary>The longest path accepted (characters).</summary>
    public const int MaxLength = 1024;

    private static readonly FrozenSet<string> Reserved = new[]
    {
        "CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$",
        "COM0", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
        "LPT0", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9",
    }.ToFrozenSet(StringComparer.OrdinalIgnoreCase);

    private enum Problem { None, NotFull, Network, Reserved }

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
        string s = Clean(raw);
        if (s.Length == 0)
        {
            return false;
        }

        Problem p = Check(s);
        if (p == Problem.None && (s.Length < 4 || s.EndsWith('\\')))
        {
            p = Problem.NotFull; // a file needs a name after the drive and folders
        }

        if (p != Problem.None)
        {
            error = p switch
            {
                Problem.Network => NetworkPath,
                Problem.Reserved => ReservedName,
                _ => NotFullPath,
            };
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

    /// <summary>
    /// As <see cref="TryNormalize"/>, for a folder: trailing separators go (a drive root keeps its one, <c>E:\</c>), and
    /// the messages talk about folders.
    /// </summary>
    public static bool TryNormalizeFolder(string? raw, out string path, out string? error)
    {
        path = "";
        error = null;
        string s = Clean(raw);
        if (s.Length == 0)
        {
            return false;
        }

        if (s.Length > 3)
        {
            s = s.TrimEnd('\\');
            if (s.Length == 2 && s[1] == ':')
            {
                s += "\\"; // a drive root keeps its separator
            }
        }

        Problem p = Check(s);
        if (p != Problem.None)
        {
            error = p switch
            {
                Problem.Network => NetworkFolder,
                Problem.Reserved => ReservedFolderName,
                _ => NotFullFolder,
            };
            return false;
        }

        path = s;
        return true;
    }

    /// <summary>Trims, removes one pair of surrounding quotes, and turns <c>/</c> into <c>\</c>.</summary>
    private static string Clean(string? raw)
    {
        string s = (raw ?? "").Trim();
        if (s.Length >= 2 && (s[0] == '"' || s[0] == '\'') && s[^1] == s[0])
        {
            s = s[1..^1].Trim();
        }

        return s.Replace('/', '\\');
    }

    /// <summary>The checks shared by files and folders: <c>X:\</c> then valid, non-reserved names.</summary>
    private static Problem Check(string s)
    {
        if (s.StartsWith(@"\\", StringComparison.Ordinal) || s.StartsWith(@"\??\", StringComparison.Ordinal))
        {
            return Problem.Network;
        }

        if (s.Length > MaxLength || s.Length < 3 || !char.IsAsciiLetter(s[0]) || s[1] != ':' || s[2] != '\\')
        {
            return Problem.NotFull;
        }

        for (int i = 2; i < s.Length; i++)
        {
            char c = s[i];
            if (c < ' ' || c is ':' or '*' or '?' or '"' or '<' or '>' or '|')
            {
                return Problem.NotFull;
            }
        }

        foreach (string segment in s[3..].Split('\\', StringSplitOptions.RemoveEmptyEntries))
        {
            // Windows maps "nul.wav" and "aux .wav" to the device too.
            int dot = segment.IndexOf('.', StringComparison.Ordinal);
            string stem = (dot < 0 ? segment : segment[..dot]).TrimEnd(' ');
            if (Reserved.Contains(stem))
            {
                return Problem.Reserved;
            }
        }

        return Problem.None;
    }
}
