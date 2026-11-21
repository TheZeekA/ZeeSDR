// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.Scanning;

/// <summary>
/// The shell's last line of defence for RDS programme service names (the engine already publishes only complete,
/// twice-confirmed names): a real name is at most 8 characters of printable ASCII with at least two non-space
/// characters, two of them different. One letter ("b", "N") or "aaaaaaaa" is noise decoded as text and is refused
/// everywhere a name is shown or saved (the toolbar, the station finder and its bookmark list).
/// </summary>
public static class RdsStationName
{
    /// <summary>The trimmed name, or null when it fails the rules.</summary>
    public static string? Clean(string? raw)
    {
        if (raw is null)
        {
            return null;
        }

        string s = raw.Trim();
        if (s.Length is < 2 or > 8)
        {
            return null;
        }

        char first = '\0';
        int nonSpace = 0;
        bool different = false;
        foreach (char c in s)
        {
            if (c is < ' ' or > '~')
            {
                return null;
            }

            if (c == ' ')
            {
                continue;
            }

            if (nonSpace++ == 0)
            {
                first = c;
            }
            else if (c != first)
            {
                different = true;
            }
        }

        return nonSpace >= 2 && different && s.Any(char.IsLetterOrDigit) ? s : null;
    }
}
