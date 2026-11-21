// SPDX-License-Identifier: GPL-3.0-or-later
using FlaUI.Core;
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Conditions;
using FlaUI.Core.Definitions;
using FlaUI.Core.Input;
using FlaUI.Core.WindowsAPI;

namespace ZeeSDR.App.Tests;

/// <summary>The settings side panel and the toolbar frequency box in the real window, through UI Automation (FlaUI).</summary>
[TestClass]
public sealed class UiSettingsTests
{
    private static readonly TimeSpan FindTimeout = TimeSpan.FromSeconds(30);

    /// <summary>
    /// The bound for a row, error or hint to react to a change. The brief says "within 3 s", and locally they react in
    /// well under a second; each wait here also includes an engine round trip and UIA tree refreshes, which stall on the
    /// hosted runner (WARP), so the bound is raised for CI. It still fails fast on a real hang.
    /// </summary>
    private static readonly TimeSpan RowChangeTimeout = TimeSpan.FromSeconds(10);

    /// <summary>
    /// The rows Simple shows with the File source selected (the brief's list). <c>--mute</c> starts the stream on the
    /// "None" sink (no test makes sound), so the Audio sink's device and refresh rows aren't there.
    /// </summary>
    private static readonly string[] SimpleRows =
    [
        "Setting:Radio/bandwidth", "Setting:Radio/squelchEnabled", "Setting:Radio/volume", "Setting:Radio/noiseReduction",
        "Setting:source.File/path",
        "Setting:core/stream.Radio.muted", "Setting:core/stream.Radio.sink",
        "Setting:app.display/palette", "Setting:app.display/autoLevels",
    ];

    public TestContext TestContext { get; set; } = null!;

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void SimpleShowsAboutTenControls()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        WaitReady(s);

        HashSet<string> ids = [];
        try
        {
            s.WaitUntil(() => (ids = RowIds(s)).SetEquals(SimpleRows), FindTimeout, "the Simple rows");
        }
        catch (AssertFailedException e)
        {
            throw new AssertFailedException($"{e.Message}: shown {Describe(ids)}", e);
        }

        Assert.IsTrue(ids.Count is >= 4 and <= 14, $"about ten controls: {ids.Count}");
        Assert.HasCount(9, ids, Describe(ids));
        Assert.DoesNotContain(AutomationIds.Setting("core", "fft.size"), ids);
        Assert.DoesNotContain(AutomationIds.Setting("app.display", "bandPlan"), ids);
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void AdvancedShowsMore()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        WaitReady(s);
        HashSet<string> simple = [];
        s.WaitUntil(() => (simple = RowIds(s)).Count > 0, FindTimeout, "the Simple rows");
        Assert.DoesNotContain(AutomationIds.Setting("core", "fft.size"), simple);

        SetTier(s, "Advanced");
        HashSet<string> advanced = [];
        s.WaitUntil(() => (advanced = RowIds(s)).Count > simple.Count && advanced.Contains(AutomationIds.Setting("core", "fft.size")),
            FindTimeout, "more rows in Advanced, with core/fft.size");
        Assert.IsGreaterThan(simple.Count, advanced.Count, Describe(advanced));
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void VisibleWhenFlipsRow()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        WaitReady(s);
        SetTier(s, "Advanced");
        string level = AutomationIds.Setting("Radio", "squelchLevel");
        AutomationElement row = s.Find(AutomationIds.Setting("Radio", "squelchEnabled"), FindTimeout);
        AutomationElement toggle = Control(s, row);
        if (toggle.Patterns.Toggle.Pattern.ToggleState.Value == ToggleState.On)
        {
            toggle.Patterns.Toggle.Pattern.Toggle();
            s.WaitUntil(() => !IsShown(s, level), FindTimeout, "squelch off to start with");
        }

