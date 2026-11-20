// SPDX-License-Identifier: GPL-3.0-or-later
using System.Reflection;
using System.Text.Json;
using System.Text.RegularExpressions;
using ZeeSDR.Shell.Help;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

/// <summary>
/// Source lints (5a P5): no English reaches the UI outside the help pack. The allowlist
/// (<c>Fixtures/l10n-allowlist.txt</c>) lists <c>file:attribute:value</c> triples, so additions are reviewed.
/// </summary>
[TestClass]
public partial class LocalisationLintTests
{
    private static readonly string[] XamlAttributes =
    [
        "Text", "Content", "Header", "PlaceholderText", "Description", "Title", "ToolTipService.ToolTip", "AutomationProperties.Name",
        "AutomationProperties.HelpText", "PrimaryButtonText", "SecondaryButtonText", "CloseButtonText", "OnContent", "OffContent", "AccessKey",
    ];

    private static string AppSrc => Path.Combine(TestPaths.RepoRoot, "app", "src", "ZeeSDR.App");

    private static IEnumerable<string> Files(string pattern) =>
        Directory.EnumerateFiles(AppSrc, pattern, SearchOption.AllDirectories)
            .Where(f => !f.Contains($"{Path.DirectorySeparatorChar}obj{Path.DirectorySeparatorChar}", StringComparison.Ordinal)
                && !f.Contains($"{Path.DirectorySeparatorChar}bin{Path.DirectorySeparatorChar}", StringComparison.Ordinal))
            .OrderBy(f => f, StringComparer.Ordinal);

    private static string Rel(string file) => Path.GetRelativePath(AppSrc, file).Replace('\\', '/');

    private static int LineOf(string text, int index)
    {
        int line = 1;
        for (int i = 0; i < index && i < text.Length; i++)
        {
            if (text[i] == '\n')
            {
                line++;
            }
        }

        return line;
    }

    private static HashSet<string> Allowlist()
    {
        string path = Path.Combine(AppContext.BaseDirectory, "Fixtures", "l10n-allowlist.txt");
        var set = new HashSet<string>(StringComparer.Ordinal);
        foreach (string raw in File.ReadAllLines(path))
        {
            string line = raw.Trim();
            if (line.Length > 0 && !line.StartsWith('#'))
            {
                set.Add(line);
            }
        }

        return set;
    }

    [GeneratedRegex(@"(?<![\w.])(?<attr>Text|Content|Header|PlaceholderText|Description|Title|ToolTipService\.ToolTip|AutomationProperties\.Name|AutomationProperties\.HelpText|PrimaryButtonText|SecondaryButtonText|CloseButtonText|OnContent|OffContent|AccessKey)\s*=\s*""(?<v>[^""]*)""")]
    private static partial Regex XamlAttr();

    [GeneratedRegex(@"&#x[0-9A-Fa-f]+;")]
    private static partial Regex Entity();

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void XamlHasNoLiteralText()
    {
        HashSet<string> allow = Allowlist();
        var hits = new List<string>();
        foreach (string file in Files("*.xaml"))
        {
            string text = File.ReadAllText(file);
            foreach (Match m in XamlAttr().Matches(text))
            {
                string v = m.Groups["v"].Value;
                string probe = Entity().Replace(v, "");
                if (v.StartsWith('{') || !probe.Any(char.IsLetter))
                {
                    continue;
                }

                if (!allow.Contains($"{Rel(file)}:{m.Groups["attr"].Value}:{v}"))
                {
                    hits.Add($"{Rel(file)}({LineOf(text, m.Index)}): {m.Groups["attr"].Value}=\"{v}\"");
                }
            }
        }

        Assert.IsEmpty(hits, "literal text in XAML:\n" + string.Join("\n", hits));
    }

    [GeneratedRegex(@"\.(?<m>Text|Content|Header|PlaceholderText|Title|Description|PrimaryButtonText|SecondaryButtonText|CloseButtonText)\s*=\s*\$?""(?<v>[^""\r\n]*)""")]
    private static partial Regex CodeProperty();

    [GeneratedRegex(@"(?<m>SetName|ToolTipService\.SetToolTip)\([^,\r\n]+,\s*\$?""(?<v>[^""\r\n]*)""")]
    private static partial Regex CodeCall();

    [GeneratedRegex(@"\bnew\s+\w+\s*\{[^}\r\n]*\b(?<m>Text|Content|Header|PlaceholderText|Title|Description)\s*=\s*\$?""(?<v>[^""\r\n]*)""")]
    private static partial Regex CodeInitializer();

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void CodeHasNoLiteralUiText()
    {
        HashSet<string> allow = Allowlist();
        var hits = new List<string>();
        foreach (string file in Files("*.cs"))
        {
            string text = File.ReadAllText(file);
            foreach (Regex re in new[] { CodeProperty(), CodeCall(), CodeInitializer() })
            {
                foreach (Match m in re.Matches(text))
                {
                    string v = m.Groups["v"].Value;
                    if (!v.Any(char.IsLetter))
                    {
                        continue;
                    }

                    if (!allow.Contains($"{Rel(file)}:{m.Groups["m"].Value}:{v}"))
                    {
                        hits.Add($"{Rel(file)}({LineOf(text, m.Index)}): {m.Groups["m"].Value} \"{v}\"");
                    }
                }
            }
        }

        Assert.IsEmpty(hits, "literal UI text in code:\n" + string.Join("\n", hits));
    }

