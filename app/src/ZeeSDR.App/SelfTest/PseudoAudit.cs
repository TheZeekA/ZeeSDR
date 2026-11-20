// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.RegularExpressions;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Automation.Peers;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using ZeeSDR.Shell.Help;

namespace ZeeSDR.App.SelfTest;

/// <summary>
/// The pseudo-locale audit of 5a P10, run under <c>--ui-language qps-ploc</c>: every word of UI text on screen must be a
/// pseudo segment (<c>［...］</c>), so a string that is hard-coded, concatenated from pieces or never translated stands out.
/// It checks the text of visible TextBlocks, the hint of text boxes, and the Narrator name of every tab stop. Text that
/// is data, not interface (preset, band, station and bookmark names, what a decoder printed, file paths) is exempt by the
/// automation id of the element or of an ancestor, listed in <c>pseudo-audit-allowlist.txt</c> with the reason. Pure
/// reading. UI thread only.
/// </summary>
public static partial class PseudoAudit
{
    // What is not a word of ours: brand names, URLs.
    [GeneratedRegex(@"https?://\S+|ZeeSDR|SDR\+\+|RTL-SDR|Zadig|WinUI|GitHub|rtl_tcp", RegexOptions.CultureInvariant)]
    private static partial Regex Brand();

    [GeneratedRegex(@"[A-Za-z]{4,}", RegexOptions.CultureInvariant)]
    private static partial Regex Word();

    /// <summary>The allowed automation ids from the file's lines (<c>id  # reason</c>); blank lines and <c>#</c> lines are skipped.</summary>
    public static HashSet<string> ParseAllowlist(IEnumerable<string> lines)
    {
        var set = new HashSet<string>(StringComparer.Ordinal);
        foreach (string raw in lines)
        {
            string line = raw.Split('#')[0].Trim();
            if (line.Length > 0)
            {
                set.Add(line);
            }
        }

        return set;
    }

    /// <summary>True when <paramref name="s"/> has a word that is not inside a pseudo segment.</summary>
    internal static bool IsPlainEnglish(string? s)
    {
        if (string.IsNullOrWhiteSpace(s) || PseudoLocale.IsSegment(s.Trim()))
        {
            return false;
        }

        return Word().IsMatch(Brand().Replace(s, ""));
    }

    public static IReadOnlyList<string> RunAll(UIElement? root, XamlRoot xamlRoot, ISet<string> allow)
    {
        ArgumentNullException.ThrowIfNull(xamlRoot);
        ArgumentNullException.ThrowIfNull(allow);
        var found = new List<string>();
        if (root is not null)
        {
            Walk(root, allow, found);
        }

        foreach (Microsoft.UI.Xaml.Controls.Primitives.Popup p in VisualTreeHelper.GetOpenPopupsForXamlRoot(xamlRoot))
        {
            if (p.Child is { } child)
            {
                Walk(child, allow, found);
            }
        }

        return found;
    }

    private static void Walk(DependencyObject node, ISet<string> allow, List<string> found)
    {
        if (node is UIElement { Visibility: not Visibility.Visible } || node is FrameworkElement { Opacity: 0 })
        {
            return;
        }

        switch (node)
        {
            case TextBlock { ActualWidth: > 1.5, ActualHeight: > 1.5 } t when IsPlainEnglish(t.Text) && !Exempt(t, allow):
                found.Add($"{Where(t)}: text \"{Short(t.Text)}\"");
                break;
            case TextBox { Text.Length: 0 } box when IsPlainEnglish(box.PlaceholderText) && !Exempt(box, allow):
                found.Add($"{Where(box)}: hint \"{Short(box.PlaceholderText)}\"");
                break;
            case Control { IsTabStop: true, IsEnabled: true, ActualWidth: > 0 } c when AutomationProperties.GetAccessibilityView(c) != AccessibilityView.Raw:
                string name = FrameworkElementAutomationPeer.CreatePeerForElement(c)?.GetName() ?? "";
                if (IsPlainEnglish(name) && !Exempt(c, allow))
                {
                    found.Add($"{Where(c)}: name \"{Short(name)}\"");
                }

                break;
        }

        int n = VisualTreeHelper.GetChildrenCount(node);
        for (int i = 0; i < n; i++)
        {
            Walk(VisualTreeHelper.GetChild(node, i), allow, found);
        }
    }

    private static bool Exempt(DependencyObject d, ISet<string> allow)
    {
        for (DependencyObject? p = d; p is not null; p = VisualTreeHelper.GetParent(p))
        {
            if (p is FrameworkElement fe && AutomationProperties.GetAutomationId(fe) is { Length: > 0 } id && Allowed(allow, id))
            {
                return true;
            }
        }

        return false;
    }

    /// <summary>An id is allowed when listed, or when it starts with a listed entry that ends in <c>*</c> (a family of ids such as <c>DecoderCard:*</c>).</summary>
    private static bool Allowed(ISet<string> allow, string id) =>
        allow.Contains(id) || allow.Any(a => a.EndsWith('*') && id.StartsWith(a[..^1], StringComparison.Ordinal));

    private static string Short(string? s)
    {
        s ??= "";
        return s.Length > 50 ? s[..50] + "..." : s;
    }

    /// <summary>The element's type and the ids of its nearest ancestors, so an offender can be found (and, if it is data, allowlisted).</summary>
    private static string Where(DependencyObject d)
    {
        var chain = new List<string>();
        for (DependencyObject? p = d; p is not null && chain.Count < 3; p = VisualTreeHelper.GetParent(p))
        {
            if (p is FrameworkElement fe && AutomationProperties.GetAutomationId(fe) is { Length: > 0 } id)
            {
                chain.Add(id);
            }
        }

        return d.GetType().Name + (chain.Count > 0 ? " [" + string.Join(" < ", chain) + "]" : "");
    }
}
