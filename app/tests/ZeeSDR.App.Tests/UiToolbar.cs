// SPDX-License-Identifier: GPL-3.0-or-later
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Definitions;
using FlaUI.Core.Input;
using FlaUI.Core.WindowsAPI;

namespace ZeeSDR.App.Tests;

/// <summary>
/// Toolbar actions that work at any window width. Below about 1220 DIP the toolbar moves Simple|Advanced (and, narrower
/// still, search) into its "More" menu (<c>MainWindow.FitToolbar</c>), and a collapsed control is not in the UIA tree.
/// The CI runner's 1024×768 screen always gives that compact toolbar, and so does every fresh <see cref="UiSession"/>
/// (<see cref="UiSession.TestWidthDip"/>).
/// </summary>
internal static class UiToolbar
{
    private static readonly TimeSpan FindTimeout = TimeSpan.FromSeconds(30);
    private static readonly TimeSpan MenuTimeout = TimeSpan.FromSeconds(10);

    /// <summary>
    /// Waits until the engine has started: the Start button (which never collapses) is enabled then. Sections start
    /// collapsed, so unless <paramref name="expandSections"/> is false every section is opened too (most tests drive rows inside them).
    /// </summary>
    public static void WaitReady(UiSession s, bool expandSections = true)
    {
        AutomationElement start = s.Find(AutomationIds.StartButton, FindTimeout);
        s.WaitUntil(() => start.IsEnabled, TimeSpan.FromSeconds(60), "the engine to start (Start enabled)");
        if (expandSections)
        {
            ExpandAllSections(s);
        }
    }

    /// <summary>Opens every shown section of the settings panel (the headers are level 2 headings with an expand/collapse pattern).</summary>
    public static void ExpandAllSections(UiSession s)
    {
        AutomationElement[] sections = [];
        s.WaitUntil(() => (sections = [.. s.Window.FindAllDescendants().Where(e => e.ControlType != ControlType.ComboBox && e.Patterns.ExpandCollapse.IsSupported
            && (int)e.Properties.HeadingLevel.ValueOrDefault > 80050)]).Length >= 4, FindTimeout, "the section headers");
        foreach (AutomationElement section in sections)
        {
            if (section.Patterns.ExpandCollapse.Pattern.ExpandCollapseState.Value == ExpandCollapseState.Collapsed)
            {
                section.Patterns.ExpandCollapse.Pattern.Expand();
            }
        }
    }