    [GeneratedRegex(@"\{loc:S\s+(?:Key\s*=\s*)?(?<k>[^\s}]+)\s*\}")]
    private static partial Regex LocKey();

    private static IEnumerable<(string Name, string Value)> Consts(Type t) =>
        t.GetFields(BindingFlags.Public | BindingFlags.Static)
            .Where(f => f.IsLiteral && f.FieldType == typeof(string))
            .Select(f => (f.Name, (string)f.GetRawConstantValue()!));

    private static (HashSet<string> Text, HashSet<string> Lines) PackKeys()
    {
        string json = File.ReadAllText(Path.Combine(TestPaths.RepoRoot, "app", "src", "ZeeSDR.Shell", "Help", "help.en-US.json"));
        using var doc = JsonDocument.Parse(json);
        HashSet<string> Names(string section) =>
            doc.RootElement.TryGetProperty(section, out JsonElement e) ? e.EnumerateObject().Select(p => p.Name).ToHashSet(StringComparer.Ordinal) : [];
        return (Names("text"), Names("lines"));
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void XamlKeysExist()
    {
        (HashSet<string> text, HashSet<string> lines) = PackKeys();
        var problems = new List<string>();
        foreach (string file in Files("*.xaml"))
        {
            string src = File.ReadAllText(file);
            foreach (Match m in LocKey().Matches(src))
            {
                if (!text.Contains(m.Groups["k"].Value))
                {
                    problems.Add($"{Rel(file)}({LineOf(src, m.Index)}): {{loc:S}} key '{m.Groups["k"].Value}' is not in the pack");
                }
            }
        }

        var constants = new HashSet<string>(StringComparer.Ordinal);
        foreach ((string name, string key) in Consts(typeof(HelpKeys)).Where(c => c.Name != nameof(HelpKeys.DynamicPrefixes)))
        {
            constants.Add(key);
            bool isLines = name.EndsWith("Steps", StringComparison.Ordinal);
            if (!(isLines ? lines : text).Contains(key))
            {
                problems.Add($"HelpKeys.{name} = '{key}' is not in the pack's {(isLines ? "lines" : "text")}");
            }
        }

        foreach (string key in text.Concat(lines))
        {
            if (!constants.Contains(key) && !HelpKeys.DynamicPrefixes.Any(p => key.StartsWith(p, StringComparison.Ordinal)))
            {
                problems.Add($"pack key '{key}' has no HelpKeys constant and no DynamicPrefixes entry (dead key)");
            }
        }

        Assert.IsEmpty(problems, string.Join("\n", problems));
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void PackTemplatesUseKnownTokens()
    {
        HelpPack pack = HelpPack.Embedded;
        var problems = new List<string>();
        foreach ((string name, string key) in Consts(typeof(HelpKeys)).Where(c => !c.Name.EndsWith("Steps", StringComparison.Ordinal) && c.Name != nameof(HelpKeys.DynamicPrefixes)))
        {
            IReadOnlySet<string> used = TextTemplate.Tokens(pack.Text(key));
            IReadOnlySet<string> known = HelpKeys.Tokens(key);
            if (!used.SetEquals(known))
            {
                problems.Add($"{name} ({key}): pack uses {{{string.Join(",", used.Order())}}}, HelpKeys.Tokens says {{{string.Join(",", known.Order())}}}");
            }
        }

        Assert.IsEmpty(problems, string.Join("\n", problems));
    }

    [GeneratedRegex(@"<(?<t>Border|Grid|StackPanel)\b[^>]*\bTapped\s*=")]
    private static partial Regex XamlTapped();

    [GeneratedRegex(@"\b(?<v>\w+)\.Tapped\s*\+=")]
    private static partial Regex CodeTapped();

    /// <summary>Clickable rows are Buttons or list items, never a Border, Grid or StackPanel with a Tapped handler (5a P7: keyboard and Narrator reach them).</summary>
    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void NoTappedHandlersOnPanels()
    {
        var hits = new List<string>();
        foreach (string file in Files("*.xaml"))
        {
            string src = File.ReadAllText(file);
            hits.AddRange(XamlTapped().Matches(src).Select(m => $"{Rel(file)}({LineOf(src, m.Index)}): Tapped on {m.Groups["t"].Value}"));
        }

        foreach (string file in Files("*.cs"))
        {
            string src = File.ReadAllText(file);
            foreach (Match m in CodeTapped().Matches(src))
            {
                string v = Regex.Escape(m.Groups["v"].Value);
                if (Regex.IsMatch(src, $@"\b(Border|Grid|StackPanel)\s+{v}\b|\bvar\s+{v}\s*=\s*new\s+(Border|Grid|StackPanel)\b"))
                {
                    hits.Add($"{Rel(file)}({LineOf(src, m.Index)}): Tapped on a panel '{m.Groups["v"].Value}'");
                }
            }
        }

        Assert.IsEmpty(hits, string.Join("\n", hits));
    }
}
