// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.RegularExpressions;
using System.Xml.Linq;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

/// <summary>Source lints for the brand theme (5a P8): the colours come from Brand.xaml and the system, the sizes from its resources.</summary>
[TestClass]
public partial class BrandThemeTests
{
    private static readonly XNamespace Presentation = "http://schemas.microsoft.com/winfx/2006/xaml/presentation";
    private static readonly XNamespace X = "http://schemas.microsoft.com/winfx/2006/xaml";

    private static string AppSrc => Path.Combine(TestPaths.RepoRoot, "app", "src", "ZeeSDR.App");

    private static IEnumerable<string> Files(string pattern) =>
        Directory.EnumerateFiles(AppSrc, pattern, SearchOption.AllDirectories)
            .Where(f => !f.Contains($"{Path.DirectorySeparatorChar}obj{Path.DirectorySeparatorChar}", StringComparison.Ordinal)
                && !f.Contains($"{Path.DirectorySeparatorChar}bin{Path.DirectorySeparatorChar}", StringComparison.Ordinal))
            .OrderBy(f => f, StringComparer.Ordinal);

    private static string Rel(string file) => Path.GetRelativePath(AppSrc, file).Replace(Path.DirectorySeparatorChar, '/');

    private static XElement Dictionary(string key)
    {
        XDocument doc = XDocument.Load(Path.Combine(AppSrc, "Themes", "Brand.xaml"));
        return doc.Descendants(Presentation + "ResourceDictionary").Single(e => (string?)e.Attribute(X + "Key") == key);
    }

    private static Dictionary<string, XElement> Brushes(string theme) =>
        Dictionary(theme).Elements().Where(e => ((string?)e.Attribute(X + "Key"))?.StartsWith("Zs", StringComparison.Ordinal) == true)
            .ToDictionary(e => (string)e.Attribute(X + "Key")!, e => e, StringComparer.Ordinal);

    [TestMethod]
    public void HighContrastDefinesEveryThemedKey()
    {
        string[] dark = [.. Brushes("Default").Keys.Order(StringComparer.Ordinal)];
        CollectionAssert.AreEqual(dark, Brushes("Light").Keys.Order(StringComparer.Ordinal).ToArray(), "Light");
        CollectionAssert.AreEqual(dark, Brushes("HighContrast").Keys.Order(StringComparer.Ordinal).ToArray(), "HighContrast");
        Assert.IsNotEmpty(dark);
        foreach ((string key, XElement e) in Brushes("HighContrast"))
        {
            string color = (string?)e.Attribute("Color") ?? "";
            Assert.IsTrue(SystemColorRef().IsMatch(color), $"{key}: \"{color}\" is not a ThemeResource SystemColor reference");
        }
    }

    [GeneratedRegex(@"^\{ThemeResource SystemColor\w+Color\}$")]
    private static partial Regex SystemColorRef();

    [TestMethod]
    public void EveryBrandBrushUseIsAThemeResource()
    {
        var hits = new List<string>();
        foreach (string file in Files("*.xaml"))
        {
            hits.AddRange(StaticBrush().Matches(File.ReadAllText(file)).Select(m => $"{Rel(file)}: {m.Value}"));
        }

        Assert.IsEmpty(hits, "a themed brush needs ThemeResource, or it ignores the theme and high contrast: " + string.Join("; ", hits));
    }

    [GeneratedRegex(@"\{StaticResource Zs\w+Brush\}")]
    private static partial Regex StaticBrush();

    private static readonly string[] ColourAllowlist =
    [
        "Themes/Brand.xaml",
        "Controls/HelpIllustrations.cs",   // the help pictures draw the brand's own scene
        "Views/AboutDialog.xaml.cs",       // the wordmark's tagline in dark and light, used only when not in high contrast
        "Controls/SettingTemplates.xaml.cs", // parses a colour setting's value
        "Views/ReceiversBar.cs",           // a receiver's identity colour (the rows tell the receivers apart; the name is always there too)
        "Views/BookmarksSection.xaml.cs",  // the default colour of a new bookmark list (data, shown beside its name)
        "Controls/SettingRow.xaml.cs",     // the revealed-row flash: an alpha tint of the brand cyan, or of the system Highlight
        "Services/ContrastWatcher.cs",     // parses and formats the system's colours
    ];

    [GeneratedRegex(@"#[0-9A-Fa-f]{6,8}\b|Color\.FromArgb\(")]
    private static partial Regex Literal();

    [TestMethod]
    public void NoHardCodedColoursOutsideBrand()
    {
        var hits = new List<string>();
        foreach (string file in Files("*.xaml").Concat(Files("*.cs")))
        {
            string rel = Rel(file);
            if (ColourAllowlist.Contains(rel, StringComparer.Ordinal))
            {
                continue;
            }

            string text = File.ReadAllText(file);
            foreach (Match m in Literal().Matches(text))
            {
                int line = text.Take(m.Index).Count(ch => ch == '\n') + 1;
                hits.Add($"{rel}({line}): {m.Value}");
            }
        }

        Assert.IsEmpty(hits, "colours come from Brand.xaml or the system: " + string.Join("; ", hits));
    }

    [GeneratedRegex(@"<(?<tag>[A-Za-z:.]+)\b[^>]*?\sFontSize=""[0-9]")]
    private static partial Regex XamlFontSize();

    [GeneratedRegex(@"FontSize\s*=\s*[0-9]")]
    private static partial Regex CodeFontSize();

    [TestMethod]
    public void NoLiteralFontSize()
    {
        var hits = new List<string>();
        foreach (string file in Files("*.xaml").Where(f => !Rel(f).StartsWith("Themes/", StringComparison.Ordinal)))
        {
            string text = File.ReadAllText(file);
            foreach (Match m in XamlFontSize().Matches(text))
            {
                if (m.Groups["tag"].Value != "FontIcon") // an icon glyph's size is not text
                {
                    hits.Add($"{Rel(file)}: <{m.Groups["tag"].Value} FontSize=\"...\">");
                }
            }
        }

        foreach (string file in Files("*.cs"))
        {
            string[] lines = File.ReadAllLines(file);
            for (int i = 0; i < lines.Length; i++)
            {
                if (CodeFontSize().IsMatch(lines[i]) && !lines[i].Contains("FontIcon", StringComparison.Ordinal))
                {
                    hits.Add($"{Rel(file)}({i + 1}): {lines[i].Trim()}");
                }
            }
        }

        Assert.IsEmpty(hits, "text sizes come from the Zs*FontSize resources (TextScale), so 200% text reaches them: " + string.Join("; ", hits));
    }

    [TestMethod]
    public void TypeSizeResourcesExist()
    {
        string[] keys = [.. XDocument.Load(Path.Combine(AppSrc, "Themes", "Brand.xaml")).Root!.Elements(X + "Double").Select(e => (string)e.Attribute(X + "Key")!)];
        foreach (string key in new[] { "ZsCaptionFontSize", "ZsSmallFontSize", "ZsBodyFontSize", "ZsSubtitleFontSize", "ZsTitleFontSize", "ZsDisplayFontSize" })
        {
            CollectionAssert.Contains(keys, key);
        }
    }
}