    /// <summary>The toolbar's Simple|Advanced toggle when it is shown, else null (it is in the "More" menu).</summary>
    public static AutomationElement? TierToggle(UiSession s)
    {
        // Both are laid out by the same fit, so one of them is in the tree once the toolbar exists.
        AutomationElement? found = null;
        s.WaitUntil(() => (found = s.Window.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.TierToggle))) is not null
            || s.Window.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.ToolbarOverflow)) is not null,
            FindTimeout, "the tier toggle or the More button");
        return found;
    }

    /// <summary>Selects "Simple" or "Advanced": on the toolbar's toggle, or in the "More" menu.</summary>
    public static void SetTier(UiSession s, string name)
    {
        if (TierToggle(s) is { } tier)
        {
            AutomationElement? item = null;
            s.WaitUntil(() => (item = tier.FindFirstDescendant(cf => cf.ByName(name).And(cf.ByControlType(ControlType.RadioButton)))) is not null,
                FindTimeout, $"the '{name}' choice");
            item!.Patterns.SelectionItem.Pattern.Select();
            s.WaitUntil(() => item.Patterns.SelectionItem.Pattern.IsSelected.Value, FindTimeout, $"'{name}' to be selected");
            ExpandAllSections(s); // a section Advanced adds (General) starts collapsed too
            return;
        }

        AutomationElement menuItem = OpenMenuItem(s, MenuId(name));
        s.WaitUntil(() => menuItem.IsEnabled, FindTimeout, $"'{name}' in the More menu to be enabled");
        if (menuItem.Patterns.Invoke.IsSupported)
        {
            menuItem.Patterns.Invoke.Pattern.Invoke();
        }
        else if (menuItem.Patterns.SelectionItem.IsSupported)
        {
            menuItem.Patterns.SelectionItem.Pattern.Select(); // a RadioMenuFlyoutItem
        }
        else
        {
            menuItem.Patterns.Toggle.Pattern.Toggle();
        }

        s.WaitUntil(() => IsTierSelected(s, name), FindTimeout, $"'{name}' to be selected in the More menu");
        ExpandAllSections(s); // a section Advanced adds (General) starts collapsed too
    }

    /// <summary>True when <paramref name="name"/> ("Simple" or "Advanced") is the selected tier, wherever the choice is shown.</summary>
    public static bool IsTierSelected(UiSession s, string name)
    {
        if (TierToggle(s) is { } tier)
        {
            AutomationElement? item = tier.FindFirstDescendant(cf => cf.ByName(name).And(cf.ByControlType(ControlType.RadioButton)));
            return item?.Patterns.SelectionItem.Pattern.IsSelected.Value ?? false;
        }

        AutomationElement menuItem = OpenMenuItem(s, MenuId(name));
        try
        {
            return menuItem.Patterns.Toggle.IsSupported
                ? menuItem.Patterns.Toggle.Pattern.ToggleState.Value == ToggleState.On
                : menuItem.Patterns.SelectionItem.Pattern.IsSelected.Value;
        }
        finally
        {
            CloseMenu(s);
        }
    }

    /// <summary>True when the "More" menu (opened and closed again here) shows the item <paramref name="id"/>.</summary>
    public static bool HasMenuItem(UiSession s, string id)
    {
        if (s.Window.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.ToolbarOverflow)) is null)
        {
            return false;
        }

        s.Find(AutomationIds.ToolbarOverflow, FindTimeout).Patterns.Invoke.Pattern.Invoke();
        try
        {
            AutomationElement? any = null;
            s.WaitUntil(() => (any = FindMenuItem(s, AutomationIds.OverflowSimple)) is not null, MenuTimeout, "the More menu to open");
            return FindMenuItem(s, id) is { IsOffscreen: false };
        }
        finally
        {
            CloseMenu(s);
        }
    }

    /// <summary>Opens search (the Ctrl+K palette) with the toolbar button, or from the "More" menu.</summary>
    public static void OpenSearch(UiSession s)
    {
        if (s.Window.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.PaletteButton)) is { } button)
        {
            button.Patterns.Invoke.Pattern.Invoke();
            return;
        }

        OpenMenuItem(s, AutomationIds.OverflowSearch).Patterns.Invoke.Pattern.Invoke();
    }

    /// <summary>
    /// Picks the preset <paramref name="label"/> as a user does: in the toolbar's "What are you listening to?" list, or
    /// (the most compact toolbar) in the "More" menu's submenu.
    /// </summary>
    public static void ChoosePreset(UiSession s, string label)
    {
        if (s.Window.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.PresetPicker)) is { } picker)
        {
            ChooseInList(s, picker, label, "the preset picker");
            return;
        }

        AutomationElement sub = OpenMenuItem(s, AutomationIds.OverflowPresets);
        s.WaitUntil(() => sub.IsEnabled, FindTimeout, "the More menu's presets to be enabled");
        sub.Patterns.ExpandCollapse.Pattern.Expand();
        AutomationElement? item = null;
        s.WaitUntil(() => (item = FindMenuItemByName(s, label)) is not null, MenuTimeout, $"'{label}' in the More menu's presets");
        if (item!.Patterns.Invoke.IsSupported)
        {
            item.Patterns.Invoke.Pattern.Invoke();
        }
        else if (item.Patterns.SelectionItem.IsSupported)
        {
            item.Patterns.SelectionItem.Pattern.Select();
        }
        else
        {
            // The submenu's radio items report the Toggle pattern; picking an unchecked one is a toggle.
            item.Patterns.Toggle.Pattern.Toggle();
        }
    }

    /// <summary>The preset the picker shows: the toolbar list's selection, or the checked item of the "More" menu's submenu.</summary>
    public static string PresetShown(UiSession s)
    {
        if (s.Window.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.PresetPicker)) is { } picker)
        {
            return Selected(picker);
        }

        AutomationElement sub = OpenMenuItem(s, AutomationIds.OverflowPresets);
        try
        {
            sub.Patterns.ExpandCollapse.Pattern.Expand();
            AutomationElement? checkedItem = null;
            s.WaitUntil(() => (checkedItem = FindCheckedPreset(s)) is not null, MenuTimeout, "a checked preset in the More menu");
            return checkedItem!.Name;
        }
        finally
        {
            Keyboard.Type(VirtualKeyShort.ESCAPE);
            CloseMenu(s);
        }
    }

    /// <summary>Picks <paramref name="label"/> in a combo box <paramref name="list"/> as a user does (opens it, selects the item, closes it).</summary>
    public static void ChooseInList(UiSession s, AutomationElement list, string label, string what)
    {
        s.WaitUntil(() => list.IsEnabled, FindTimeout, $"{what} to be enabled");
        list.Patterns.ExpandCollapse.Pattern.Expand();
        AutomationElement? item = null;
        s.WaitUntil(() => (item = list.FindFirstDescendant(cf => cf.ByName(label).And(cf.ByControlType(ControlType.ListItem)))
            ?? FindMenuItemByName(s, label)) is not null, MenuTimeout, $"'{label}' in {what}");
        item!.Patterns.SelectionItem.Pattern.Select();
        if (list.Patterns.ExpandCollapse.Pattern.ExpandCollapseState.Value == ExpandCollapseState.Expanded)
        {
            list.Patterns.ExpandCollapse.Pattern.Collapse();
        }
    }

    /// <summary>The name of a combo box's selected item ("" when none).</summary>
    public static string Selected(AutomationElement list) =>
        list.Patterns.Selection.Pattern.Selection.ValueOrDefault is { Length: > 0 } sel ? sel[0].Name ?? "" : "";

    private static AutomationElement? FindMenuItemByName(UiSession s, string name)
    {
        if (s.Window.FindFirstDescendant(cf => cf.ByName(name).And(cf.ByControlType(ControlType.MenuItem).Or(cf.ByControlType(ControlType.ListItem)))) is { } inWindow)
        {
            return inWindow;
        }

        foreach (AutomationElement top in s.Window.Automation.GetDesktop().FindAllChildren(cf => cf.ByProcessId(s.Process.Id)))
        {
            if (top.FindFirstDescendant(cf => cf.ByName(name).And(cf.ByControlType(ControlType.MenuItem).Or(cf.ByControlType(ControlType.ListItem)))) is { } found)
            {
                return found;
            }
        }

        return null;
    }

    private static AutomationElement? FindCheckedPreset(UiSession s)
    {
        foreach (string id in new[] { "custom", "fm-broadcast", "airband", "marine-vhf", "ham-2m-70cm", "hf-ham-ssb", "shortwave-broadcast", "pmr446-frs", "weather-satellites", "pagers", "adsb" })
        {
            if (FindMenuItem(s, AutomationIds.OverflowPreset(id)) is { } item
                && ((item.Patterns.SelectionItem.IsSupported && item.Patterns.SelectionItem.Pattern.IsSelected.ValueOrDefault)
                    || (item.Patterns.Toggle.IsSupported && item.Patterns.Toggle.Pattern.ToggleState.ValueOrDefault == ToggleState.On)))
            {
                return item;
            }
        }

        return null;
    }

    private static string MenuId(string tier) => tier switch
    {
        "Simple" => AutomationIds.OverflowSimple,
        "Advanced" => AutomationIds.OverflowAdvanced,
        _ => throw new ArgumentException($"unknown tier '{tier}'", nameof(tier)),
    };

    /// <summary>Opens the "More" menu (if it isn't open) and returns its item <paramref name="id"/>.</summary>
    internal static AutomationElement OpenMenuItem(UiSession s, string id)
    {
        if (FindMenuItem(s, id) is { } open)
        {
            return open;
        }

        s.Find(AutomationIds.ToolbarOverflow, FindTimeout).Patterns.Invoke.Pattern.Invoke();
        AutomationElement? item = null;
        s.WaitUntil(() => (item = FindMenuItem(s, id)) is not null, MenuTimeout, $"'{id}' in the More menu");
        return item!;
    }

    /// <summary>
    /// The menu's popup is normally part of the window's tree in WinUI 3; ZeeSDR's other top-level elements (a popup
    /// window) are searched too in case it isn't.
    /// </summary>
    private static AutomationElement? FindMenuItem(UiSession s, string id)
    {
        if (s.Window.FindFirstDescendant(cf => cf.ByAutomationId(id)) is { } inWindow)
        {
            return inWindow;
        }

        int pid = s.Process.Id;
        foreach (AutomationElement top in s.Window.Automation.GetDesktop().FindAllChildren(cf => cf.ByProcessId(pid)))
        {
            if (top.FindFirstDescendant(cf => cf.ByAutomationId(id)) is { } found)
            {
                return found;
            }
        }

        return null;
    }

    private static void CloseMenu(UiSession s)
    {
        Keyboard.Type(VirtualKeyShort.ESCAPE);
        s.WaitUntil(() => FindMenuItem(s, AutomationIds.OverflowSimple) is null, MenuTimeout, "the More menu to close");
    }
}
