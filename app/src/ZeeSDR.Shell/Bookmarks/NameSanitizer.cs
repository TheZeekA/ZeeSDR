// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text;

namespace ZeeSDR.Shell.Bookmarks;

/// <summary>
/// Cleans untrusted names and notes (imported lists, starter lists): control characters (U+0000–U+001F, U+007F) and
/// bidi controls (U+200E/F, U+202A–U+202E, U+2066–U+2069) are removed, unpaired surrogates become U+FFFD, the result
/// is trimmed and clipped without splitting a surrogate pair.
/// </summary>
public static class NameSanitizer
{
    /// <summary>The longest name kept (UTF-16 units).</summary>
    public const int MaxNameLength = 200;

    /// <summary>The longest notes kept (UTF-16 units).</summary>
    public const int MaxNotesLength = 500;

    public static string Clean(string? s, int max = MaxNameLength)
    {
        ArgumentOutOfRangeException.ThrowIfLessThan(max, 1);
        if (string.IsNullOrEmpty(s))
        {
            return "";
        }

        var sb = new StringBuilder(Math.Min(s.Length, max + 16));
        for (int i = 0; i < s.Length; i++)
        {
            char c = s[i];
            if (char.IsHighSurrogate(c))
            {
                if (i + 1 < s.Length && char.IsLowSurrogate(s[i + 1]))
                {
                    sb.Append(c).Append(s[i + 1]);
                    i++;
                }
                else
                {
                    sb.Append('�');
                }

                continue;
            }

            if (char.IsLowSurrogate(c))
            {
                sb.Append('�');
                continue;
            }

            if (!Removed(c))
            {
                sb.Append(c);
            }
        }

        string t = sb.ToString().Trim();
        if (t.Length <= max)
        {
            return t;
        }

        return (char.IsHighSurrogate(t[max - 1]) ? t[..(max - 1)] : t[..max]).TrimEnd();
    }

    private static bool Removed(char c) =>
        c <= '\u001F' || c == '\u007F' || c is '‎' or '‏' || c is >= '‪' and <= '‮' || c is >= '⁦' and <= '⁩';
}
