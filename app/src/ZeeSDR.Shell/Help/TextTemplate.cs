// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text;
using System.Text.RegularExpressions;

namespace ZeeSDR.Shell.Help;

/// <summary>
/// Fills <c>{name}</c> tokens of a help-pack template in one pass (a substituted value is never expanded again). In
/// <see cref="Strict"/> mode (tests, Debug self-test runs) a token without a value, or a value without a token, throws.
/// </summary>
public static partial class TextTemplate
{
    /// <summary>When true, a missing or unused token throws <see cref="InvalidOperationException"/>; otherwise a missing token stays visible.</summary>
    public static bool Strict { get; set; }

    [GeneratedRegex(@"\{([A-Za-z][A-Za-z0-9_]*)\}", RegexOptions.CultureInvariant)]
    private static partial Regex TokenPattern();

    /// <summary>The token names of a template.</summary>
    public static IReadOnlySet<string> Tokens(string template)
    {
        ArgumentNullException.ThrowIfNull(template);
        var set = new HashSet<string>(StringComparer.Ordinal);
        foreach (Match m in TokenPattern().Matches(template))
        {
            set.Add(m.Groups[1].Value);
        }

        return set;
    }

    /// <summary>
    /// Substitutes the tokens. Pseudo-locale brackets in a value are removed, so a pseudo template holding a plain value
    /// is still one pseudo segment.
    /// </summary>
    public static string Fill(string template, params (string Name, string Value)[] args)
    {
        ArgumentNullException.ThrowIfNull(template);
        ArgumentNullException.ThrowIfNull(args);
        var used = new HashSet<string>(StringComparer.Ordinal);
        var sb = new StringBuilder(template.Length + 32);
        int last = 0;
        foreach (Match m in TokenPattern().Matches(template))
        {
            sb.Append(template, last, m.Index - last);
            last = m.Index + m.Length;
            string name = m.Groups[1].Value;
            string? value = null;
            foreach ((string n, string v) in args)
            {
                if (string.Equals(n, name, StringComparison.Ordinal))
                {
                    value = v;
                    break;
                }
            }

            if (value is null)
            {
                if (Strict)
                {
                    throw new InvalidOperationException($"The template \"{template}\" needs a value for {{{name}}}.");
                }

                sb.Append(m.Value);
                continue;
            }

            used.Add(name);
            sb.Append(PseudoLocale.StripBrackets(value));
        }

        sb.Append(template, last, template.Length - last);
        if (Strict)
        {
            foreach ((string n, _) in args)
            {
                if (!used.Contains(n))
                {
                    throw new InvalidOperationException($"The template \"{template}\" has no {{{n}}} token.");
                }
            }
        }

        return sb.ToString();
    }
}
