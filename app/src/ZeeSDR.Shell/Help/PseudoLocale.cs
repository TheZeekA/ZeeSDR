// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text;
using System.Text.RegularExpressions;

namespace ZeeSDR.Shell.Help;

/// <summary>
/// The <c>qps-ploc</c> pseudo-locale (5a P10): accents the vowels and a few consonants, pads to 140% and wraps in
/// full-width brackets, so hard-coded, truncated and concatenated text shows up on screen. Tokens, URLs, line breaks and
/// the brand words stay as they are.
/// </summary>
public static partial class PseudoLocale
{
    public const string Tag = "qps-ploc";

    public const char Open = '［';
    public const char Close = '］';

    private const char Pad = '·';

    // Token, URL, or a brand word (ZeeSDR, SDR++, RTL-SDR, Zadig, WinUI, GitHub): kept byte-identical.
    [GeneratedRegex(@"\{[A-Za-z][A-Za-z0-9_]*\}|https?://\S+|ZeeSDR|SDR\+\+|RTL-SDR|Zadig|WinUI|GitHub", RegexOptions.CultureInvariant)]
    private static partial Regex KeepPattern();

    /// <summary>Whether <paramref name="s"/> already is a pseudo segment (starts with the open bracket, ends with the close).</summary>
    public static bool IsSegment(string s) => s.Length >= 2 && s[0] == Open && s[^1] == Close;

    /// <summary>Removes the segment brackets from a value that will be substituted into a template.</summary>
    internal static string StripBrackets(string s) =>
        s.Contains(Open, StringComparison.Ordinal) || s.Contains(Close, StringComparison.Ordinal)
            ? s.Replace(Open.ToString(), "", StringComparison.Ordinal).Replace(Close.ToString(), "", StringComparison.Ordinal)
            : s;

    public static string Transform(string s)
    {
        ArgumentNullException.ThrowIfNull(s);
        if (s.Length == 0)
        {
            return s;
        }

        var sb = new StringBuilder(s.Length * 2 + 4);
        sb.Append(Open);
        int last = 0;
        foreach (Match m in KeepPattern().Matches(s))
        {
            Accent(sb, s, last, m.Index);
            sb.Append(m.Value);
            last = m.Index + m.Length;
        }

        Accent(sb, s, last, s.Length);
        int target = Math.Max((int)Math.Ceiling(s.Length * 1.4), s.Length + 2);
        sb.Append(Pad, target - s.Length);
        sb.Append(Close);
        return sb.ToString();
    }

    private static void Accent(StringBuilder sb, string s, int from, int to)
    {
        for (int i = from; i < to; i++)
        {
            sb.Append(s[i] switch
            {
                'a' => 'á',
                'e' => 'é',
                'i' => 'í',
                'o' => 'ó',
                'u' => 'ú',
                'A' => 'Á',
                'E' => 'É',
                'I' => 'Í',
                'O' => 'Ó',
                'U' => 'Ú',
                'c' => 'ç',
                'n' => 'ñ',
                'y' => 'ý',
                's' => 'š',
                'z' => 'ž',
                char other => other,
            });
        }
    }
}
