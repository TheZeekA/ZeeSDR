// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.Recording;

/// <summary>
/// What the Recordings list may hand to Windows (P8): a folder for Explorer and a <c>.wav</c> for its app. The app's
/// launcher checks these right before it starts anything; a refusal is a reason in words, for the log.
/// </summary>
public static class LaunchRules
{
    /// <summary>
    /// Why <paramref name="folder"/> can't be opened in Explorer, or null: a drive folder the engine would take
    /// (<see cref="FolderPath"/>), with no comma (Explorer splits its argument at commas), that exists and is not a link.
    /// </summary>
    public static string? FolderProblem(string? folder, Func<string, bool> exists, Func<string, FileAttributes> attributes)
    {
        ArgumentNullException.ThrowIfNull(exists);
        ArgumentNullException.ThrowIfNull(attributes);
        if (string.IsNullOrEmpty(folder))
        {
            return "no folder";
        }

        if (FolderPath.Problem(folder) is { } p)
        {
            return p;
        }

        if (folder.Contains(',', StringComparison.Ordinal))
        {
            return "it contains a comma";
        }

        if (!exists(folder))
        {
            return "it doesn't exist";
        }

        return (attributes(folder) & FileAttributes.ReparsePoint) != 0 ? "it is a link" : null;
    }

    /// <summary>
    /// How a checked folder (<see cref="FolderProblem"/> said null) is opened: Windows opens the folder itself
    /// (ShellExecute, verb <c>open</c>), so no command line is built from the path. Owner bug (0.2.0-beta.3): explorer.exe
    /// got the path with a trailing backslash as an argument; a space ("ZeeSDR Recordings") made it quoted as
    /// <c>"...\ZeeSDR Recordings\\"</c>, which Explorer didn't parse, and it opened Documents instead.
    /// </summary>
    public static System.Diagnostics.ProcessStartInfo FolderStartInfo(string folder)
    {
        ArgumentException.ThrowIfNullOrEmpty(folder);
        string path = Path.GetPathRoot(folder) is { } root && string.Equals(root, folder, StringComparison.Ordinal)
            ? folder // "C:\" keeps its backslash
            : Path.TrimEndingDirectorySeparator(folder);
        return new System.Diagnostics.ProcessStartInfo(path) { UseShellExecute = true, Verb = "open" };
    }

    /// <summary>
    /// Why <paramref name="file"/> can't be opened with its Windows app, or null: a fully qualified local <c>.wav</c>
    /// path (no device or UNC path, no ':' after the drive: no alternate data stream) directly inside the recordings
    /// <paramref name="folder"/>, that exists and is not a link (checked again here, at the moment it is opened).
    /// </summary>
    public static string? FileProblem(string? file, string? folder, Func<string, bool> exists, Func<string, FileAttributes> attributes)
    {
        ArgumentNullException.ThrowIfNull(exists);
        ArgumentNullException.ThrowIfNull(attributes);
        if (string.IsNullOrEmpty(file) || !Path.IsPathFullyQualified(file) || file.StartsWith(@"\\", StringComparison.Ordinal))
        {
            return "not a full local path";
        }

        if (file.IndexOf(':', 2) >= 0)
        {
            return "it contains ':' after the drive letter";
        }

        string? dir = Path.GetDirectoryName(file);
        if (string.IsNullOrEmpty(folder) || dir is null
            || !string.Equals(Path.TrimEndingDirectorySeparator(dir), Path.TrimEndingDirectorySeparator(folder), StringComparison.OrdinalIgnoreCase))
        {
            return "it isn't in the recordings folder";
        }

        if (!file.EndsWith(".wav", StringComparison.OrdinalIgnoreCase))
        {
            return "not a .wav file";
        }

        if (!exists(file))
        {
            return "it doesn't exist";
        }

        return (attributes(file) & FileAttributes.ReparsePoint) != 0 ? "it is a link" : null;
    }
}
