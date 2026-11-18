// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using ZeeSDR.Shell.Waterfall;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class PersistedPalettesTests
{
    private static string Palette(string name) =>
        "{\"name\":\"" + name + "\",\"stops\":[[0,\"#000000\"],[1,\"#FFFFFF\"]]}";

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void TheFirst32ByNameAreRead()
    {
        string dir = TestPaths.NewTempDir("pal-order");
        var start = new DateTime(2026, 1, 1, 0, 0, 0, DateTimeKind.Utc);
        for (int i = 39; i >= 0; i--)
        {
            // Written in reverse name order with reverse times, so neither listing nor time order equals name order.
            string name = "p" + i.ToString("D2", CultureInfo.InvariantCulture);
            string path = Path.Combine(dir, name + ".json");
            File.WriteAllText(path, Palette(name));
            File.SetLastWriteTimeUtc(path, start.AddMinutes(40 - i));
        }

        File.WriteAllText(Path.Combine(dir, "notes.txt"), "not a palette");
        var log = new List<string>();

        IReadOnlyList<string> read = PersistedPalettes.Read(dir, log.Add);

        Assert.HasCount(32, read);
        for (int i = 0; i < 32; i++)
        {
            StringAssert.Contains(read[i], "\"p" + i.ToString("D2", CultureInfo.InvariantCulture) + "\"");
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void MissingFolderAndOversizedFilesAreSkipped()
    {
        Assert.IsEmpty(PersistedPalettes.Read(Path.Combine(Path.GetTempPath(), "zee-no-palettes-" + Guid.NewGuid().ToString("N")), _ => { }));

        string dir = TestPaths.NewTempDir("pal-big");
        File.WriteAllText(Path.Combine(dir, "a.json"), Palette("A"));
        using (FileStream f = File.Create(Path.Combine(dir, "b.json")))
        {
            f.SetLength((4 * 1024 * 1024) + 1);
        }

        IReadOnlyList<string> read = PersistedPalettes.Read(dir, _ => { });
        Assert.HasCount(1, read);
        StringAssert.Contains(read[0], "\"A\"");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void MarkBadRenamesOnlyTheRefusedPalette()
    {
        string dir = TestPaths.NewTempDir("pal-bad-ζ");
        string bad = Palette("Bröken");
        File.WriteAllText(Path.Combine(dir, "bröken.json"), bad);
        File.WriteAllText(Path.Combine(dir, "good.json"), Palette("Good"));
        var log = new List<string>();

        int marked = PersistedPalettes.MarkBad(dir, bad, log.Add);

        Assert.AreEqual(1, marked);
        Assert.IsFalse(File.Exists(Path.Combine(dir, "bröken.json")));
        Assert.IsTrue(File.Exists(Path.Combine(dir, "bröken.json.bad")), "kept for the user, but no longer loaded");
        Assert.IsTrue(File.Exists(Path.Combine(dir, "good.json")));
        Assert.IsTrue(log.Any(l => l.Contains("bröken.json", StringComparison.Ordinal)), string.Join(" | ", log));
        IReadOnlyList<string> read = PersistedPalettes.Read(dir, _ => { });
        Assert.HasCount(1, read);
        StringAssert.Contains(read[0], "\"Good\"");

        // Again (an older .bad is replaced), and a missing folder is not an error.
        File.WriteAllText(Path.Combine(dir, "bröken.json"), bad);
        Assert.AreEqual(1, PersistedPalettes.MarkBad(dir, bad, _ => { }));
        Assert.AreEqual(0, PersistedPalettes.MarkBad(Path.Combine(dir, "missing"), bad, _ => { }));
    }
}
