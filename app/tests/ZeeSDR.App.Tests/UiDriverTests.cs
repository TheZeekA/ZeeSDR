// SPDX-License-Identifier: GPL-3.0-or-later
using FlaUI.Core.Input;
using FlaUI.Core.WindowsAPI;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.App.Tests;

/// <summary>
/// The driver dialog in the real window (Task 16). The test never invokes Install driver: no test launches the elevated
/// helper or shows a UAC prompt.
/// </summary>
[TestClass]
public sealed class UiDriverTests
{
    public TestContext TestContext { get; set; } = null!;

    /// <summary>
    /// The palette's "Install the RTL-SDR driver" opens the dialog, which explains first that Windows will ask; "Show me
    /// how to do it myself" shows the Zadig steps.
    /// </summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void DialogExplainsBeforeElevating()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);

        UiPaletteTests.Open(s);
        Keyboard.Type("Install the RTL-SDR driver");
        UiPaletteTests.WaitFirstResult(s, "Install the RTL-SDR driver");
        Keyboard.Type(VirtualKeyShort.ENTER);

        s.FindAnywhere(AutomationIds.DriverDialog, Bounded.Io);
        string explanation = "";
        s.WaitUntil(() => (explanation = s.TryFindAnywhere(AutomationIds.DriverExplanation)?.Name ?? "").Contains("Windows will ask", StringComparison.Ordinal),
            Bounded.Io, $"the explanation to say Windows will ask (says '{explanation}')");
        Assert.IsNotNull(s.TryFindAnywhere(AutomationIds.DriverInstallButton), "Install driver is offered (and not clicked by this test)");

        s.FindAnywhere(AutomationIds.DriverGuidanceButton, Bounded.Io).Patterns.Invoke.Pattern.Invoke();
        string guidance = "";
        s.WaitUntil(() => (guidance = s.TryFindAnywhere(AutomationIds.DriverGuidance)?.Name ?? "").Contains("Zadig", StringComparison.Ordinal),
            Bounded.Io, $"the guidance to show the Zadig steps (shows '{guidance}')");

        Keyboard.Type(VirtualKeyShort.ESCAPE); // the dialog's Close (Esc), never the window's caption button of the same name
        s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.DriverDialog) is null, Bounded.Io, "the driver dialog to close");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }
}
