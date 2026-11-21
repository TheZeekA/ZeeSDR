// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Input;
using FlaUI.Core.WindowsAPI;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.App.Tests;

/// <summary>
/// The first-use TeachingTips and "Show the tips again" in the real window (Task 15). Each session asks for onboarding
/// and starts on a root whose <c>shell.json</c> is written first (R24): the first run is complete, so the wizard stays
/// away, and the seen tips and muted coaching are what the test needs.
/// </summary>
[TestClass]
public sealed class UiOnboardingTests
{
    private static readonly TimeSpan FindTimeout = TimeSpan.FromSeconds(30);
    private const string TuneText = "Click a bright line to tune to it.";
    private const string FallbackPrefix = "In the settings panel";

    public TestContext TestContext { get; set; } = null!;

    /// <summary>The tune tip shows after Start, "Got it" closes it, and after a restart it never shows again.</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void TipShownOnceAcrossRestarts()
    {
        UiSession.RequireDesktop();
        CancellationToken ct = TestContext.CancellationToken;
        string root = Root("{\"firstRunCompleted\":true}");
        using (UiSession s = UiSession.Start("", ct, root, onboarding: true))
        {
            UiToolbar.WaitReady(s);
            s.Find(AutomationIds.StartButton, FindTimeout).Patterns.Invoke.Pattern.Invoke();
            s.WaitUntil(() => FindTip(s, TuneText) is not null, Bounded.Io, $"the tune tip ('{TuneText}')");
            GotItAndWaitClosed(s, TuneText);
            s.WaitUntil(() => Seen(root).Contains("tune"), Bounded.Io, "tipsSeen to hold tune");
            Assert.AreEqual(0, s.Close(), "exit code after closing");
        }

        using (UiSession again = UiSession.Start("", ct, root, onboarding: true))
        {
            UiToolbar.WaitReady(again);
            again.Find(AutomationIds.StartButton, FindTimeout).Patterns.Invoke.Pattern.Invoke();
            var quiet = System.Diagnostics.Stopwatch.StartNew();
            while (quiet.Elapsed < TimeSpan.FromSeconds(15))
            {
                Assert.IsNull(FindTip(again, TuneText), "the tune tip showed again after a restart");
                ct.ThrowIfCancellationRequested();
                Thread.Sleep(250); // sampling for an absence: there is no event to wait on
            }

            Assert.AreEqual(0, again.Close(), "exit code after closing the restart");
        }
    }

    /// <summary>
    /// With the side panel closed and the earlier tips seen, a mode change asks for the bandwidth tip, which falls back
    /// to the settings-panel button with the "In the settings panel" prefix.
    /// </summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void TipFallsBackWhenTargetHidden()
    {
        UiSession.RequireDesktop();
        string root = Root("{\"firstRunCompleted\":true,\"sidePanelOpen\":false,\"tipsSeen\":[\"tune\",\"vfo\",\"zoom\",\"mode\"]}");
        using UiSession s = UiSession.Start("", TestContext.CancellationToken, root, onboarding: true);
        UiToolbar.WaitReady(s, expandSections: false);
        AutomationElement mode = s.Find(AutomationIds.ModePicker, FindTimeout);
        UiToolbar.ChooseInList(s, mode, "AM", "the mode picker");

        AutomationElement? text = null;
        s.WaitUntil(() => (text = FindTipStartingWith(s, FallbackPrefix)) is not null, Bounded.Io, "the bandwidth tip at the settings-panel button");
        StringAssert.StartsWith(text!.Name, FallbackPrefix);
        GotIt(s);
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    /// <summary>The palette's "Show the tips again" forgets the seen tips and the muted coaching rules.</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void ShowTipsAgainFromPalette()
    {
        UiSession.RequireDesktop();
        string root = Root("{\"firstRunCompleted\":true,\"tipsSeen\":[\"tune\",\"vfo\",\"zoom\",\"mode\",\"bandwidth\",\"gain\"],\"coachingMuted\":[\"nothing-received\"]}");
        using UiSession s = UiSession.Start("", TestContext.CancellationToken, root, onboarding: true);
        UiToolbar.WaitReady(s);
        Assert.HasCount(6, Seen(root), "the pre-written seen tips were kept");

        UiPaletteTests.Open(s);
        Keyboard.Type("Show the tips again");
        UiPaletteTests.WaitFirstResult(s, "Show the tips again");
        Keyboard.Type(VirtualKeyShort.ENTER);
        UiPaletteTests.WaitClosed(s);

        s.WaitUntil(() => Seen(root).Count == 0 && Muted(root).Count == 0, Bounded.Io,
            $"shell.json to forget the seen tips and muted coaching (has {string.Join(",", Seen(root))} / {string.Join(",", Muted(root))})");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    /// <summary>
    /// A fresh root shows the wizard; Skip (after "Yes") closes it and saves the first run as complete, so a restart
    /// shows no wizard.
    /// </summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void WizardOnFreshRootAndSkip()
    {
        UiSession.RequireDesktop();
        CancellationToken ct = TestContext.CancellationToken;
        string root;
        using (UiSession s = UiSession.Start("", ct, onboarding: true))
        {
            root = s.ConfigRoot;
            s.FindAnywhere(AutomationIds.WizardOverlay, Bounded.Io);
            s.FindAnywhere(AutomationIds.WizardSkip, Bounded.Io).Patterns.Invoke.Pattern.Invoke();
            AutomationElement? yes = null;
            s.WaitUntil(() => (yes = UiPaletteTests.FindAnywhere(s, "Yes")) is not null, Bounded.Io, "the Skip question's Yes");
            yes!.Patterns.Invoke.Pattern.Invoke();
            s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.WizardOverlay) is null, Bounded.Io, "the wizard to close");
            s.WaitUntil(() => FirstRunCompleted(root), Bounded.Io, "shell.json to say firstRunCompleted: true");
            Assert.AreEqual(0, s.Close(), "exit code after closing");
        }

        using UiSession again = UiSession.Start("", ct, root, onboarding: true);
        UiToolbar.WaitReady(again);
        var quiet = System.Diagnostics.Stopwatch.StartNew();
        while (quiet.Elapsed < TimeSpan.FromSeconds(15))
        {
            Assert.IsNull(again.TryFindAnywhere(AutomationIds.WizardOverlay), "the wizard showed again after Skip");
            ct.ThrowIfCancellationRequested();
            Thread.Sleep(250); // sampling for an absence: there is no event to wait on
        }

        Assert.AreEqual(0, again.Close(), "exit code after closing the restart");
    }

