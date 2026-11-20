// SPDX-License-Identifier: GPL-3.0-or-later
using FlaUI.Core.AutomationElements;

namespace ZeeSDR.App.Tests;

/// <summary>The pseudo-locale (<c>qps-ploc</c>) in the real app (5a P10): every word on screen is a pseudo segment.</summary>
[TestClass]
public sealed class UiLocalisationTests
{
    public TestContext TestContext { get; set; } = null!;

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void PseudoAuditPasses()
    {
        (int code, string[] lines, string diag) = SelfTestRun.Steps("--self-test-steps a11y-audit,pseudo-audit --ui-language qps-ploc", 120, TestContext.CancellationToken);
        Assert.IsTrue(lines.Any(l => l.StartsWith("PASS pseudo-audit", StringComparison.Ordinal)), diag);
        CollectionAssert.Contains(lines, "PASS pseudo-audit", diag);
        CollectionAssert.Contains(lines, "PASS a11y-audit", diag);
        Assert.AreEqual(0, code, diag);
    }

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void PseudoTextVisible()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("--ui-language qps-ploc", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        AutomationElement start = s.Find(AutomationIds.StartButton, TimeSpan.FromSeconds(30));
        StringAssert.StartsWith(start.Name, "［", "the Start button's name is a pseudo segment: " + start.Name);
    }
}
