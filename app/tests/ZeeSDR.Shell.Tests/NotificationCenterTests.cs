// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class NotificationCenterTests
{
    private static string[] A(params string[] items) => items;

    private static ShellNotification N(string id, string title = "t") =>
        new(id, NotificationSeverity.Warning, title, "m", []);

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void OnePerIdMaxThree()
    {
        var c = new NotificationCenter();
        c.Show(N("a"));
        c.Show(N("b"));
        c.Show(N("c"));
        CollectionAssert.AreEqual(A("c", "b", "a"), c.Visible.Select(n => n.Id).ToArray(), "newest first");

        c.Show(N("a", "again"));
        CollectionAssert.AreEqual(A("a", "c", "b"), c.Visible.Select(n => n.Id).ToArray(), "one per id, moved to the top");
        Assert.AreEqual("again", c.Visible[0].Title, "the newer one replaces it");

        c.Show(N("d"));
        CollectionAssert.AreEqual(A("d", "a", "c"), c.Visible.Select(n => n.Id).ToArray(), "at most three: the oldest goes");

        c.Dismiss("a");
        CollectionAssert.AreEqual(A("d", "c"), c.Visible.Select(n => n.Id).ToArray());
        c.Dismiss("unknown");
        Assert.HasCount(2, c.Visible);
    }
}
