// SPDX-License-Identifier: GPL-3.0-or-later
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Definitions;
using FlaUI.Core.Input;
using FlaUI.Core.WindowsAPI;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.App.Tests;

/// <summary>The "Import from SDR++" dialog in the real window, through UI Automation (FlaUI).</summary>
[TestClass]
public sealed class UiImportTests
{
    private static readonly TimeSpan FindTimeout = UiPaletteTests.FindTimeout;

    /// <summary>The brief's bound for the import to finish and say so.</summary>
    private static readonly TimeSpan ImportTimeout = TimeSpan.FromSeconds(20);

    public TestContext TestContext { get; set; } = null!;

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void FromFixtureFolder()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiSettingsTests.WaitReady(s);
        string folder = SelfTestTests.CopyFixture();

        OpenDialog(s);
        Preview(s, folder);
        AutomationElement apply = FindId(s, AutomationIds.ImportApplyButton, FindTimeout);
        // A hosted runner stalls for seconds at a time (and the preview reads the folder on the thread pool): wait twice
        // the I/O bound, and say what the dialog showed if it never got there.
        try
        {
            s.WaitUntil(() => apply.IsEnabled, PreviewTimeout, "Import to be enabled after the preview");
        }
        catch (Exception e) when (e is not OperationCanceledException)
        {
            throw new AssertFailedException($"{e.Message}; the dialog shows: {DialogText(s)}", e);
        }
        apply.Patterns.Invoke.Pattern.Invoke();

        AutomationElement area = s.Find(AutomationIds.NotificationArea, FindTimeout);
        string seen = "";
        s.WaitUntil(() =>
        {
            AutomationElement? n = area.FindAllDescendants()
                .FirstOrDefault(e => (e.Properties.Name.ValueOrDefault ?? "").Contains("Imported", StringComparison.Ordinal));
            seen = n?.Name ?? "";
            return n is not null;
        }, ImportTimeout, "a notification containing 'Imported'");
        StringAssert.Contains(seen, "from SDR++");

        FindId(s, AutomationIds.ImportCloseButton, FindTimeout).Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => TryFindId(s, AutomationIds.ImportFolderBox) is null, FindTimeout, "the dialog to close");

        AutomationElement list = s.Find(AutomationIds.BookmarkList, FindTimeout);
        int count = 0;
        s.WaitUntil(() => (count = list.FindAllChildren(cf => cf.ByControlType(ControlType.ListItem)).Length) == 5, FindTimeout,
            $"the Bookmarks section to list 5 bookmarks (lists {count})");

        UiSettingsTests.SetTier(s, "Advanced");
        AutomationElement row = s.Find(AutomationIds.Setting("core", "fft.window"), FindTimeout);
        string shown = "";
        s.WaitUntil(() => (shown = ShownChoice(row)) == "Blackman", FindTimeout, $"the FFT window to show Blackman (shows '{shown}')");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void NotSdrppFolderShowsMessage()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiSettingsTests.WaitReady(s);
        string empty = TestPaths.NewTempDir("not-sdrpp");

        OpenDialog(s);
        Preview(s, empty);
        s.WaitUntil(() => UiPaletteTests.FindAnywhere(s, ImportMessage) is not null
            || AnyNameContains(s, "doesn't look like SDR++"), FindTimeout, "the message that the folder doesn't look like SDR++");
        Assert.IsFalse(FindId(s, AutomationIds.ImportApplyButton, FindTimeout).IsEnabled, "nothing to import");
    }

    /// <summary>The bound for the preview to finish: two I/O bounds (it stays well under one locally).</summary>
    private static readonly TimeSpan PreviewTimeout = Bounded.Io + Bounded.Io;

    /// <summary>Every text in the import dialog, for a failure message.</summary>
    private static string DialogText(UiSession s)
    {
        try
        {
            AutomationElement? box = TryFindId(s, AutomationIds.ImportFolderBox) ?? TryFindId(s, AutomationIds.ImportApplyButton);
            AutomationElement? dialog = box;
            for (AutomationElement? p = box?.Parent; p is not null; p = p.Parent)
            {
                dialog = p;
                if (p.ControlType is ControlType.Window or ControlType.Pane && p.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.ImportApplyButton)) is not null
                    && p.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.ImportCloseButton)) is not null)
                {
                    break;
                }
            }

            return dialog is null
                ? "(no dialog)"
                : string.Join(" | ", dialog.FindAllDescendants(cf => cf.ByControlType(ControlType.Text))
                    .Select(t => t.Name ?? "").Where(t => t.Length > 0).Take(40));
        }
