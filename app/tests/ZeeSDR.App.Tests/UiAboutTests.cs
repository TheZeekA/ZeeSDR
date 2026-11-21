// SPDX-License-Identifier: GPL-3.0-or-later
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Input;
using FlaUI.Core.WindowsAPI;

namespace ZeeSDR.App.Tests;

/// <summary>The About box v2 in the real window (5a Task 12, P14).</summary>
[TestClass]
public sealed class UiAboutTests
{
    private static readonly TimeSpan FindTimeout = UiPaletteTests.FindTimeout;
    private static readonly TimeSpan ReactTimeout = UiPaletteTests.ReactTimeout;

    public TestContext TestContext { get; set; } = null!;

    private static void OpenAbout(UiSession s)
    {
        // A real click on the status line (it does nothing) gives the window the keyboard: a run started from a
        // non-interactive shell may not get the foreground for its first key presses (Ctrl+K went nowhere).
        s.Find(AutomationIds.StatusMessage, FindTimeout).Click();
        UiPaletteTests.Open(s);
        Keyboard.Type("about");
        UiPaletteTests.WaitFirstResult(s, "About ZeeSDR");
        Keyboard.Type(VirtualKeyShort.ENTER);
        s.FindAnywhere(AutomationIds.AboutVersion, FindTimeout);
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void ShowsVersionAndLinks()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiSettingsTests.WaitReady(s);
        OpenAbout(s);

        AutomationElement version = s.FindAnywhere(AutomationIds.AboutVersion, FindTimeout);
        StringAssert.Matches(version.Name, new System.Text.RegularExpressions.Regex(@"^Version \S+ \((build [0-9a-f]{7,12}|development build)\)$"), version.Name);
        foreach ((string id, string name) in new[]
        {
            (AutomationIds.AboutLicences, "Open source licences"), (AutomationIds.AboutSource, "Get the source code"),
            (AutomationIds.AboutLogFolder, "Open log folder"), (AutomationIds.AboutCopyDetails, "Copy details"),
        })
        {
            AutomationElement b = s.FindAnywhere(id, FindTimeout);
            Assert.AreEqual(name, b.Name, id);
            Assert.IsTrue(b.Properties.IsKeyboardFocusable.ValueOrDefault || !b.IsEnabled, $"{id} can take the focus");
        }

        TestClipboard.SetText("sentinel");
        s.FindAnywhere(AutomationIds.AboutCopyDetails, FindTimeout).Patterns.Invoke.Pattern.Invoke();
        string text = "";
        s.WaitUntil(() => (text = TestClipboard.GetText() ?? "") != "sentinel", ReactTimeout, "the details on the clipboard");
        StringAssert.Contains(text, "Engine ABI 3");
        StringAssert.Contains(text, "Renderer ABI 3");
        StringAssert.Contains(text, "Windows " + Environment.OSVersion.Version.Major);
        StringAssert.Contains(text, @"Log folder: <--config-root>\logs", "a test runs with --config-root");
        StringAssert.Contains(text, "Developed by Teddy Jones, teddyjones@outlook.co.nz");
        Assert.DoesNotContain(Environment.UserName, text.Replace("teddyjones@outlook.co.nz", "").Replace("Teddy Jones", ""), "never the user name (the author's own contact line aside)");
    }

    /// <summary>Owner request (0.2.0-beta.10): the SDR++ credit is visible in the About box, with a link.</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void ShowsTheSdrppCreditAndLink()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiSettingsTests.WaitReady(s);
        OpenAbout(s);

        AutomationElement credit = s.FindAnywhere(AutomationIds.AboutCredit, FindTimeout);
        StringAssert.Contains(credit.Name, "Alexandre Rouma");
        StringAssert.Contains(credit.Name, "SDR++");
        AutomationElement link = s.FindAnywhere(AutomationIds.AboutCreditLink, FindTimeout);
        Assert.AreEqual("SDR++ on GitHub", link.Name);
        Assert.IsTrue(link.IsEnabled);
        AutomationElement project = s.FindAnywhere(AutomationIds.AboutProjectLink, FindTimeout);
        Assert.AreEqual("ZeeSDR on GitHub", project.Name);
        Assert.IsTrue(project.IsEnabled);
    }

    /// <summary>Owner request (0.2.0-beta.7): a visible About button in the main window opens the box with the author and contact.</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void AboutButtonShowsAuthorAndEmail()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiSettingsTests.WaitReady(s);

        AutomationElement button = s.Find(AutomationIds.AboutButton, FindTimeout);
        Assert.AreEqual("About ZeeSDR", button.Name);
        button.Patterns.Invoke.Pattern.Invoke();
        s.FindAnywhere(AutomationIds.AboutVersion, FindTimeout);

        Assert.AreEqual("Developed by Teddy Jones", s.FindAnywhere(AutomationIds.AboutAuthor, FindTimeout).Name);
        Assert.AreEqual("teddyjones@outlook.co.nz", s.FindAnywhere(AutomationIds.AboutEmail, FindTimeout).Name);
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void MissingNoticesDisableTheirButtons()
    {
        // A development build has no THIRD-PARTY-NOTICES.txt or SOURCE.txt beside ZeeSDR.exe (package.ps1 writes them).
        UiSession.RequireDesktop();
        string appDir = Path.GetDirectoryName(ZeeSDR.Tests.Shared.TestPaths.AppExe)!;
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiSettingsTests.WaitReady(s);
        OpenAbout(s);
        foreach ((string id, string file, string why) in new[]
        {
            (AutomationIds.AboutLicences, "THIRD-PARTY-NOTICES.txt", "The licence notices file isn't in this copy of ZeeSDR."),
            (AutomationIds.AboutSource, "SOURCE.txt", "The source code notice isn't in this copy of ZeeSDR."),
        })
        {
            AutomationElement b = s.FindAnywhere(id, FindTimeout);
            bool present = File.Exists(Path.Combine(appDir, file));
            Assert.AreEqual(present, b.IsEnabled, $"{id}: enabled only when {file} is there");
            if (!present)
            {
                Assert.AreEqual(why, b.HelpText, "the reason is the help text");
            }
        }
    }
}
