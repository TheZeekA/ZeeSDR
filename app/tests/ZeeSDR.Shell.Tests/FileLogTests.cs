// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.Extensions.Time.Testing;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class FileLogTests
{
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void WritesFormattedUtf8Lines()
    {
        string dir = TestPaths.NewTempDir("log");
        var time = new FakeTimeProvider(new DateTimeOffset(2026, 11, 17, 9, 30, 5, 123, TimeSpan.Zero));
        var log = new FileLog(dir, time);
        log.Info("hello Zoë\nsecond");
        log.Warn("w");
        log.Error("e");
        string[] lines = File.ReadAllLines(Path.Combine(dir, "zeesdr-20261117.log"));
        Assert.AreEqual(3, lines.Length);
        StringAssert.StartsWith(lines[0], "2026-11-17 09:30:05.123 [INFO] hello Zoë");
        StringAssert.Contains(lines[1], "[WARN] w");
        StringAssert.Contains(lines[2], "[ERROR] e");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void KeepsNewestSeven()
    {
        string dir = TestPaths.NewTempDir("log");
        var time = new FakeTimeProvider(new DateTimeOffset(2026, 11, 1, 12, 0, 0, TimeSpan.Zero));
        var log = new FileLog(dir, time);
        for (int i = 0; i < 9; i++)
        {
            log.Info("day " + i);
            time.Advance(TimeSpan.FromDays(1));
        }

        string[] names = Directory.GetFiles(dir, "zeesdr-*.log").Select(f => Path.GetFileName(f)).Order().ToArray();
        Assert.AreEqual(7, names.Length);
        Assert.AreEqual("zeesdr-20261103.log", names[0]);
        Assert.AreEqual("zeesdr-20261109.log", names[6]);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ConcurrentWritersDoNotThrow()
    {
        string dir = TestPaths.NewTempDir("log");
        var log = new FileLog(dir, TimeProvider.System);
        var errors = new List<Exception>();
        var threads = Enumerable.Range(0, 8).Select(t => new Thread(() =>
        {
            try
            {
                for (int i = 0; i < 100; i++)
                {
                    log.Info($"t{t} #{i}");
                }
            }
            catch (Exception e)
            {
                lock (errors)
                {
                    errors.Add(e);
                }
            }
        })).ToList();
        threads.ForEach(t => t.Start());
        foreach (Thread t in threads)
        {
            Assert.IsTrue(t.Join(Bounded.Io), "writer thread hung");
        }

        Assert.AreEqual(0, errors.Count);
        string file = Directory.GetFiles(dir, "zeesdr-*.log").Single();
        Assert.AreEqual(800, File.ReadAllLines(file).Length);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NeverThrowsOnBadDirectory()
    {
        string dir = TestPaths.NewTempDir("log");
        string blocker = Path.Combine(dir, "file");
        File.WriteAllText(blocker, "x");
        var log = new FileLog(Path.Combine(blocker, "logs"), TimeProvider.System); // the parent is a file
        log.Error("still fine");
    }

    private static string[] Parts(string dir) =>
        [.. Directory.GetFiles(dir, "zeesdr-*.log").Select(f => Path.GetFileName(f)!).Order(StringComparer.Ordinal)];

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RollsToNewPartAtSizeLimit()
    {
        // 5a P13: parts of at most MaxBytesPerPart, zeesdr-YYYYMMDD.log, -2, -3, -4.
        string dir = TestPaths.NewTempDir("log");
        var time = new FakeTimeProvider(new DateTimeOffset(2026, 11, 20, 9, 0, 0, TimeSpan.Zero));
        var log = new FileLog(dir, time) { MaxBytesPerPart = 1024 };
        string text = new('x', 60);
        for (int i = 0; i < 3 * 1024 / 100; i++)
        {
            log.Info(text);
        }

        CollectionAssert.AreEqual((string[])["zeesdr-20261120-2.log", "zeesdr-20261120-3.log", "zeesdr-20261120.log"], Parts(dir));
        foreach (string p in Parts(dir))
        {
            Assert.IsLessThanOrEqualTo(1024L, new FileInfo(Path.Combine(dir, p)).Length, p);
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ErrorsWrittenPastInfoCap()
    {
        // After the fourth part fills, only WARN and ERROR lines go on, into the reserve, then one closing line.
        string dir = TestPaths.NewTempDir("log");
        var time = new FakeTimeProvider(new DateTimeOffset(2026, 11, 20, 9, 0, 0, TimeSpan.Zero));
        var log = new FileLog(dir, time) { MaxBytesPerPart = 1024, ReserveBytes = 512 };
        for (int i = 0; i < 80; i++)
        {
            log.Info(new string('i', 60));
        }

        Assert.HasCount(4, Parts(dir), "four parts a day");
        string last = Path.Combine(dir, "zeesdr-20261120-4.log");
        log.Info("dropped info");
        log.Error("kept error");
        string text = File.ReadAllText(last);
        Assert.DoesNotContain("dropped info", text);
        StringAssert.Contains(text, "kept error");

        for (int i = 0; i < 40; i++)
        {
            log.Error("error " + i);
        }

        string[] lines = File.ReadAllLines(last);
        Assert.AreEqual(1, lines.Count(l => l.Contains(FileLog.LimitReached, StringComparison.Ordinal)), "one closing line");
        StringAssert.Contains(lines[^1], FileLog.LimitReached);
        Assert.IsLessThanOrEqualTo(1024L + 512 + 200, new FileInfo(last).Length, "the reserve, plus the closing line");
        Assert.HasCount(4, Parts(dir), "never a fifth part");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void PrunesToTotalBudget()
    {
        // The newest 7 days, at most MaxTotalBytes; oldest first; never the file in use.
        string dir = TestPaths.NewTempDir("log");
        var time = new FakeTimeProvider(new DateTimeOffset(2026, 11, 1, 9, 0, 0, TimeSpan.Zero));
        var log = new FileLog(dir, time) { MaxBytesPerPart = 1024, MaxTotalBytes = 5 * 1024 };
        for (int day = 0; day < 10; day++)
        {
            for (int i = 0; i < 2 * 1024 / 100; i++)
            {
                log.Info(new string('d', 60));
            }

            time.Advance(TimeSpan.FromDays(1));
        }

        log.Info("today");
        string[] parts = Parts(dir);
        long total = parts.Sum(p => new FileInfo(Path.Combine(dir, p)).Length);
        Assert.IsLessThanOrEqualTo(5 * 1024L + 1024, total, string.Join(", ", parts));
        CollectionAssert.Contains(parts, "zeesdr-20261111.log", "the file in use is kept");
        Assert.IsLessThanOrEqualTo(7, parts.Select(p => p[7..15]).Distinct().Count(), "at most 7 days");
        string oldestKept = parts.Select(p => p[7..15]).Min()!;
        Assert.IsGreaterThan(0, string.CompareOrdinal(oldestKept, "20261105"), "the oldest went first: " + string.Join(", ", parts));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void PruneLeavesOtherFilesAlone()
    {
        // Ruling I7: prune matches the part files only.
        string dir = TestPaths.NewTempDir("log");
        File.WriteAllText(Path.Combine(dir, "session.running"), "{}");
        File.WriteAllText(Path.Combine(dir, "zeesdr-notes.log"), "mine");
        File.WriteAllText(Path.Combine(dir, "zeesdr-20200101.log"), "old");
        var log = new FileLog(dir, new FakeTimeProvider(new DateTimeOffset(2026, 11, 20, 9, 0, 0, TimeSpan.Zero))) { MaxTotalBytes = 10 };
        log.Info("x");
        Assert.IsTrue(File.Exists(Path.Combine(dir, "session.running")));
        Assert.IsTrue(File.Exists(Path.Combine(dir, "zeesdr-notes.log")));
        Assert.IsFalse(File.Exists(Path.Combine(dir, "zeesdr-20200101.log")));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void MidnightStartsNewDay()
    {
        string dir = TestPaths.NewTempDir("log");
        var time = new FakeTimeProvider(new DateTimeOffset(2026, 11, 20, 23, 59, 59, TimeSpan.Zero));
        var log = new FileLog(dir, time) { MaxBytesPerPart = 1024, ReserveBytes = 0 };
        for (int i = 0; i < 80; i++)
        {
            log.Info(new string('i', 60)); // today is full
        }

        time.Advance(TimeSpan.FromSeconds(2));
        log.Info("after midnight");
        StringAssert.Contains(File.ReadAllText(Path.Combine(dir, "zeesdr-20261121.log")), "after midnight");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void UnhandledLineIsFlushed()
    {
        string dir = TestPaths.NewTempDir("log");
        var log = new FileLog(dir, new FakeTimeProvider(new DateTimeOffset(2026, 11, 20, 9, 0, 0, TimeSpan.Zero)));
        log.Error("unhandled exception: boom", flushToDisk: true);
        StringAssert.Contains(File.ReadAllText(Path.Combine(dir, "zeesdr-20261120.log")), "[ERROR] unhandled exception: boom");
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    [System.Runtime.Versioning.SupportedOSPlatform("windows")]
    public void ReadOnlyFolderNeverThrows()
    {
        string dir = TestPaths.NewTempDir("log");
        var time = new FakeTimeProvider(new DateTimeOffset(2026, 11, 20, 9, 0, 0, TimeSpan.Zero));
        var log = new FileLog(dir, time);
        log.Info("before");
        var info = new DirectoryInfo(dir);
        System.Security.AccessControl.DirectorySecurity acl = info.GetAccessControl();
        var deny = new System.Security.AccessControl.FileSystemAccessRule(
            System.Security.Principal.WindowsIdentity.GetCurrent().User!,
            System.Security.AccessControl.FileSystemRights.WriteData | System.Security.AccessControl.FileSystemRights.AppendData
                | System.Security.AccessControl.FileSystemRights.CreateFiles,
            System.Security.AccessControl.InheritanceFlags.ContainerInherit | System.Security.AccessControl.InheritanceFlags.ObjectInherit,
            System.Security.AccessControl.PropagationFlags.None, System.Security.AccessControl.AccessControlType.Deny);
        acl.AddAccessRule(deny);
        info.SetAccessControl(acl);
        try
        {
            log.Error("while read-only");
            log.Info("while read-only");
        }
        finally
        {
            acl.RemoveAccessRule(deny);
            info.SetAccessControl(acl);
        }

        log.Info("after");
        StringAssert.Contains(File.ReadAllText(Path.Combine(dir, "zeesdr-20261120.log")), "after", "logging resumes once it is writable again");
    }
}
