// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text;
using ZeeSDR.Shell.Decoders;

namespace ZeeSDR.Shell.Tests;

/// <summary>Decoder protocol 1 as the shell checks it (Phase 4a Task 6), over the contract's own examples.</summary>
[TestClass]
public class DecoderProtocolTests
{
    internal static string Fixture(string name) => File.ReadAllText(Path.Combine(AppContext.BaseDirectory, "Fixtures", "decoders", name));

    internal static DecoderDescription Pager() => DecoderProtocol.ParseDescription(Fixture("describe-pager.json"))!;

    private static DecoderView Gray4() =>
        new("ch1", DecoderViewKind.Image, "Channel 1", false, [], 0, 4, PixelFormat.Gray8, 8192, null, new Dictionary<string, string>());

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ParsesContractExamples()
    {
        DecoderDescription d = DecoderProtocol.ParseDescription(Fixture("describe-all-kinds.json"))!;
        Assert.AreEqual(1, d.Protocol);
        Assert.AreEqual("Pager messages", d.Title);
        CollectionAssert.AreEqual((string[])["messages", "activity", "colour", "bearing"], d.Views.Select(v => v.Id).ToArray());
        DecoderView m = d.Views[0];
        Assert.AreEqual((DecoderViewKind.Table, "Messages", true, 500), (m.Kind, m.Title, m.Sensitive, m.MaxRows));
        CollectionAssert.AreEqual((string[])["time", "address", "function", "type", "baud", "text"], m.Columns.Select(c => c.Id).ToArray());
        CollectionAssert.AreEqual(new[] { CellKind.Time, CellKind.Number, CellKind.Number, CellKind.Text, CellKind.Number, CellKind.Text }, m.Columns.Select(c => c.Kind).ToArray());
        Assert.AreEqual("Pager number", m.Columns[1].Title);
        Assert.AreEqual((DecoderViewKind.Log, 200, false), (d.Views[1].Kind, d.Views[1].MaxRows, d.Views[1].Sensitive));
        DecoderView img = d.Views[2];
        Assert.AreEqual((DecoderViewKind.Image, 1568, PixelFormat.Rgb8, 8192, 3), (img.Kind, img.Width, img.Format, img.MaxHeight, img.BytesPerPixel));
        DecoderView meter = d.Views[3];
        Assert.AreEqual((DecoderViewKind.Meter, "compass"), (meter.Kind, meter.MeterStyle));
        Assert.AreEqual("bearingDeg", meter.MeterKeys["value"]);
        Assert.AreEqual("qualityPct", meter.MeterKeys["quality"]);

        RowBatch rows = DecoderProtocol.ParseRows(Fixture("rows-gap.json"), Pager().Views[0])!;
        Assert.AreEqual((3L, 41L, 57L, 2), (rows.Generation, rows.FirstSeq, rows.LastSeq, rows.Rows.Count));
        DecoderRow r = rows.Rows[0];
        Assert.AreEqual(56L, r.Seq);
        Assert.AreEqual(DateTimeOffset.FromUnixTimeMilliseconds(1795600000000), r.When);
        Assert.AreEqual(1234567d, r.Cells[1].Number);
        Assert.AreEqual("Text", r.Cells[3].Text);
        Assert.AreEqual("TEST MESSAGE 1", r.Cells[5].Text);

        ImageChunk c = DecoderProtocol.ParseImage(Fixture("image-gray.json"), Gray4())!;
        Assert.AreEqual((1L, 4, 640, PixelFormat.Gray8, 512, 2), (c.Generation, c.Width, c.Height, c.Format, c.FromRow, c.RowCount));
        CollectionAssert.AreEqual(new byte[] { 0x00, 0x40, 0x80, 0xFF, 0x10, 0x20, 0x30, 0x40 }, c.Pixels);
        Assert.AreEqual(DecoderState.OutOfBand, DecoderProtocol.ParseState("outOfBand"));
        Assert.AreEqual(DecoderState.Off, DecoderProtocol.ParseState(null));
        Assert.AreEqual(DecoderState.Off, DecoderProtocol.ParseState("dancing"));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void LimitsEnforced()
    {
        const string col = "{\"id\":\"c\",\"title\":\"C\",\"kind\":\"text\"}";
        string Table(string extra = "", string id = "t", string title = "T", int cols = 1) =>
            "{\"protocol\":1,\"title\":\"X\",\"views\":[{\"id\":\"" + id + "\",\"kind\":\"table\",\"title\":\"" + title + "\",\"maxRows\":10," +
            "\"columns\":[" + string.Join(",", Enumerable.Range(0, cols).Select(i => col.Replace("\"c\"", "\"c" + i + "\"", StringComparison.Ordinal))) + "]" + extra + "}]}";
        string Many(int n) => "{\"protocol\":1,\"title\":\"X\",\"views\":[" +
            string.Join(",", Enumerable.Range(0, n).Select(i => "{\"id\":\"v" + i + "\",\"kind\":\"log\",\"title\":\"L\",\"maxRows\":5}")) + "]}";
        string Image(int width, string format = "gray8") =>
            "{\"protocol\":1,\"title\":\"X\",\"views\":[{\"id\":\"i\",\"kind\":\"image\",\"title\":\"I\",\"width\":" + width + ",\"format\":\"" + format + "\"}]}";

        Assert.IsNotNull(DecoderProtocol.ParseDescription(Table(extra: ",\"futureField\":{\"a\":[1,2]}")), "an unknown extra field is ignored");
        Assert.IsNotNull(DecoderProtocol.ParseDescription(Many(16)));
        Assert.IsNotNull(DecoderProtocol.ParseDescription(Image(4096)));
        foreach ((string json, string why) in new[]
        {
            (Many(17), "17 views"), (Table(id: "Bad"), "a bad id"), (Table(id: "1x"), "an id starting with a digit"),
            (Table(title: new string('a', 65)), "a 65-byte title"), (Image(4097), "width 4097"), (Table(cols: 13), "13 columns"),
            (Table().Replace("\"table\"", "\"chart\"", StringComparison.Ordinal), "an unknown kind"), (Image(10, "cmyk"), "an unknown format"),
            ("{", "not JSON"), ("[]", "not an object"), (Table().Replace("\"maxRows\":10", "\"maxRows\":2001", StringComparison.Ordinal), "maxRows 2001"),
        })
        {
            int before = DecoderProtocol.Dropped;
            Assert.IsNull(DecoderProtocol.ParseDescription(json), why);
            Assert.AreEqual(before + 1, DecoderProtocol.Dropped, why);
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RowCellsFollowColumnKinds()
    {
        DecoderView messages = Pager().Views[0];
        const string ok = "[1795600000000, 1, 0, \"Text\", 1200, \"HI\"]";
        string Batch(params string[] cells) => "{\"generation\":1,\"firstSeq\":1,\"lastSeq\":" + cells.Length + ",\"rows\":[" +
            string.Join(",", cells.Select((c, i) => "{\"seq\":" + (i + 1) + ",\"whenMs\":1795600000000,\"cells\":" + c + "}")) + "]}";
        int before = DecoderProtocol.Dropped;
        RowBatch b = DecoderProtocol.ParseRows(Batch(ok, "[1795600000000, 1, 0, \"Text\", 1200, 42]", "[1795600000000, 1, 0, \"Text\"]"), messages)!;
        Assert.HasCount(1, b.Rows, "a number in a text column, and too few cells: dropped");
        Assert.AreEqual(before + 2, DecoderProtocol.Dropped);

        string hostile = "\u001B[31mRED\u202E\u0085 \uFEFFZERO\u200BWIDTH\u2028LINE " + new string('x', 2000);
        RowBatch h = DecoderProtocol.ParseRows(Batch("[1795600000000, 1, 0, \"Text\", 1200, " + System.Text.Json.JsonSerializer.Serialize(hostile) + "]"), messages)!;
        string text = h.Rows[0].Cells[5].Text!;
        Assert.IsFalse(text.Any(ch => ch < ' ' || ch is >= '\u0080' and <= '\u009F' or '\u202E' or '\uFEFF' or '\u200B' or '\u2028'), text[..40]);
        StringAssert.StartsWith(text, "[31mRED ZEROWIDTH LINE xxx");
        Assert.IsLessThanOrEqualTo(1024, Encoding.UTF8.GetByteCount(text));
        Assert.IsNull(DecoderProtocol.ParseRows(Batch(ok), Gray4()), "rows of an image view");
    }

    /// <summary>Review M-2, M-3, M-4: a null cell shows as ""; a time a date can't hold drops the row; seqs must rise past sinceSeq.</summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NullOutOfRangeAndSeqOrder()
    {
        DecoderView messages = Pager().Views[0];
        string Rows(params (long Seq, string Cells)[] r) => "{\"generation\":1,\"firstSeq\":1,\"lastSeq\":9,\"rows\":[" +
            string.Join(",", r.Select(x => "{\"seq\":" + x.Seq + ",\"whenMs\":1795600000000,\"cells\":" + x.Cells + "}")) + "]}";
        RowBatch nulls = DecoderProtocol.ParseRows(Rows((1, "[1795600000000, null, 0, \"Text\", null, null]")), messages)!;
        Assert.HasCount(1, nulls.Rows);
        Assert.IsNull(nulls.Rows[0].Cells[1].Number);
        Assert.AreEqual("", nulls.Rows[0].Cells[5].Text);

        int before = DecoderProtocol.Dropped;
        RowBatch far = DecoderProtocol.ParseRows(Rows((1, "[1e300, 1, 0, \"Text\", 1200, \"A\"]"), (2, "[-9e15, 1, 0, \"Text\", 1200, \"B\"]")), messages)!;
        Assert.IsEmpty(far.Rows, "times outside what a date can hold");
        Assert.AreEqual(before + 2, DecoderProtocol.Dropped);

        const string ok = "[1795600000000, 1, 0, \"Text\", 1200, \"C\"]";
        RowBatch order = DecoderProtocol.ParseRows(Rows((5, ok), (6, ok), (6, ok), (4, ok), (9, ok)), messages, sinceSeq: 5)!;
        CollectionAssert.AreEqual((long[])[6, 9], order.Rows.Select(r => r.Seq).ToArray(), "only rising seqs past sinceSeq");
    }
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ImageChunkSizeMismatchDropped()
    {
        int before = DecoderProtocol.Dropped;
        Assert.IsNull(DecoderProtocol.ParseImage(Fixture("image-mismatch.json"), Gray4()));
        Assert.AreEqual(before + 1, DecoderProtocol.Dropped);
        string good = Fixture("image-gray.json");
        Assert.IsNull(DecoderProtocol.ParseImage(good.Replace("\"rowCount\": 2", "\"rowCount\": 129", StringComparison.Ordinal), Gray4()), "more rows than are left");
        Assert.IsNull(DecoderProtocol.ParseImage(good.Replace("\"width\": 4", "\"width\": 5", StringComparison.Ordinal), Gray4()), "a width the view doesn't have");
        Assert.IsNull(DecoderProtocol.ParseImage(good.Replace("\"gray8\"", "\"rgb8\"", StringComparison.Ordinal), Gray4()), "another format");
        Assert.IsNull(DecoderProtocol.ParseImage(good.Replace("\"data\": \"", "\"data\": \"!!", StringComparison.Ordinal), Gray4()), "not base64");
        ImageChunk end = DecoderProtocol.ParseImage("{\"generation\":1,\"width\":4,\"height\":640,\"format\":\"gray8\",\"fromRow\":640,\"rowCount\":0,\"data\":\"\"}", Gray4())!;
        Assert.AreEqual(0, end.RowCount, "fromRow at the height: nothing more");
    }
}
