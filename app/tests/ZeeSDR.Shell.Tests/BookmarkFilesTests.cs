// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text;
using ZeeSDR.Shell.Bookmarks;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Waterfall;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class BookmarkFilesTests
{
    private static string Fixture(string name) => Path.Combine(AppContext.BaseDirectory, "Fixtures", "lists", name);

    private static string Temp(string name, byte[] bytes)
    {
        string path = Path.Combine(TestPaths.NewTempDir("bmf"), name);
        File.WriteAllBytes(path, bytes);
        return path;
    }

    private static string Temp(string name, string text) => Temp(name, new UTF8Encoding(false).GetBytes(text));

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SdrppRoundTrip()
    {
        BookmarkImport first = BookmarkFiles.Read(Fixture("sdrpp-fm.json"), "Imported");
        Assert.AreEqual(0, first.Skipped);
        CollectionAssert.AreEqual((string[])["FM", "Marine", "Airband"], first.Lists.Select(l => l.Name).ToArray());
        Assert.AreEqual("WFM", first.Lists[0].Bookmarks[0].Mode);
        Assert.AreEqual("NFM", first.Lists[1].Bookmarks[0].Mode);
        Assert.AreEqual("AM", first.Lists[2].Bookmarks[0].Mode);
        Assert.IsFalse(first.Lists[1].Shown);

        string written = BookmarkFiles.Write(first.Lists, BookmarkFileFormat.SdrppFrequencyManager);
        StringAssert.Contains(written, "\"selectedList\": \"FM\"");
        StringAssert.Contains(written, "\"bookmarkDisplayMode\": 1");
        BookmarkImport again = BookmarkFiles.Parse(written, BookmarkFileFormat.SdrppFrequencyManager, "Imported");
        Assert.HasCount(first.Lists.Count, again.Lists);
        for (int i = 0; i < first.Lists.Count; i++)
        {
            Assert.AreEqual(first.Lists[i].Name, again.Lists[i].Name);
            Assert.AreEqual(first.Lists[i].Shown, again.Lists[i].Shown);
            CollectionAssert.AreEqual(first.Lists[i].Bookmarks.Select(b => (b.Name, b.FrequencyHz, b.Mode, b.BandwidthHz)).ToArray(),
                again.Lists[i].Bookmarks.Select(b => (b.Name, b.FrequencyHz, b.Mode, b.BandwidthHz)).ToArray());
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SdrppDuplicateNamesDisambiguatedOnWrite()
    {
        BookmarkList l = new("L", true,
        [
            new Bookmark("Base", 1e6, null, null, "L"),
            new Bookmark("Base", 2e6, 5000, "AM", "L"),
            new Bookmark("Base (2)", 3e6, null, "RAW", "L"),
        ]);
        string written = BookmarkFiles.Write([l], BookmarkFileFormat.SdrppFrequencyManager);
        BookmarkImport back = BookmarkFiles.Parse(written, BookmarkFileFormat.SdrppFrequencyManager, "x");
        CollectionAssert.AreEqual((string[])["Base", "Base (2)", "Base (2) (2)"], back.Lists[0].Bookmarks.Select(b => b.Name).ToArray());
        Bookmark first = back.Lists[0].Bookmarks[0];
        Assert.AreEqual("NFM", first.Mode, "no mode: written as NFM");
        Assert.AreEqual(12500.0, first.BandwidthHz, "and NFM's bandwidth when it had none");
        Assert.AreEqual(5000.0, back.Lists[0].Bookmarks[1].BandwidthHz);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SdrppBadModeAndFrequencySkipped()
    {
        const string json = "{\"lists\":{\"L\":{\"showOnWaterfall\":true,\"bookmarks\":{"
            + "\"ok\":{\"frequency\":100000000,\"bandwidth\":12500,\"mode\":99},"
            + "\"huge\":{\"frequency\":1e300,\"bandwidth\":12500,\"mode\":0},"
            + "\"neg\":{\"frequency\":-5,\"bandwidth\":12500,\"mode\":0},"
            + "\"text\":{\"frequency\":\"x\",\"bandwidth\":12500,\"mode\":0}}}}}";
        BookmarkImport r = BookmarkFiles.Parse(json, BookmarkFileFormat.SdrppFrequencyManager, "x");
        Assert.AreEqual(3, r.Skipped);
        Bookmark ok = r.Lists.Single().Bookmarks.Single();
        Assert.IsNull(ok.Mode);
        Assert.IsTrue(r.Warnings.Any(w => w.Contains("mode", StringComparison.OrdinalIgnoreCase)), string.Join("\n", r.Warnings));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ZeeSdrRoundTrip()
    {
        BookmarkImport r = BookmarkFiles.Read(Fixture("zeesdr-two-lists.json"), "x");
        Assert.HasCount(2, r.Lists);
        BookmarkList marine = r.Lists[0];
        Assert.AreEqual("#F59E0B", marine.Color);
        Assert.AreEqual("Distress and calling", marine.Bookmarks[0].Notes);
        Assert.AreEqual(12500.0, marine.Bookmarks[0].BandwidthHz);
        Assert.AreEqual("Marine VHF", marine.Bookmarks[0].List);
        Assert.AreEqual("AM", r.Lists[1].Bookmarks[0].Mode);

        ZeeSdrListFile detail = ZeeSdrListFormat.Parse(File.ReadAllText(Fixture("zeesdr-two-lists.json")), "x");
        Assert.AreEqual("Ship channels", detail.Entries[0].Description);
        CollectionAssert.AreEqual((string[])["NZ", "AU"], detail.Entries[0].Regions.ToArray());

        string written = BookmarkFiles.Write(r.Lists, BookmarkFileFormat.ZeeSdr);
        StringAssert.Contains(written, "\"schema\": \"zeesdr-bookmarks/1\"");
        Assert.IsFalse(written.Contains("generator", StringComparison.Ordinal), "only known fields are written");
        BookmarkImport back = BookmarkFiles.Parse(written, BookmarkFileFormat.ZeeSdr, "x");
        Assert.HasCount(2, back.Lists);
        for (int i = 0; i < 2; i++)
        {
            Assert.AreEqual(r.Lists[i].Name, back.Lists[i].Name);
            Assert.AreEqual(r.Lists[i].Color, back.Lists[i].Color);
            Assert.AreEqual(r.Lists[i].Shown, back.Lists[i].Shown);
            CollectionAssert.AreEqual(r.Lists[i].Bookmarks.ToArray(), back.Lists[i].Bookmarks.ToArray());
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CsvColumnsAndUnits()
    {
        const string csv = "Name,Frequency_MHz,Mode,Bandwidth_kHz,Notes\n"
            + "FM,100.3,WFM,200,a note\n";
        BookmarkImport a = BookmarkFiles.Parse(csv, BookmarkFileFormat.Csv, "From CSV");
        Bookmark fm = a.Lists.Single().Bookmarks.Single();
        Assert.AreEqual(100_300_000d, fm.FrequencyHz);
        Assert.AreEqual(200_000d, fm.BandwidthHz);
        Assert.AreEqual("a note", fm.Notes);
        Assert.AreEqual("From CSV", a.Lists[0].Name, "no list column: the fallback list");

        Bookmark khz = BookmarkFiles.Parse("name,frequency_khz\nForty,7100\n", BookmarkFileFormat.Csv, "x").Lists[0].Bookmarks[0];
        Assert.AreEqual(7_100_000d, khz.FrequencyHz);
        Bookmark hz = BookmarkFiles.Parse("name,frequency_hz,bandwidth_hz\nH,446006250,12500\n", BookmarkFileFormat.Csv, "x").Lists[0].Bookmarks[0];
        Assert.AreEqual(446_006_250d, hz.FrequencyHz);
        Assert.AreEqual(12_500d, hz.BandwidthHz);
        BookmarkImport text = BookmarkFiles.Parse("name,frequency,list\nA,100.3M,One\nB,100300k,Two\nC,nope,Two\n", BookmarkFileFormat.Csv, "x");
        Assert.AreEqual(100_300_000d, text.Lists[0].Bookmarks[0].FrequencyHz);
        Assert.AreEqual(100_300_000d, text.Lists[1].Bookmarks[0].FrequencyHz);
        CollectionAssert.AreEqual((string[])["One", "Two"], text.Lists.Select(l => l.Name).ToArray());
        Assert.AreEqual(1, text.Skipped);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CsvRefusesFileWithoutNameOrFrequencyColumn()
    {
        var e = Assert.ThrowsExactly<BookmarkFileException>(() => BookmarkFiles.Parse("title,where\nA,B\n", BookmarkFileFormat.Csv, "x"));
        StringAssert.Contains(e.Message, "name");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CsvSemicolonAndQuotes()
    {
        BookmarkImport r = BookmarkFiles.Read(Fixture("excel-semicolon.csv"), "x");
        BookmarkList fm = r.Lists.Single();
        CollectionAssert.AreEqual((string[])["Hauraki; Auckland", "The \"Rock\"", "Plain"], fm.Bookmarks.Select(b => b.Name).ToArray());
        Assert.AreEqual(99_000_000d, fm.Bookmarks[0].FrequencyHz, "a decimal comma");
        Assert.AreEqual("WFM", fm.Bookmarks[2].Mode, "modes are case-insensitive");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CsvQuotedFieldMaySpanLines()
    {
        BookmarkImport r = BookmarkFiles.Parse("name,frequency_mhz,notes\r\n\"Two\r\nlines\",100,\"note, with comma\"\r\n", BookmarkFileFormat.Csv, "x");
        Bookmark b = r.Lists[0].Bookmarks.Single();
        Assert.AreEqual("Twolines", b.Name, "control characters (CR, LF) are removed from names");
        Assert.AreEqual("note, with comma", b.Notes);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CsvRefusesUtf16()
    {
        string path = Temp("utf16.csv", Encoding.Unicode.GetPreamble().Concat(Encoding.Unicode.GetBytes("name,frequency_mhz\r\nA,100\r\n")).ToArray());
        var e = Assert.ThrowsExactly<BookmarkFileException>(() => BookmarkFiles.Read(path, "x"));
        StringAssert.Contains(e.Message, "UTF-8");
        string noBom = Temp("utf16-nobom.csv", Encoding.Unicode.GetBytes("name,frequency_mhz\r\nA,100\r\n"));
        StringAssert.Contains(Assert.ThrowsExactly<BookmarkFileException>(() => BookmarkFiles.Read(noBom, "x")).Message, "UTF-8");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CsvRefusesOversizedFile()
    {
        byte[] big = new byte[BookmarkFiles.MaxFileBytes + 1];
        Array.Fill(big, (byte)'a');
        string path = Temp("big.csv", big);
        var e = Assert.ThrowsExactly<BookmarkFileException>(() => BookmarkFiles.Read(path, "x"));
        StringAssert.Contains(e.Message, "too large");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ReadMissingFileIsAPlainSentence()
    {
        string path = Path.Combine(TestPaths.NewTempDir("bmf"), "missing.csv");
        var e = Assert.ThrowsExactly<BookmarkFileException>(() => BookmarkFiles.Read(path, "x"));
        Assert.IsFalse(string.IsNullOrWhiteSpace(e.Message));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CsvExportNeutralisesFormulas()
    {
        string[] names = ["=HYPERLINK(\"x\")", "+1", "-2", "@a", "\tTab", "Plain", "'quoted"];
        BookmarkList l = new("=List", true, names.Select((n, i) => new Bookmark(n, 1e6 + (i * 1000), null, "AM", "=List", i == 0 ? "=notes" : null)).ToArray());
        string csv = BookmarkFiles.Write([l], BookmarkFileFormat.Csv);
        Assert.AreEqual('﻿', csv[0], "UTF-8 with a BOM, so Excel reads it right");
        string[] lines = csv.TrimStart('﻿').Split("\r\n", StringSplitOptions.RemoveEmptyEntries);
        Assert.AreEqual("name,frequency_mhz,mode,bandwidth_hz,list,notes", lines[0]);
        StringAssert.StartsWith(lines[1], "\"'=HYPERLINK(\"\"x\"\")\",1.000000,AM,,'=List,'=notes");
        StringAssert.StartsWith(lines[2], "'+1,");
        StringAssert.StartsWith(lines[3], "'-2,");
        StringAssert.StartsWith(lines[4], "'@a,");
        StringAssert.StartsWith(lines[5], "'\tTab,");
        StringAssert.StartsWith(lines[6], "Plain,1.005000,");
        StringAssert.StartsWith(lines[7], "'quoted,", "a leading quote before plain text is left alone");

        BookmarkImport back = BookmarkFiles.Parse(csv, BookmarkFileFormat.Csv, "x");
        CollectionAssert.AreEqual((string[])["=HYPERLINK(\"x\")", "+1", "-2", "@a", "Tab", "Plain", "'quoted"],
            back.Lists[0].Bookmarks.Select(b => b.Name).ToArray(), "the guard is stripped on import, nothing else");
        Assert.AreEqual("=List", back.Lists[0].Name);
        Assert.AreEqual("=notes", back.Lists[0].Bookmarks[0].Notes);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CsvGuardRoundTripsAQuoteBeforeAFormulaStart()
    {
        BookmarkList l = new("L", true, [new Bookmark("'=x", 1e6, null, null, "L"), new Bookmark("'-2", 2e6, null, null, "L")]);
        string csv = BookmarkFiles.Write([l], BookmarkFileFormat.Csv);
        string[] lines = csv.TrimStart('﻿').Split("\r\n", StringSplitOptions.RemoveEmptyEntries);
        StringAssert.StartsWith(lines[1], "''=x,");
        StringAssert.StartsWith(lines[2], "''-2,");
        CollectionAssert.AreEqual((string[])["'=x", "'-2"], BookmarkFiles.Parse(csv, BookmarkFileFormat.Csv, "x").Lists[0].Bookmarks.Select(b => b.Name).ToArray());

        // M9: any number of quotes before a formula start round-trips; quotes before plain text are left alone.
        string[] names = ["''=x", "'''@y", "'plain", "''", "'", "=z"];
        BookmarkList many = new("L", true, [.. names.Select((n, i) => new Bookmark(n, 1e6 * (i + 1), null, null, "L"))]);
        string csv2 = BookmarkFiles.Write([many], BookmarkFileFormat.Csv);
        CollectionAssert.AreEqual(names, BookmarkFiles.Parse(csv2, BookmarkFileFormat.Csv, "x").Lists[0].Bookmarks.Select(b => b.Name).ToArray(), csv2);
        StringAssert.Contains(csv2, "'''=x,", "one guard more");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CsvNumberSeparators()
    {
        static double Hz(string cell, string column = "frequency_hz") =>
            BookmarkFiles.Parse($"name;{column}\nA;{cell}\n", BookmarkFileFormat.Csv, "x").Lists[0].Bookmarks[0].FrequencyHz;

        Assert.AreEqual(7_100_000d, Hz("7,100,000"), "several commas group thousands");
        Assert.AreEqual(7_100_000d, Hz("7.100.000"), "several dots group thousands");
        Assert.AreEqual(1_234_500d, Hz("1,234.5", "frequency_khz"), "both: the last (.) is the decimal separator");
        Assert.AreEqual(1_234_500d, Hz("1.234,5", "frequency_khz"), "both: the last (,) is the decimal separator");
        Assert.AreEqual(99_500_000d, Hz("99,5", "frequency_mhz"), "one comma is a decimal comma");
        Assert.AreEqual(99_500_000d, Hz("99.5", "frequency_mhz"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NamesLoseControlAndBidiCharacters()
    {
        BookmarkImport r = BookmarkFiles.Read(Fixture("huge-names.json"), "x");
        BookmarkList l = r.Lists.Single();
        Assert.AreEqual("EvilList", l.Name);
        Assert.AreEqual("ABCD", l.Bookmarks[0].Name);
        Assert.AreEqual("xy", l.Bookmarks[0].Notes);
        Assert.AreEqual(200, l.Bookmarks[1].Name.Length);
        Assert.AreEqual("a�b", NameSanitizer.Clean("a\ud800b", 200));
        Assert.AreEqual("ab", NameSanitizer.Clean("  a‎‏‪‫‬‭⁧⁨⁩\u007fb\u001f ", 200));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void DetectFormats()
    {
        Assert.AreEqual(BookmarkFileFormat.Csv, BookmarkFiles.Detect("x.CSV", "name,frequency"u8));
        Assert.AreEqual(BookmarkFileFormat.ZeeSdr, BookmarkFiles.Detect("a.json", File.ReadAllBytes(Fixture("zeesdr-two-lists.json"))));
        Assert.AreEqual(BookmarkFileFormat.ZeeSdr, BookmarkFiles.Detect("a.json", File.ReadAllBytes(Fixture("huge-names.json"))));
        Assert.AreEqual(BookmarkFileFormat.SdrppFrequencyManager, BookmarkFiles.Detect("frequency_manager_config.json", File.ReadAllBytes(Fixture("sdrpp-fm.json"))));
        Assert.IsNull(BookmarkFiles.Detect("a.json", "{\"hello\":[1,2,3]}"u8));
        Assert.IsNull(BookmarkFiles.Detect("a.json", "{\"lists\":[]}"u8), "lists must be an object for SDR++");
        Assert.IsNull(BookmarkFiles.Detect("a.json", "not json"u8));
        Assert.IsNull(BookmarkFiles.Detect("a.txt", "name,frequency"u8));
        var e = Assert.ThrowsExactly<BookmarkFileException>(() => BookmarkFiles.Read(Temp("a.json", "{\"hello\":1}"), "x"));
        StringAssert.Contains(e.Message, "isn't a bookmark list");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CapsAt16384()
    {
        var sb = new StringBuilder("name,frequency_hz\n");
        for (int i = 0; i < 20_000; i++)
        {
            sb.Append('b').Append(i.ToString(CultureInfo.InvariantCulture)).Append(',').Append((1_000_000 + i).ToString(CultureInfo.InvariantCulture)).Append('\n');
        }

        BookmarkImport r = BookmarkFiles.Parse(sb.ToString(), BookmarkFileFormat.Csv, "x");
        Assert.AreEqual(16_384, r.Lists.Sum(l => l.Bookmarks.Count));
        Assert.AreEqual(1, r.Warnings.Count(w => w.Contains("16384", StringComparison.Ordinal) || w.Contains("16 384", StringComparison.Ordinal)), string.Join("\n", r.Warnings));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ListsWithTheSameNameMerge()
    {
        const string json = "{\"schema\":\"zeesdr-bookmarks/1\",\"lists\":[{\"name\":\"A\",\"bookmarks\":[{\"name\":\"1\",\"frequency\":1e6}]},{\"name\":\"a\",\"bookmarks\":[{\"name\":\"2\",\"frequency\":2e6}]}]}";
        BookmarkImport r = BookmarkFiles.Parse(json, BookmarkFileFormat.ZeeSdr, "x");
        Assert.AreEqual(2, r.Lists.Single().Bookmarks.Count);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ZeeSdrBadEntriesSkippedAndCounted()
    {
        const string json = "{\"schema\":\"zeesdr-bookmarks/1\",\"lists\":[{\"name\":\"A\",\"color\":\"red\",\"bookmarks\":[{\"name\":\"ok\",\"frequency\":1e6,\"mode\":\"FOO\"},{\"name\":\"no\",\"frequency\":2e12},5,{\"frequency\":3e6}]}]}";
        BookmarkImport r = BookmarkFiles.Parse(json, BookmarkFileFormat.ZeeSdr, "x");
        Assert.AreEqual(2, r.Skipped, "the 2 THz entry and the number; a missing name gets a fallback name");
        BookmarkList a = r.Lists.Single();
        Assert.IsNull(a.Color, "an invalid colour is dropped");
        Assert.IsNull(a.Bookmarks[0].Mode);
        Assert.HasCount(2, a.Bookmarks);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void DeepJsonRefused()
    {
        string deep = "{\"schema\":\"zeesdr-bookmarks/1\",\"lists\":" + new string('[', 40) + new string(']', 40) + "}";
        Assert.ThrowsExactly<BookmarkFileException>(() => BookmarkFiles.Parse(deep, BookmarkFileFormat.ZeeSdr, "x"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RadioModesAreTheEight()
    {
        CollectionAssert.AreEquivalent((string[])["WFM", "NFM", "AM", "DSB", "USB", "LSB", "CW", "RAW"], RadioModes.All.ToArray());
        Assert.AreEqual(150_000d, RadioModes.DefaultBandwidthHz("WFM"));
        Assert.AreEqual(0d, RadioModes.DefaultBandwidthHz("RAW"));
        Assert.AreEqual(1, SdrppMapsDemodIndex("WFM"));
    }

    private static int? SdrppMapsDemodIndex(string mode) => Import.SdrppMaps.DemodIndex(mode);
}
