// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text;

namespace ZeeSDR.Shell.Settings;

/// <summary>
/// The rules for an ABI 3 folder setting, the same list as the engine's <c>zeesdr::folderPathProblem</c>
/// (docs/module-porting.md, "Folder settings"), checked in the same order on the UTF-8 bytes, so the shell refuses
/// exactly what the engine would and says why before anything is sent. <c>""</c> is accepted and means "unset" (the
/// module's default folder).
/// </summary>
public static class FolderPath
{
    /// <summary>The longest folder path, in UTF-8 bytes.</summary>
    public const int MaxBytes = 1024;

    private static readonly UTF8Encoding StrictUtf8 = new(false, true);

    /// <summary>Why <paramref name="path"/> can't be a folder setting, in words ("it contains a NUL character"), or null.</summary>
    public static string? Problem(string? path)
    {
        if (string.IsNullOrEmpty(path))
        {
            return null; // unset: the module uses its default folder
        }

        byte[] b;
        try
        {
            b = StrictUtf8.GetBytes(path);
        }
        catch (EncoderFallbackException)
        {
            return "it is not valid UTF-8";
        }

        if (b.Length > MaxBytes)
        {
            return "it is longer than 1024 bytes";
        }

        for (int i = 0; i < b.Length; i++)
        {
            byte c = b[i];
            if (c < 0x20)
            {
                return c == 0 ? "it contains a NUL character" : "it contains a control character";
            }

            if (c is (byte)'<' or (byte)'>' or (byte)'"' or (byte)'|' or (byte)'?' or (byte)'*')
            {
                return "it contains the character " + (char)c;
            }

            if (c == ':' && i != 1)
            {
                return "it contains ':' after the drive letter";
            }
        }

        // ^[A-Za-z]:\ -- a local drive path. UNC (\\server\share) and \\?\ paths are refused in 3a (ruling I3).
        if (b.Length < 3 || !char.IsAsciiLetter((char)b[0]) || b[1] != ':' || b[2] != '\\')
        {
            return "it is not a full path on a drive, such as C:\\Recordings";
        }

        foreach (string seg in path[3..].Split('\\', '/'))
        {
            if (seg.Length == 0)
            {
                continue; // "C:\a\\b" and a trailing separator: Windows ignores them
            }

            if (seg == "..")
            {
                return "it contains a \"..\" segment";
            }

            if (seg[^1] is ' ' or '.')
            {
                return "a folder name in it ends with a space or a dot";
            }

            // Reserved device names, also with an extension ("NUL.txt") or spaces before it ("NUL .txt"), compared
            // without case (ASCII letters only: Windows doesn't fold other letters here).
            int dot = seg.IndexOf('.', StringComparison.Ordinal);
            string name = (dot < 0 ? seg : seg[..dot]).TrimEnd(' ');
            string upper = AsciiUpper(name);
            bool numbered = upper.Length == 4 && (upper.StartsWith("COM", StringComparison.Ordinal) || upper.StartsWith("LPT", StringComparison.Ordinal))
                && upper[3] is >= '1' and <= '9';
            if (upper is "CON" or "PRN" or "AUX" or "NUL" or "CONIN$" or "CONOUT$" || numbered)
            {
                return "it contains the reserved Windows name " + name;
            }
        }

        return null;
    }

    /// <summary>
    /// A typed or pasted folder as it is checked and sent: trimmed, and one pair of surrounding double quotes taken off
    /// (Explorer's "Copy as path" adds them), trimmed again.
    /// </summary>
    public static string Clean(string? raw)
    {
        string s = (raw ?? "").Trim();
        if (s.Length >= 2 && s[0] == '"' && s[^1] == '"')
        {
            s = s[1..^1].Trim();
        }

        return s;
    }

    private static string AsciiUpper(string s) => string.Create(s.Length, s, static (span, src) =>
    {
        for (int i = 0; i < src.Length; i++)
        {
            span[i] = char.IsAsciiLetterLower(src[i]) ? (char)(src[i] - 32) : src[i];
        }
    });

    /// <summary>A plain sentence for a refused folder (<paramref name="problem"/> from <see cref="Problem"/>).</summary>
    public static string Sentence(string problem) =>
        $"ZeeSDR can't use that folder: {problem}. Type a full folder path on a drive, such as C:\\Recordings, or choose Browse….";
}
