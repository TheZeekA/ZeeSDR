// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Recording;

/// <summary>
/// Whether a folder is inside OneDrive (P9): its path starts, by whole folder names and without case, with one of the
/// folders in <c>%OneDrive%</c>, <c>%OneDriveConsumer%</c> or <c>%OneDriveCommercial%</c>. A raw-signal (IQ) hour is
/// about 35 GB, so a recording there would fill the cloud backup.
/// </summary>
public static class OneDrive
{
    private static readonly string[] Variables = ["OneDrive", "OneDriveConsumer", "OneDriveCommercial"];

    /// <param name="folder">The folder to test.</param>
    /// <param name="env">Reads an environment variable (<see cref="Environment.GetEnvironmentVariable(string)"/> in the app).</param>
    public static bool Contains(string folder, Func<string, string?> env)
    {
        ArgumentNullException.ThrowIfNull(env);
        if (string.IsNullOrWhiteSpace(folder))
        {
            return false;
        }

        string f = Normal(folder);
        foreach (string v in Variables)
        {
            if (env(v) is { Length: > 0 } root)
            {
                string r = Normal(root);
                if (f.Equals(r, StringComparison.OrdinalIgnoreCase) || f.StartsWith(r + "\\", StringComparison.OrdinalIgnoreCase))
                {
                    return true;
                }
            }
        }

        return false;
    }

    private static string Normal(string p) => p.Trim().Replace('/', '\\').TrimEnd('\\');
}
