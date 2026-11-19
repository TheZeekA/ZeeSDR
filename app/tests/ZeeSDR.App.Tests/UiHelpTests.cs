// SPDX-License-Identifier: GPL-3.0-or-later
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Definitions;
using FlaUI.Core.Input;
using FlaUI.Core.WindowsAPI;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.App.Tests;

/// <summary>The help UI in the real window (Task 13): the ⓘ button, F1, the flyout's card and its "Related" links.</summary>
[TestClass]
public sealed class UiHelpTests
{
    private static readonly TimeSpan FindTimeout = TimeSpan.FromSeconds(30);

    public TestContext TestContext { get; set; } = null!;

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void InfoButtonOpensFlyout()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);

        OpenHelp(s, AutomationIds.Setting("Radio", "bandwidth"));
        AutomationElement card = s.FindAnywhere(AutomationIds.HelpFlyout, Bounded.Io);
        string text = "";
        s.WaitUntil(() => (text = CardText(card)).Contains("When to change it", StringComparison.Ordinal), Bounded.Io,
            "the card's \"When to change it\" section");
        StringAssert.Contains(text, "Bandwidth");

        Keyboard.Type(VirtualKeyShort.ESCAPE);
        s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.HelpFlyout) is null, Bounded.Io, "Esc to close the help flyout");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void F1OpensFlyout()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);

        AutomationElement row = s.Find(AutomationIds.Setting("Radio", "volume"), FindTimeout);
        AutomationElement? control = null;
        s.WaitUntil(() => (control = row.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.SettingControl))) is not null,
            FindTimeout, "the volume row's control");
        s.Window.Focus();
        control!.Focus();
        s.WaitUntil(() => control.Properties.HasKeyboardFocus.ValueOrDefault, FindTimeout, "the volume control to take focus");
        Keyboard.Type(VirtualKeyShort.F1);

        AutomationElement card = s.FindAnywhere(AutomationIds.HelpFlyout, Bounded.Io);
        s.WaitUntil(() => CardText(card).Contains("Volume", StringComparison.Ordinal), Bounded.Io, "the volume help card");
        Keyboard.Type(VirtualKeyShort.ESCAPE);
        s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.HelpFlyout) is null, Bounded.Io, "Esc to close the help flyout");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    /// <summary>F1 in a toolbar control opens that control's toolbar help (here the frequency box's).</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void F1OnToolbarOpensItsHelp()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);

        AutomationElement box = s.Find(AutomationIds.FrequencyBox, FindTimeout);
        s.WaitUntil(() => box.IsEnabled, FindTimeout, "the frequency box to be enabled");
        s.Window.Focus();
        box.Focus();
        s.WaitUntil(() => box.Properties.HasKeyboardFocus.ValueOrDefault, FindTimeout, "the frequency box to take focus");
        Keyboard.Type(VirtualKeyShort.F1);

        AutomationElement card = s.FindAnywhere(AutomationIds.HelpFlyout, Bounded.Io);
        s.WaitUntil(() => CardText(card).Contains("The frequency you are listening to.", StringComparison.Ordinal)
            || CardText(card).Contains("This is the station", StringComparison.Ordinal), Bounded.Io, "the frequency box's help card");
        Keyboard.Type(VirtualKeyShort.ESCAPE);
        s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.HelpFlyout) is null, Bounded.Io, "Esc to close the help flyout");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    /// <summary>R23: in Advanced, the bandwidth card links its related "snapInterval"; choosing it closes the flyout and shows that row.</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void RelatedLinkRevealsRow()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        UiToolbar.SetTier(s, "Advanced");

        OpenHelp(s, AutomationIds.Setting("Radio", "bandwidth"));
        AutomationElement link = s.FindAnywhere(AutomationIds.HelpLink("snapInterval"), Bounded.Io);
        link.Patterns.Invoke.Pattern.Invoke();

        s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.HelpFlyout) is null, Bounded.Io, "the link to close the flyout");
        string snap = AutomationIds.Setting("Radio", "snapInterval");
        s.WaitUntil(() => s.Window.FindFirstDescendant(cf => cf.ByAutomationId(snap)) is { IsOffscreen: false }, Bounded.Io,
            "the snap interval row on screen");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    /// <summary>Invokes the ⓘ button of the row <paramref name="rowId"/>.</summary>
    private static void OpenHelp(UiSession s, string rowId)
    {
        AutomationElement row = s.Find(rowId, FindTimeout);
        AutomationElement? button = null;
        s.WaitUntil(() => (button = row.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.SettingHelp))) is not null,
            FindTimeout, $"the help button of {rowId}");
        Assert.AreEqual(ControlType.Button, button!.ControlType);
        s.Window.Focus();
        button.Patterns.Invoke.Pattern.Invoke();
    }

    /// <summary>The card's text: its name and every text inside it.</summary>
    private static string CardText(AutomationElement card) =>
        string.Join("\n", new[] { card.Name ?? "" }.Concat(card.FindAllDescendants(cf => cf.ByControlType(ControlType.Text)).Select(t => t.Name ?? "")));
}
