// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Automation.Peers;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;

namespace ZeeSDR.App.SelfTest;

/// <summary>
/// The accessibility audit of 5a P8: walks what is on screen and lists the keyboard-reachable controls a screen reader
/// can't name. Every enabled, visible <see cref="Control"/> that is a tab stop needs a peer name that is not empty, not
/// its own automation id, not its type name and not a raw namespace; a control of the app's own that draws its focus
/// itself needs <c>UseSystemFocusVisuals</c>; and two such controls of one kind with the same name side by side in one
/// parent are ambiguous. Clickable panels (a Border or Grid with a Tapped handler) are caught by the source lint
/// (<c>LocalisationLintTests.NoTappedHandlersOnPanels</c>, ruling I6), not here. Pure reading. UI thread only.
/// </summary>
public static class A11yAudit
{
    /// <summary>One line per offender (<c>"id or type path: rule"</c>), empty when everything has a name.</summary>
    public static IReadOnlyList<string> Run(UIElement root)
    {
        ArgumentNullException.ThrowIfNull(root);
        var found = new List<string>();
        Walk(root, found);
        return found;
    }

    /// <summary>The window's content and every open popup (flyouts, menus, dialogs) of <paramref name="xamlRoot"/>.</summary>
    public static IReadOnlyList<string> RunAll(UIElement? root, XamlRoot xamlRoot)
    {
        ArgumentNullException.ThrowIfNull(xamlRoot);
        var found = new List<string>(root is null ? [] : Run(root));
        foreach (Microsoft.UI.Xaml.Controls.Primitives.Popup p in VisualTreeHelper.GetOpenPopupsForXamlRoot(xamlRoot))
        {
            if (p.Child is { } child)
            {
                Walk(child, found);
            }
        }

        return found;
    }

    private static void Walk(DependencyObject node, List<string> found)
    {
        if (node is UIElement { Visibility: not Visibility.Visible })
        {
            return;
        }

        if (node is FrameworkElement { Opacity: 0 })
        {
            return;
        }

        if (node is Control c && c.IsTabStop && c.IsEnabled && c.ActualWidth > 0 && c.ActualHeight > 0
            && AutomationProperties.GetAccessibilityView(c) != AccessibilityView.Raw)
        {
            Check(c, found);
        }

        var seen = new Dictionary<string, int>();
        int n = VisualTreeHelper.GetChildrenCount(node);
        for (int i = 0; i < n; i++)
        {
            DependencyObject child = VisualTreeHelper.GetChild(node, i);
            Walk(child, found);
            if (child is Control cc && cc.IsTabStop && cc.IsEnabled && cc.ActualWidth > 0 && cc.Visibility == Visibility.Visible
                && AutomationProperties.GetAccessibilityView(cc) != AccessibilityView.Raw
                && PeerName(cc) is { Length: > 0 } name)
            {
                string key = cc.GetType().Name + "|" + name;
                seen[key] = seen.GetValueOrDefault(key) + 1;
                if (seen[key] == 2)
                {
                    found.Add($"{Describe(cc)}: the name \"{name}\" is also the name of its neighbour (the same kind of control in the same place)");
                }
            }
        }
    }

    private static void Check(Control c, List<string> found)
    {
        string who = Describe(c);
        string name = PeerName(c);
        string id = AutomationProperties.GetAutomationId(c) ?? "";
        if (string.IsNullOrWhiteSpace(name))
        {
            found.Add($"{who}: no name");
        }
        else if (name == id || name == c.GetType().Name || name == c.GetType().FullName
            || name.StartsWith("Microsoft.", StringComparison.Ordinal) || name.StartsWith("ZeeSDR.", StringComparison.Ordinal))
        {
            found.Add($"{who}: the name \"{name}\" is the id or the type, not words");
        }

        if (c.GetType().Namespace?.StartsWith("ZeeSDR.", StringComparison.Ordinal) == true && !c.UseSystemFocusVisuals)
        {
            found.Add($"{who}: UseSystemFocusVisuals is off, so its focus is not drawn");
        }
    }

    private static string PeerName(Control c)
    {
        try
        {
            return FrameworkElementAutomationPeer.CreatePeerForElement(c)?.GetName() ?? "";
        }
#pragma warning disable CA1031 // A peer that throws has no name for a screen reader either.
        catch (Exception)
#pragma warning restore CA1031
        {
            return "";
        }
    }

    /// <summary>The id when there is one, else the type with the names of its first two ancestors, plus the first words of its content.</summary>
    internal static string Describe(Control c)
    {
        string id = AutomationProperties.GetAutomationId(c) ?? "";
        if (id.Length > 0)
        {
            return id + " (" + c.GetType().Name + ")";
        }

        var path = new List<string> { c.GetType().Name };
        DependencyObject? p = VisualTreeHelper.GetParent(c);
        for (int i = 0; i < 6 && p is not null && path.Count < 4; i++, p = VisualTreeHelper.GetParent(p))
        {
            if (p is FrameworkElement fe && AutomationProperties.GetAutomationId(fe) is { Length: > 0 } pid)
            {
                path.Add(pid);
                break;
            }
        }

        string content = c is ContentControl { Content: string s } ? " \"" + (s.Length > 24 ? s[..24] : s) + "\"" : "";
        return string.Join(" in ", path) + content;
    }
}