#pragma warning disable CA1031 // Diagnostics only.
        catch (Exception e)
#pragma warning restore CA1031
        {
            return "(couldn't read the dialog: " + e.Message + ")";
        }
    }

    private const string ImportMessage = "This folder doesn't look like SDR++ — it has no config.json";

    /// <summary>Opens the dialog through the palette's "import" action.</summary>
    private static void OpenDialog(UiSession s)
    {
        UiPaletteTests.Open(s);
        Keyboard.Type("import settings"); // "import" alone also finds "Import a bookmark list…" (3a)
        UiPaletteTests.WaitFirstResult(s, "Import settings from SDR++");
        Keyboard.Type(VirtualKeyShort.ENTER);
        FindId(s, AutomationIds.ImportFolderBox, FindTimeout);
    }

    private static void Preview(UiSession s, string folder)
    {
        AutomationElement box = FindId(s, AutomationIds.ImportFolderBox, FindTimeout);
        box.Patterns.Value.Pattern.SetValue(folder);
        s.WaitUntil(() => box.Patterns.Value.Pattern.Value.ValueOrDefault == folder, FindTimeout, "the folder to be typed");
        FindId(s, AutomationIds.ImportPreviewButton, FindTimeout).Patterns.Invoke.Pattern.Invoke();
    }

    private static bool AnyNameContains(UiSession s, string part)
    {
        foreach (AutomationElement root in Roots(s))
        {
            if (root.FindAllDescendants().Any(e => (e.Properties.Name.ValueOrDefault ?? "").Contains(part, StringComparison.Ordinal)))
            {
                return true;
            }
        }

        return false;
    }

    /// <summary>The window and any other top-level element of the app's process (a dialog's popup).</summary>
    private static IEnumerable<AutomationElement> Roots(UiSession s)
    {
        yield return s.Window;
        foreach (AutomationElement w in s.Window.Automation.GetDesktop().FindAllChildren(cf => cf.ByProcessId(s.Process.Id)))
        {
            yield return w;
        }
    }

    private static AutomationElement? TryFindId(UiSession s, string id)
    {
        foreach (AutomationElement root in Roots(s))
        {
            if (root.FindFirstDescendant(cf => cf.ByAutomationId(id)) is { } e)
            {
                return e;
            }
        }

        return null;
    }

    internal static AutomationElement FindId(UiSession s, string id, TimeSpan timeout)
    {
        AutomationElement? found = null;
        s.WaitUntil(() => (found = TryFindId(s, id)) is not null, timeout, $"the element '{id}'");
        return found!;
    }

    /// <summary>The text a choice row shows: a combo box's selection or value, or the selected segment.</summary>
    private static string ShownChoice(AutomationElement row)
    {
        AutomationElement? control = row.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.SettingControl));
        if (control is null)
        {
            return "";
        }

        if (control.Patterns.Selection.IsSupported && control.Patterns.Selection.Pattern.Selection.ValueOrDefault is { Length: > 0 } sel)
        {
            return sel[0].Name ?? "";
        }

        if (control.Patterns.Value.IsSupported)
        {
            return control.Patterns.Value.Pattern.Value.ValueOrDefault ?? "";
        }

        return control.FindAllDescendants().FirstOrDefault(e => e.Patterns.SelectionItem.IsSupported && e.Patterns.SelectionItem.Pattern.IsSelected.ValueOrDefault)?.Name ?? "";
    }
}
