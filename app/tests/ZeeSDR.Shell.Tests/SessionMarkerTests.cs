// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Storage;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

/// <summary>
/// The unclean-exit marker (5a P13, ruling I7): <c>logs\session.running</c> holds the PID, the process start time and the
/// boot time. A run counts as unclean only if that PID isn't running with that start time and it started after the
/// current boot.
/// </summary>
[TestClass]
public class SessionMarkerTests
{
    private static readonly DateTimeOffset Boot = new(2026, 11, 20, 8, 0, 0, TimeSpan.Zero);
    private static readonly SessionIdentity First = new(4242, Boot.AddHours(1));
    private static readonly SessionIdentity Second = new(5151, Boot.AddHours(2));

    private static bool NoneRunning(int pid, DateTimeOffset started) => false;

    [TestMethod]
    public void UncleanExitDetectedOnce()
    {
        string dir = TestPaths.NewTempDir("marker");
        SessionMarker a = SessionMarker.Begin(dir, First, NoneRunning, Boot);
        Assert.IsFalse(a.PreviousEndedUnexpectedly, "nothing before it");
        Assert.IsTrue(File.Exists(Path.Combine(dir, SessionMarker.FileName)));

        // a never ends (a crash): the next session sees it, once.
        SessionMarker b = SessionMarker.Begin(dir, Second, NoneRunning, Boot);
        Assert.IsTrue(b.PreviousEndedUnexpectedly);
        Assert.AreEqual(First.Started, b.PreviousStart);
        b.EndCleanly();
        Assert.IsFalse(File.Exists(Path.Combine(dir, SessionMarker.FileName)), "a clean end removes it");

        SessionMarker c = SessionMarker.Begin(dir, First with { Started = Boot.AddHours(3) }, NoneRunning, Boot);
        Assert.IsFalse(c.PreviousEndedUnexpectedly, "the previous one ended cleanly");
    }

    [TestMethod]
    public void RunningSessionIsNotUnclean()
    {
        // A second instance with another config root shares nothing, but a marker whose process still runs is never unclean.
        string dir = TestPaths.NewTempDir("marker");
        SessionMarker.Begin(dir, First, NoneRunning, Boot);
        SessionMarker b = SessionMarker.Begin(dir, Second, (pid, started) => pid == First.Pid && started == First.Started, Boot);
        Assert.IsFalse(b.PreviousEndedUnexpectedly);
    }

    [TestMethod]
    public void ReusedPidWithAnotherStartIsUnclean()
    {
        string dir = TestPaths.NewTempDir("marker");
        SessionMarker.Begin(dir, First, NoneRunning, Boot);
        SessionMarker b = SessionMarker.Begin(dir, Second, (pid, started) => pid == First.Pid && started == First.Started.AddMinutes(5), Boot);
        Assert.IsTrue(b.PreviousEndedUnexpectedly, "the PID is someone else's now");
    }

    [TestMethod]
    public void SessionFromBeforeTheBootIsNotUnclean()
    {
        // The machine restarted (or lost power) under it: not ZeeSDR's crash to report.
        string dir = TestPaths.NewTempDir("marker");
        SessionMarker.Begin(dir, First, NoneRunning, Boot);
        SessionMarker b = SessionMarker.Begin(dir, Second with { Started = Boot.AddDays(1) }, NoneRunning, Boot.AddDays(1).AddMinutes(-5));
        Assert.IsFalse(b.PreviousEndedUnexpectedly);
    }

    [TestMethod]
    public void CorruptMarkerIgnored()
    {
        string dir = TestPaths.NewTempDir("marker");
        File.WriteAllText(Path.Combine(dir, SessionMarker.FileName), "{not json");
        SessionMarker b = SessionMarker.Begin(dir, Second, NoneRunning, Boot);
        Assert.IsFalse(b.PreviousEndedUnexpectedly);
        Assert.IsNull(b.PreviousStart);
        File.WriteAllText(Path.Combine(dir, SessionMarker.FileName), "{\"pid\": \"x\"}");
        Assert.IsFalse(SessionMarker.Begin(dir, Second, NoneRunning, Boot).PreviousEndedUnexpectedly);
    }

    [TestMethod]
    public void EndCleanlyKeepsAnotherSessionsMarker()
    {
        string dir = TestPaths.NewTempDir("marker");
        SessionMarker a = SessionMarker.Begin(dir, First, NoneRunning, Boot);
        SessionMarker.Begin(dir, Second, (_, _) => true, Boot); // another session took the marker over
        a.EndCleanly();
        Assert.IsTrue(File.Exists(Path.Combine(dir, SessionMarker.FileName)), "only its own marker is removed");
    }

    [TestMethod]
    public void NeverThrowsOnBadFolder()
    {
        string dir = TestPaths.NewTempDir("marker");
        string blocker = Path.Combine(dir, "file");
        File.WriteAllText(blocker, "x");
        SessionMarker m = SessionMarker.Begin(Path.Combine(blocker, "logs"), First, NoneRunning, Boot);
        Assert.IsFalse(m.PreviousEndedUnexpectedly);
        m.EndCleanly();
    }

    [TestMethod]
    public void CurrentProcessIsRunning()
    {
        SessionIdentity me = SessionIdentity.Current();
        Assert.IsTrue(SessionMarker.IsRunning(me.Pid, me.Started));
        Assert.IsFalse(SessionMarker.IsRunning(me.Pid, me.Started.AddMinutes(-10)), "another start time");
        Assert.IsLessThan(DateTimeOffset.Now, SessionMarker.BootTime());
    }
}
