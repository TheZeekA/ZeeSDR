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

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void DailyFileStopsAtItsLimit()
    {
        // Final review M11: a module logging in a loop must not grow the day's file without bound.
        string dir = TestPaths.NewTempDir("log");
        var time = new FakeTimeProvider(new DateTimeOffset(2026, 11, 17, 9, 0, 0, TimeSpan.Zero));
        var log = new FileLog(dir, time) { MaxBytesPerDay = 2000 };
        for (int i = 0; i < 200; i++)
        {
            log.Warn("device error " + i);
        }

        string file = Path.Combine(dir, "zeesdr-20261117.log");
        string[] lines = File.ReadAllLines(file);
        Assert.IsLessThan(2000 + 200, new FileInfo(file).Length);
        StringAssert.Contains(lines[^1], FileLog.LimitReached);
        Assert.AreEqual(1, lines.Count(l => l.Contains(FileLog.LimitReached, StringComparison.Ordinal)));

        time.Advance(TimeSpan.FromDays(1));
        log.Info("a new day");
        StringAssert.Contains(File.ReadAllText(Path.Combine(dir, "zeesdr-20261118.log")), "a new day");
    }
}
