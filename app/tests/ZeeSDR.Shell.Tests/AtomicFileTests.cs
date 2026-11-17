// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Storage;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class AtomicFileTests
{
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void WritesAndReplaces()
    {
        string dir = TestPaths.NewTempDir("atomic");
        string p = Path.Combine(dir, "sub", "a.json");
        AtomicFile.WriteAllText(p, "one");
        AtomicFile.WriteAllText(p, "two ζ");
        Assert.AreEqual("two ζ", AtomicFile.ReadAllTextBounded(p));
        Assert.AreEqual(1, Directory.GetFiles(Path.Combine(dir, "sub")).Length);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NoTempLeftOnFailure()
    {
        string dir = TestPaths.NewTempDir("atomic");
        string p = Path.Combine(dir, "target");
        Directory.CreateDirectory(p); // a directory at the target path makes the final move fail
        Exception? ex = null;
        try
        {
            AtomicFile.WriteAllText(p, "x");
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            ex = e;
        }

        Assert.IsNotNull(ex, "the write fails");
        Assert.AreEqual(0, Directory.GetFiles(dir).Length, "no temp file is left behind");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ReadRefusesOversize()
    {
        string dir = TestPaths.NewTempDir("atomic");
        string p = Path.Combine(dir, "big.json");
        File.WriteAllBytes(p, new byte[5 << 20]);
        Assert.ThrowsExactly<InvalidDataException>(() => AtomicFile.ReadAllTextBounded(p));
        Assert.IsNull(AtomicFile.ReadAllTextBounded(Path.Combine(dir, "missing.json")));
    }
}