    /// <summary>
    /// The wizard by keyboard only: Enter through Welcome and the radio page (no RTL-SDR on CI: "Continue without a
    /// radio"; with a ready RTL-SDR the rtl_tcp link, so the test never opens a real dongle), End picks "Just explore",
    /// Enter to Ready, Enter on Finish. Nothing starts, and the tune tip follows. The buttons stay on screen while the presets list is long enough to scroll.
    /// </summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void WizardKeyboardOnly()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken, onboarding: true);
        AutomationElement next = s.FindAnywhere(AutomationIds.WizardNext, Bounded.Io);
        s.Window.Focus();
        s.WaitUntil(() => next.Properties.HasKeyboardFocus.ValueOrDefault, Bounded.Io, "Next to have the focus on the welcome page");
        Keyboard.Type(VirtualKeyShort.ENTER);

        AutomationElement finding = s.FindAnywhere(AutomationIds.WizardFinding, Bounded.Io);
        s.WaitUntil(() => !(finding.Properties.Name.ValueOrDefault ?? "Looking").StartsWith("Looking", StringComparison.Ordinal),
            Bounded.Io, "the radio check to finish");
        bool radioReady = (finding.Properties.Name.ValueOrDefault ?? "").Contains("ready", StringComparison.OrdinalIgnoreCase);
        if (radioReady)
        {
            // A developer's PC with a ready RTL-SDR: take the rtl_tcp path, as the self-test does, so Finish never opens
            // (and starts) the real dongle.
            s.FindAnywhere(AutomationIds.WizardNetwork, Bounded.Io).Patterns.Invoke.Pattern.Invoke();
            s.WaitUntil(() => !(finding.Properties.Name.ValueOrDefault ?? "").Contains("ready", StringComparison.OrdinalIgnoreCase),
                Bounded.Io, "the rtl_tcp choice to replace the ready radio");
        }

        s.WaitUntil(() => next.IsEnabled && next.Properties.HasKeyboardFocus.ValueOrDefault, Bounded.Io, "Next to be enabled and focused after the radio check");
        Keyboard.Type(VirtualKeyShort.ENTER);

        AutomationElement choices = s.FindAnywhere(AutomationIds.WizardChoices, Bounded.Io);
        s.WaitUntil(() => choices.FindAllDescendants(cf => cf.ByControlType(FlaUI.Core.Definitions.ControlType.ListItem)).Length >= 2, Bounded.Io, "the presets list");
        var win = s.Window.BoundingRectangle;
        var nb = next.BoundingRectangle;
        Assert.IsFalse(next.IsOffscreen, "Next is on screen on the presets page");
        Assert.IsTrue(nb.Bottom <= win.Bottom && nb.Top >= win.Top, $"Next ({nb}) lies inside the window ({win})");

        string Focused()
        {
            AutomationElement? f = s.Window.Automation.FocusedElement();
            return f is null ? "(none)" : $"{f.Properties.AutomationId.ValueOrDefault}/{f.Properties.ControlType.ValueOrDefault}/'{f.Properties.Name.ValueOrDefault}'";
        }

        // The page puts the focus in the list (FirstRunWizard.FocusFirst, retried until the list is laid out): End only
        // moves the choice from there.
        s.WaitUntil(() => s.Window.Automation.FocusedElement() is { } f
            && (f.Properties.AutomationId.ValueOrDefault == AutomationIds.WizardChoices
                || f.Properties.ControlType.ValueOrDefault == FlaUI.Core.Definitions.ControlType.ListItem),
            Bounded.Io, "the focus in the presets list");
        string before = Focused();
        Keyboard.Type(VirtualKeyShort.END); // the last choice: Just explore
        try
        {
            s.WaitUntil(() => UiToolbar.Selected(choices) == "Just explore", Bounded.Io, "Just explore to be chosen");
        }
        catch (AssertFailedException e)
        {
            throw new AssertFailedException($"{e.Message} (is '{UiToolbar.Selected(choices)}'; focus before End {before}, now {Focused()})", e);
        }
        Keyboard.Type(VirtualKeyShort.ENTER);