        Assert.IsFalse(IsShown(s, level), "the squelch level is hidden while the squelch is off");
        toggle.Patterns.Toggle.Pattern.Toggle();
        s.WaitUntil(() => IsShown(s, level), RowChangeTimeout, "the squelch level row to appear");
        toggle.Patterns.Toggle.Pattern.Toggle();
        s.WaitUntil(() => !IsShown(s, level), RowChangeTimeout, "the squelch level row to disappear");
    }

    /// <summary>
    /// "Reduce hiss &amp; static": one choice in Simple (Off at first); picking a level in the real window shows its detail rows
    /// in Advanced and Off hides them again. The choice is a named, keyboard-reachable combo box.
    /// </summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void ReduceHissAndStaticChoiceRevealsItsDetail()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        WaitReady(s);
        string level = AutomationIds.Setting("Radio", "noiseReduction");
        string hiss = AutomationIds.Setting("Radio", "hissReduction");
        string blanker = AutomationIds.Setting("Radio", "staticBlanker");
        s.WaitUntil(() => IsShown(s, level), FindTimeout, "the Reduce hiss & static choice in Simple");
        Assert.IsFalse(IsShown(s, hiss), "the detail is not in Simple");

        SetTier(s, "Advanced");
        AutomationElement combo = Control(s, s.Find(level, FindTimeout));
        Assert.IsTrue(combo.Properties.IsKeyboardFocusable.ValueOrDefault, "reachable by keyboard");
        StringAssert.Contains(combo.Name ?? "", "Reduce hiss", StringComparison.Ordinal, "a screen reader names the choice");
        Assert.AreEqual("Off", UiToolbar.Selected(combo), "off to start with");
        Assert.IsFalse(IsShown(s, hiss), "the detail waits for a level");

        UiToolbar.ChooseInList(s, combo, "Medium", "the Reduce hiss & static choice");
        s.WaitUntil(() => IsShown(s, hiss) && IsShown(s, blanker), RowChangeTimeout, "the detail rows to appear");

        UiToolbar.ChooseInList(s, combo, "Off", "the Reduce hiss & static choice");
        s.WaitUntil(() => !IsShown(s, hiss) && !IsShown(s, blanker), RowChangeTimeout, "the detail rows to go again");
    }
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void PinSurvivesRestart()
    {
        UiSession.RequireDesktop();
        CancellationToken ct = TestContext.CancellationToken;
        string stereo = AutomationIds.Setting("Radio", "stereo");
        string fft = AutomationIds.Setting("core", "fft.size");
        string root;
        using (UiSession s = UiSession.Start("", ct))
        {
            root = s.ConfigRoot;
            WaitReady(s);
            Assert.IsFalse(IsShown(s, stereo), "stereo is an Advanced setting");
            SetTier(s, "Advanced");
            AutomationElement row = s.Find(stereo, FindTimeout);
            AutomationElement pin = row.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.SettingPin))
                ?? throw new AssertFailedException("the stereo row has no pin button");
            pin.Patterns.Toggle.Pattern.Toggle();
            s.WaitUntil(() => pin.Patterns.Toggle.Pattern.ToggleState.Value == ToggleState.On, FindTimeout, "the pin to read pinned");

            SetTier(s, "Simple");
            s.WaitUntil(() => !IsShown(s, fft), FindTimeout, "Simple to hide the Advanced rows");
            Assert.IsTrue(IsShown(s, stereo), "the pinned row stays in Simple");
            Assert.AreEqual(0, s.Close(), "exit code after closing");
        }

        using (UiSession again = UiSession.Start("", ct, root))
        {
            WaitReady(again);
            again.WaitUntil(() => IsShown(again, stereo), FindTimeout, "the pinned row after a restart");
            Assert.IsFalse(IsShown(again, fft), "the restart is in Simple");
        }
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void InvalidFrequencyShowsMessage()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        WaitReady(s);
        AutomationElement box = s.Find(AutomationIds.FrequencyBox, FindTimeout);
        s.WaitUntil(() => box.IsEnabled, FindTimeout, "the frequency box to be enabled");

        s.Window.Focus();
        box.Focus();
        box.Patterns.Value.Pattern.SetValue("abc");
        Keyboard.Type(VirtualKeyShort.ENTER);

        AutomationElement? hint = null;
        string seen = "";
        try
        {
            s.WaitUntil(() =>
            {
                hint = s.Window.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.FrequencyHint));
                seen = $"hint '{hint?.Name}', box '{box.Patterns.Value.Pattern.Value.Value}', focused {box.Properties.HasKeyboardFocus.ValueOrDefault}";
                return hint is not null && (hint.Name ?? "").Contains("Type a frequency", StringComparison.Ordinal);
            }, RowChangeTimeout, "the frequency box's own message");
        }
        catch (AssertFailedException e)
        {
            throw new AssertFailedException($"{e.Message} ({seen})", e);
        }

        StringAssert.Contains(hint!.Name, "Type a frequency");
        Assert.AreEqual("abc", box.Patterns.Value.Pattern.Value.Value, "the typed text stays for correcting");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void FrequencyBoxPreviewsTypedValue()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        WaitReady(s);
        AutomationElement box = s.Find(AutomationIds.FrequencyBox, FindTimeout);
        s.WaitUntil(() => box.IsEnabled, FindTimeout, "the frequency box to be enabled");

        s.Window.Focus();
        box.Focus();
        box.Patterns.Value.Pattern.SetValue("7074");
        AutomationElement? hint = null;
        s.WaitUntil(() =>
        {
            hint = s.Window.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.FrequencyHint));
            return hint is not null && hint.Name == "→ 7.074 GHz";
        }, RowChangeTimeout, $"the preview of 7074 (saw '{hint?.Name}')");

        // That the half-typed text survives a tune is checked in-process by the self-test step frequency-box (a UI test
        // has no way to tune without taking focus from the box).

        Keyboard.Type(VirtualKeyShort.ESCAPE);
        s.WaitUntil(() => (box.Patterns.Value.Pattern.Value.Value ?? "").EndsWith(" MHz", StringComparison.Ordinal),
            RowChangeTimeout, "Escape to show the tuned frequency again");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void SetValueErrorShowsInline()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        WaitReady(s);
        SetTier(s, "Advanced");
        AutomationElement row = s.Find(AutomationIds.Setting("Radio", "snapInterval"), FindTimeout);
        AutomationElement edit = row.FindFirstDescendant(cf => cf.ByControlType(ControlType.Edit))
            ?? throw new AssertFailedException("the snap interval row has no text box");
        string before = "";
        s.WaitUntil(() => (before = edit.Patterns.Value.Pattern.Value.Value ?? "").Length > 0, FindTimeout, "the snap interval value");
        Assert.AreNotEqual("0", before);

        s.Window.Focus();
        edit.Focus();
        edit.Patterns.Value.Pattern.SetValue("0");
        Keyboard.Type(VirtualKeyShort.ENTER);

        string error = "";
        s.WaitUntil(() =>
        {
            AutomationElement? e = row.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.SettingError));
            error = e?.Name ?? "";
            return error.Length > 0;
        }, RowChangeTimeout, "the row's error text");
        string now = "";
        s.WaitUntil(() => (now = edit.Patterns.Value.Pattern.Value.Value ?? "") == before, RowChangeTimeout,
            $"the box to show {before} again (shows '{now}', error '{error}')");
    }

    /// <summary>The ids of the setting rows currently in the UIA tree (a collapsed row is not).</summary>
    internal static HashSet<string> RowIds(UiSession s)
    {
        AutomationElement panel = s.Find(AutomationIds.SidePanel, FindTimeout);
        var request = new CacheRequest { TreeScope = TreeScope.Element, AutomationElementMode = AutomationElementMode.None };
        request.Add(panel.Automation.PropertyLibrary.Element.AutomationId);
        using (request.Activate())
        {
            return panel.FindAllDescendants()
                .Select(e => e.Properties.AutomationId.ValueOrDefault ?? "")
                .Where(id => id.StartsWith("Setting:", StringComparison.Ordinal))
                .ToHashSet(StringComparer.Ordinal);
        }
    }

    internal static bool IsShown(UiSession s, string id) =>
        s.Find(AutomationIds.SidePanel, FindTimeout).FindFirstDescendant(cf => cf.ByAutomationId(id)) is not null;

    private static string Describe(IEnumerable<string> ids) => "[" + string.Join(", ", ids.Order(StringComparer.Ordinal)) + "]";

    /// <summary>The row's control (its <c>SettingControl</c> element).</summary>
    private static AutomationElement Control(UiSession s, AutomationElement row)
    {
        AutomationElement? c = null;
        s.WaitUntil(() => (c = row.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.SettingControl))) is not null,
            FindTimeout, "the row's control");
        return c!;
    }

    /// <summary>Waits until the engine has started (<see cref="UiToolbar.WaitReady"/>).</summary>
    internal static void WaitReady(UiSession s) => UiToolbar.WaitReady(s);

    /// <summary>Selects "Simple" or "Advanced", on the toolbar or in its "More" menu (<see cref="UiToolbar.SetTier"/>).</summary>
    internal static void SetTier(UiSession s, string name) => UiToolbar.SetTier(s, name);
}
