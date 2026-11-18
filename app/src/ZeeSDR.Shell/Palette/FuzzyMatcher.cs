// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text;

namespace ZeeSDR.Shell.Palette;

/// <summary>A query split into lower-case, diacritic-free tokens, ready to score many texts.</summary>
public sealed class FuzzyQuery
{
    internal FuzzyQuery(string[] tokens, string whole)
    {
        Tokens = tokens;
        Whole = whole;
    }

    internal string[] Tokens { get; }

    /// <summary>The tokens joined by single spaces (for the whole-query bonuses).</summary>
    internal string Whole { get; }

    public bool IsEmpty => Tokens.Length == 0;
}

/// <summary>
/// Subsequence scoring for the command palette. Case- and diacritic-insensitive. Every whitespace-separated query token
/// must match as a subsequence of the text. A token scores its best alignment: +10 per matched character, +15 at a word
/// start, +8 per character that continues a run, -1 per skipped character between matches (at most -20 per token). The
/// total gets +50 when the query equals the text and +25 when the text starts with the query.
/// </summary>
public static class FuzzyMatcher
{
    private const int MaxQueryLength = 128;
    private const int MaxTokens = 8;
    private const int MaxTextLength = 512;
    private const int PerChar = 10, WordStart = 15, Run = 8, MaxSkipPenalty = 20, EqualBonus = 50, PrefixBonus = 25;

    /// <summary>The score of <paramref name="text"/> for <paramref name="query"/>, or null when it does not match. <paramref name="wordPrefix"/> requires every token to appear as one run that starts a word (a word prefix).</summary>
    public static int? Score(string query, string text, bool wholeQueryBonuses = true, bool wordPrefix = false) =>
        Score(Prepare(query), text, wholeQueryBonuses, wordPrefix);

    /// <summary>Splits and normalises a query once.</summary>
    public static FuzzyQuery Prepare(string query)
    {
        ArgumentNullException.ThrowIfNull(query);
        if (query.Length > MaxQueryLength)
        {
            query = Cut(query, MaxQueryLength);
        }

        string n = Normalize(query);
        string[] tokens = n.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries);
        if (tokens.Length > MaxTokens)
        {
            tokens = tokens[..MaxTokens];
        }

        for (int i = 0; i < tokens.Length; i++)
        {
            tokens[i] = tokens[i].ToLowerInvariant();
        }

        return new FuzzyQuery(tokens, string.Join(' ', tokens));
    }

    /// <summary>The score of <paramref name="text"/> for a prepared query, or null when it does not match. An empty query matches with 0.</summary>
    public static int? Score(FuzzyQuery query, string text, bool wholeQueryBonuses = true, bool wordPrefix = false)
    {
        ArgumentNullException.ThrowIfNull(query);
        ArgumentNullException.ThrowIfNull(text);
        if (query.IsEmpty)
        {
            return 0;
        }

        if (text.Length > MaxTextLength)
        {
            text = Cut(text, MaxTextLength);
        }

        string t = Normalize(text);
        int total = 0;
        foreach (string token in query.Tokens)
        {
            int? s = ScoreToken(token, t, wordPrefix);
            if (s is null)
            {
                return null;
            }

            total += s.Value;
        }

        if (wholeQueryBonuses)
        {
            if (string.Equals(query.Whole, t, StringComparison.OrdinalIgnoreCase))
            {
                total += EqualBonus;
            }

            if (t.StartsWith(query.Whole, StringComparison.OrdinalIgnoreCase))
            {
                total += PrefixBonus;
            }
        }

        return total;
    }

    /// <summary>Removes diacritics (case is kept: the word-start rule needs it). ASCII text is returned as is.</summary>
    internal static string Normalize(string s)
    {
        bool ascii = true;
        foreach (char c in s)
        {
            if (c >= 128)
            {
                ascii = false;
                break;
            }
        }

        if (ascii)
        {
            return s;
        }

        string d;
        try
        {
            d = s.Normalize(NormalizationForm.FormD);
        }
        catch (ArgumentException)
        {
            d = Sanitize(s).Normalize(NormalizationForm.FormD); // a lone surrogate
        }

        var sb = new StringBuilder(d.Length);
        foreach (char c in d)
        {
            if (CharUnicodeInfo.GetUnicodeCategory(c) != UnicodeCategory.NonSpacingMark)
            {
                sb.Append(c);
            }
        }

        return sb.ToString();
    }

    /// <summary>The first <paramref name="max"/> chars of <paramref name="s"/>, never ending in half of a surrogate pair.</summary>
    internal static string Cut(string s, int max)
    {
        if (s.Length <= max)
        {
            return s;
        }

        if (max > 0 && char.IsHighSurrogate(s[max - 1]))
        {
            max--;
        }

        return s[..max];
    }

    /// <summary>Replaces every lone surrogate with U+FFFD (so the text can be normalised and sent as UTF-8).</summary>
    internal static string Sanitize(string s)
    {
        StringBuilder? sb = null;
        for (int i = 0; i < s.Length; i++)
        {
            char c = s[i];
            bool bad = char.IsHighSurrogate(c) ? i + 1 >= s.Length || !char.IsLowSurrogate(s[i + 1]) : char.IsLowSurrogate(c) && (i == 0 || !char.IsHighSurrogate(s[i - 1]));
            if (bad)
            {
                sb ??= new StringBuilder(s, 0, i, s.Length);
                sb.Append('\uFFFD');
            }
            else
            {
                sb?.Append(c);
            }
        }

        return sb?.ToString() ?? s;
    }
    private static int? ScoreToken(string token, string text, bool wordPrefix)
    {
        int? best = null;
        char first = token[0];
        for (int start = 0; start < text.Length; start++)
        {
            if (char.ToLowerInvariant(text[start]) != first || (wordPrefix && !IsWordStart(text, start)))
            {
                continue;
            }

            int? s = Align(token, text, start, wordPrefix);
            if (s is null)
            {
                if (wordPrefix)
                {
                    continue; // a later start may still match as a whole word
                }

                break; // greedy from an earlier start failed, so every later start fails too
            }

            if (best is null || s > best)
            {
                best = s;
            }
        }

        return best;
    }

    private static int? Align(string token, string text, int start, bool wordPrefix)
    {
        int score = 0;
        int skipped = 0;
        int prev = -1;
        int pos = start;
        foreach (char c in token)
        {
            while (pos < text.Length && char.ToLowerInvariant(text[pos]) != c)
            {
                pos++;
            }

            if (pos >= text.Length || (wordPrefix && prev >= 0 && pos != prev + 1))
            {
                return null;
            }

            score += PerChar;
            if (IsWordStart(text, pos))
            {
                score += WordStart;
            }

            if (prev >= 0)
            {
                if (pos == prev + 1)
                {
                    score += Run;
                }
                else
                {
                    skipped += pos - prev - 1;
                }
            }

            prev = pos;
            pos++;
        }

        return score - Math.Min(skipped, MaxSkipPenalty);
    }

    private static bool IsWordStart(string text, int i)
    {
        if (i == 0)
        {
            return true;
        }

        char p = text[i - 1];
        return p is ' ' or '.' or '/' or '-' or '_' || (char.IsLower(p) && char.IsUpper(text[i]));
    }
}