        AutomationElement finish = s.FindAnywhere(AutomationIds.WizardFinish, Bounded.Io);
        s.WaitUntil(() => finish.Properties.HasKeyboardFocus.ValueOrDefault, Bounded.Io, "Finish to have the focus");
        Assert.IsFalse(finish.IsOffscreen, "Finish is on screen");
        Keyboard.Type(VirtualKeyShort.ENTER);

        s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.WizardOverlay) is null, Bounded.Io, "the wizard to close");
        s.WaitUntil(() => FindTip(s, TuneText) is not null, Bounded.Io, "the tune tip after Finish");
        // Without a radio, or on the rtl_tcp path (the host comes first), Finish starts nothing.
        Assert.AreEqual("Start", s.Find(AutomationIds.StartButton, FindTimeout).Name, "Finish starts nothing without a ready radio");

        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    private static bool FirstRunCompleted(string root)
    {
        try
        {
            using JsonDocument doc = JsonDocument.Parse(File.ReadAllText(Path.Combine(root, "shell.json")));
            return doc.RootElement.TryGetProperty("firstRunCompleted", out JsonElement v) && v.ValueKind == JsonValueKind.True;
        }
        catch (Exception e) when (e is IOException or JsonException or UnauthorizedAccessException)
        {
            return false;
        }
    }

    /// <summary>A new config root with <paramref name="shellJson"/> as its <c>shell.json</c>.</summary>
    internal static string Root(string shellJson)
    {
        string root = TestPaths.NewTempDir("ui-onboarding");
        File.WriteAllText(Path.Combine(root, "shell.json"), shellJson);
        return root;
    }

    /// <summary>The text element of an open tip whose text is <paramref name="text"/>, or null.</summary>
    internal static AutomationElement? FindTip(UiSession s, string text) => UiPaletteTests.FindAnywhere(s, text);

    private static AutomationElement? FindTipStartingWith(UiSession s, string prefix)
    {
        int pid = s.Process.Id;
        foreach (AutomationElement top in new[] { s.Window }.Concat(s.Window.Automation.GetDesktop().FindAllChildren(cf => cf.ByProcessId(pid))))
        {
            foreach (AutomationElement e in top.FindAllDescendants(cf => cf.ByControlType(FlaUI.Core.Definitions.ControlType.Text)))
            {
                if ((e.Properties.Name.ValueOrDefault ?? "").StartsWith(prefix, StringComparison.Ordinal))
                {
                    return e;
                }
            }
        }

        return null;
    }

    /// <summary>Clicks the open tip's "Got it".</summary>
    internal static void GotIt(UiSession s)
    {
        AutomationElement? button = null;
        s.WaitUntil(() => (button = UiPaletteTests.FindAnywhere(s, "Got it")) is not null, Bounded.Io, "the tip's Got it button");
        button!.Patterns.Invoke.Pattern.Invoke();
    }

    /// <summary>
    /// Clicks "Got it" and waits for the tip with <paramref name="text"/> to close. An Invoke can be lost while the window
    /// is not the foreground one (a person using the desktop), so the click is repeated every 5 s while the tip is still up.
    /// </summary>
    internal static void GotItAndWaitClosed(UiSession s, string text)
    {
        GotIt(s);
        DateTime next = DateTime.UtcNow.AddSeconds(5);
        s.WaitUntil(() =>
        {
            if (FindTip(s, text) is null)
            {
                return true;
            }

            if (DateTime.UtcNow >= next)
            {
                next = DateTime.UtcNow.AddSeconds(5);
                try
                {
                    UiPaletteTests.FindAnywhere(s, "Got it")?.Patterns.Invoke.Pattern.Invoke();
                }
                catch (FlaUI.Core.Exceptions.FlaUIException)
                {
                    // the button went away between the find and the click: the tip is closing
                }
            }

            return false;
        }, Bounded.Io, $"the tip '{text}' to close");
    }

    /// <summary>The seen tips in <c>shell.json</c> (empty while it can't be read: it may be mid-write).</summary>
    internal static List<string> Seen(string root) => List(root, "tipsSeen");

    private static List<string> Muted(string root) => List(root, "coachingMuted");

    private static List<string> List(string root, string name)
    {
        try
        {
            using JsonDocument doc = JsonDocument.Parse(File.ReadAllText(Path.Combine(root, "shell.json")));
            return doc.RootElement.TryGetProperty(name, out JsonElement a) && a.ValueKind == JsonValueKind.Array
                ? [.. a.EnumerateArray().Select(e => e.GetString() ?? "")]
                : [];
        }
        catch (Exception e) when (e is IOException or JsonException or UnauthorizedAccessException)
        {
            return ["(unreadable)"];
        }
    }
}
