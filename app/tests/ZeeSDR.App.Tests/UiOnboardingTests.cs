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
            GotIt(s);
            s.WaitUntil(() => FindTip(s, TuneText) is null, Bounded.Io, "the tune tip to close");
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
        UiToolbar.WaitReady(s);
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
