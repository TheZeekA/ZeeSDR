// SPDX-License-Identifier: GPL-3.0-or-later
using System.Buffers.Binary;
using System.IO.Compression;
using Microsoft.Extensions.Time.Testing;
using ZeeSDR.Shell.Decoders;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

/// <summary>Decoder pictures: the PNG writer, the saver, the image view-model and the colour composite (Phase 4b Task 6).</summary>
[TestClass]
public class DecoderImageTests
{
    public TestContext TestContext { get; set; } = null!;

    private static readonly DecoderView Gray = new("ch1", DecoderViewKind.Image, "Channel 1", false, [], 0, 4, PixelFormat.Gray8, 8192, null,
        new Dictionary<string, string>());

    private static ImageChunk Chunk(int from, int rows, byte v = 7, long generation = 1) =>
        new(generation, 4, 8192, PixelFormat.Gray8, from, rows, [.. Enumerable.Repeat(v, rows * 4)]);

    private static string TempFolder()
    {
        string d = Path.Combine(Path.GetTempPath(), "zsd-pictures-" + Guid.NewGuid().ToString("N")[..8]);
        Directory.CreateDirectory(d);
        return d;
    }

    private static void Delete(string d)
    {
        try
        {
            Directory.Delete(d, recursive: true);
        }
        catch (IOException)
        {
            // a leftover temp folder is harmless
        }
    }

    private static PictureSaver Saver(string folder) => new(HelpPack.Embedded, () => folder, () => new DateTime(2026, 11, 22, 14, 30, 5));

    private static DecoderImageViewModel Image(PictureSaver saver, FakeTimeProvider time, QueueDispatcher ui, bool auto = true) =>
        new(Gray, "meteor", () => "ch1", HelpPack.Embedded, saver, () => auto, time, ui);

    private static int PngHeight(string file) => (int)BinaryPrimitives.ReadUInt32BigEndian(File.ReadAllBytes(file).AsSpan(20, 4));

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void PngEncoderWritesAValidFile()
    {
        byte[] png = PngEncoder.Encode([1, 2, 3, 4, 5, 6], 3, 2, PixelFormat.Gray8);
        CollectionAssert.AreEqual((byte[])[0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A], png[..8]);
        Assert.AreEqual(3u, BinaryPrimitives.ReadUInt32BigEndian(png.AsSpan(16, 4)), "width");
        Assert.AreEqual(2u, BinaryPrimitives.ReadUInt32BigEndian(png.AsSpan(20, 4)), "height");
        CollectionAssert.AreEqual((byte[])[0xAE, 0x42, 0x60, 0x82], png[^4..], "the IEND chunk's CRC is a published constant");
        int idatLen = (int)BinaryPrimitives.ReadUInt32BigEndian(png.AsSpan(33, 4));
        using var z = new ZLibStream(new MemoryStream(png, 41, idatLen), CompressionMode.Decompress);
        var raw = new MemoryStream();
        z.CopyTo(raw);
        CollectionAssert.AreEqual((byte[])[0, 1, 2, 3, 0, 4, 5, 6], raw.ToArray(), "a filter byte then the row, twice");
        Assert.ThrowsExactly<ArgumentOutOfRangeException>(() => PngEncoder.Encode([1, 2], 3, 2, PixelFormat.Gray8));

        // half a turn: the last pixel comes first
        CollectionAssert.AreEqual((byte[])[4, 5, 6, 1, 2, 3], PngEncoder.Rotate180([1, 2, 3, 4, 5, 6], 2, 1, 3));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void PictureSaverFolderProblemsGiveSentence()
    {
        string root = TempFolder();
        try
        {
            string file = Path.Combine(root, "afile");
            File.WriteAllText(file, "x");
            PictureSaveResult r = Saver(Path.Combine(file, "sub")).Save(PngEncoder.Encode([1], 1, 1, PixelFormat.Gray8), "sstv", "PD120");
            Assert.IsFalse(r.Ok);
            StringAssert.Contains(r.Message, Path.Combine(file, "sub"), "the sentence names the folder");
            Assert.IsNull(r.Path);

            // a setting that can never be a folder falls back to the default and writes nothing there from this test
            var bad = new PictureSaver(HelpPack.Embedded, () => "relative\\path");
            Assert.AreEqual(PictureSaver.DefaultFolder, bad.Folder);
            StringAssert.EndsWith(PictureSaver.DefaultFolder, Path.Combine("ZeeSDR Recordings", "Pictures"));
        }
        finally
        {
            Delete(root);
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void PictureSaverCreateNewOnly()
    {
        string root = TempFolder();
        try
        {
            string folder = Path.Combine(root, "made on first save");
            PictureSaver s = Saver(folder);
            PictureSaveResult a = s.Save([1, 2, 3], "meteor", "ch2");
            PictureSaveResult b = s.Save([9, 9, 9], "meteor", "ch2");
            Assert.IsTrue(a.Ok && b.Ok);
            Assert.AreEqual("meteor_2026-11-22_14-30_ch2.png", Path.GetFileName(a.Path));
            Assert.AreEqual("meteor_2026-11-22_14-30_ch2_2.png", Path.GetFileName(b.Path), "the same minute never overwrites");
            CollectionAssert.AreEqual((byte[])[1, 2, 3], File.ReadAllBytes(a.Path!), "the first file is untouched");
            Assert.IsEmpty(Directory.GetFiles(folder, "*.part"), "no temporary file is left");
        }
        finally
        {
            Delete(root);
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ColourComposerNeedsBothChannels()
    {
        byte[] px = [1, 2, 3, 4];
        Assert.IsNull(ColourComposer.Compose(px, 1, [], 0, 4, 0, out int rows), "no green yet");
        Assert.AreEqual(0, rows);
        Assert.IsNull(ColourComposer.Compose([], 0, px, 1, 4, 0, out _), "no blue yet");
        Assert.IsNull(ColourComposer.Compose(px, 1, px, 1, 4, 1, out _), "nothing new past the common rows");
        Assert.IsNotNull(ColourComposer.Compose(px, 1, px, 1, 4, 0, out rows));
        Assert.AreEqual(1, rows);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ColourComposerAlignsByRow()
    {
        byte[] blue = [10, 11, 20, 21, 30, 31]; // width 2, three rows
        byte[] green = [100, 101, 200, 201]; // two rows
        byte[] a = ColourComposer.Compose(blue, 3, green, 2, 2, 0, out int rows)!;
        Assert.AreEqual(2, rows, "only the rows both channels have");
        CollectionAssert.AreEqual((byte[])[100, 100, 10, 101, 101, 11, 200, 200, 20, 201, 201, 21], a, "red and green from channel 2, blue from channel 1");

        // the third green row arrives: only row 2 is new
        byte[] green3 = [100, 101, 200, 201, 250, 251];
        byte[] b = ColourComposer.Compose(blue, 3, green3, 3, 2, 2, out rows)!;
        Assert.AreEqual(1, rows);
        CollectionAssert.AreEqual((byte[])[250, 250, 30, 251, 251, 31], b);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ImageEmptyCannotSave()
    {
        string root = TempFolder();
        try
        {
            using DecoderImageViewModel vm = Image(Saver(root), new FakeTimeProvider(), new QueueDispatcher());
            Assert.IsTrue(vm.IsEmpty);
            Assert.IsFalse(vm.SaveCommand.CanExecute(null));
            Assert.IsTrue(vm.SaveAsync().Wait(Bounded.Io));
            Assert.IsEmpty(Directory.GetFiles(root), "nothing is written for an empty picture");

            vm.Append(Chunk(0, 3));
            Assert.IsFalse(vm.IsEmpty);
            Assert.AreEqual(3, vm.Height);
            Assert.IsTrue(vm.SaveCommand.CanExecute(null));
            vm.Clear();
            Assert.IsFalse(vm.SaveCommand.CanExecute(null), "cleared: disabled again");
        }
        finally
        {
            Delete(root);
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ImageGrowsInOrderWithBlackGapsAndIsBounded()
    {
        string root = TempFolder();
        try
        {
            using DecoderImageViewModel vm = Image(Saver(root), new FakeTimeProvider(), new QueueDispatcher());
            vm.Append(Chunk(0, 300, 5)); // past the first buffer size
            vm.Append(Chunk(302, 2, 9)); // rows 300 and 301 are missing: black
            Assert.AreEqual(304, vm.Height);
            byte[] px = vm.Pixels.ToArray();
            Assert.AreEqual(304 * 4, px.Length);
            Assert.AreEqual(5, px[299 * 4]);
            Assert.AreEqual(0, px[300 * 4], "the gap is black");
            Assert.AreEqual(9, px[302 * 4]);

            vm.Append(new ImageChunk(1, 5, 8192, PixelFormat.Gray8, 304, 1, [1, 2, 3, 4, 5])); // another width
            vm.Append(new ImageChunk(1, 4, 8192, PixelFormat.Gray8, 304, 5, [1, 2, 3, 4])); // fewer bytes than it claims
            vm.Append(Chunk(9000, 2)); // past the row cap
            Assert.AreEqual(304, vm.Height, "bad chunks change nothing");
        }
        finally
        {
            Delete(root);
        }
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void ImageAutoSaveOnIdleAndOnGeneration()
    {
        string root = TempFolder();
        try
        {
            var time = new FakeTimeProvider();
            var ui = new QueueDispatcher();
            using DecoderImageViewModel vm = Image(Saver(root), time, ui);

            // 63 rows is too short to keep, even at a generation change
            vm.Append(Chunk(0, 63));
            vm.Clear();
            Assert.IsEmpty(Directory.GetFiles(root), "a short picture is not saved on its own");

            // idle: 120 s after the last row
            vm.Append(Chunk(0, 64));
            time.Advance(DecoderImageViewModel.IdleTime - TimeSpan.FromSeconds(1));
            ui.RunAll();
            Thread.Sleep(100);
            Assert.IsEmpty(Directory.GetFiles(root), "not yet idle");
            time.Advance(TimeSpan.FromSeconds(2));
            Bounded.Wait(() => { ui.RunAll(); return Directory.GetFiles(root, "*.png").Length == 1; }, Bounded.Io, "the idle save", TestContext.CancellationToken);
            Assert.AreEqual(64, PngHeight(Directory.GetFiles(root, "*.png")[0]));

            // the picture goes on, then the generation changes: saved again, longer
            vm.Append(Chunk(64, 36));
            vm.Clear();
            Bounded.Wait(() => { ui.RunAll(); return Directory.GetFiles(root, "*.png").Length == 2; }, Bounded.Io, "the generation save", TestContext.CancellationToken);
            CollectionAssert.AreEquivalent((int[])[64, 100], Directory.GetFiles(root, "*.png").Select(PngHeight).ToArray());
            StringAssert.StartsWith(Path.GetFileName(Directory.GetFiles(root, "*.png")[0]), "meteor_2026-11-22_14-30_ch1");
        }
        finally
        {
            Delete(root);
        }
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void ImageSavedBeforeTurnOffAndNeverWhenAutoSaveIsOff()
    {
        string root = TempFolder();
        try
        {
            var time = new FakeTimeProvider();
            var ui = new QueueDispatcher();
            var off = Image(Saver(root), time, ui, auto: false);
            off.Append(Chunk(0, 100));
            off.Clear();
            off.Append(Chunk(0, 100));
            off.Dispose();
            Assert.IsEmpty(Directory.GetFiles(root), "Save pictures automatically is off");

            DecoderImageViewModel on = Image(Saver(root), time, ui);
            on.Append(Chunk(0, 80));
            on.Dispose(); // the decoder turns off
            string[] files = Directory.GetFiles(root, "*.png");
            Assert.HasCount(1, files, "the file is on disk when Dispose returns");
            Assert.AreEqual(80, PngHeight(files[0]));
            on.Dispose(); // twice is harmless
        }
        finally
        {
            Delete(root);
        }
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void ImageNameUsesTheLabelFromThePictureStart()
    {
        string root = TempFolder();
        try
        {
            string mode = "PD120";
            var time = new FakeTimeProvider();
            var ui = new QueueDispatcher();
            using var vm = new DecoderImageViewModel(Gray, "sstv", () => mode, HelpPack.Embedded, Saver(root), () => true, time, ui);
            vm.Append(Chunk(0, 70));
            mode = ""; // the picture ended: the decoder's mode is empty again
            time.Advance(DecoderImageViewModel.IdleTime + TimeSpan.FromSeconds(1));
            Bounded.Wait(() => { ui.RunAll(); return Directory.GetFiles(root, "*.png").Length == 1; }, Bounded.Io, "the idle save", TestContext.CancellationToken);
            StringAssert.EndsWith(Path.GetFileName(Directory.GetFiles(root, "*.png")[0]), "_PD120.png");

            vm.Clear();
            mode = "Martin M1"; // the next picture starts, and its mode is already known when the old one is saved on Clear
            vm.Append(Chunk(0, 70));
            mode = "Robot36";
            vm.Clear();
            Bounded.Wait(() => { ui.RunAll(); return Directory.GetFiles(root, "*.png").Length == 2; }, Bounded.Io, "the generation save", TestContext.CancellationToken);
            Assert.IsTrue(Directory.GetFiles(root, "*.png").Any(f => f.EndsWith("_Martin_M1.png", StringComparison.Ordinal)),
                string.Join(" | ", Directory.GetFiles(root, "*.png")));
        }
        finally
        {
            Delete(root);
        }
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void ImageSaveResultOfAClearedPictureIsIgnored()
    {
        string root = TempFolder();
        using var release = new ManualResetEventSlim(false);
        try
        {
            var saver = new PictureSaver(HelpPack.Embedded, () =>
            {
                release.Wait(Bounded.Io);
                return root;
            }, () => new DateTime(2026, 11, 22, 14, 30, 5));
            using DecoderImageViewModel vm = Image(saver, new FakeTimeProvider(), new QueueDispatcher(), auto: true);
            vm.Append(Chunk(0, 80));
            Task save = vm.SaveAsync();
            vm.Clear(); // a new picture starts while the old one is being written
            release.Set();
            Assert.IsTrue(save.Wait(Bounded.Io));
            Assert.IsNull(vm.Message, "the cleared picture's save sentence is not shown");
            vm.Append(Chunk(0, 80));
            vm.Dispose(); // the new picture is still due: savedRows did not carry over from the old one
            Bounded.Wait(() => Directory.GetFiles(root, "*.png").Length >= 1, Bounded.Io, "the files", TestContext.CancellationToken);
        }
        finally
        {
            release.Set();
            Delete(root);
        }
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void ImageDisposeWaitsForAManualSaveInFlight()
    {
        string root = TempFolder();
        using var release = new ManualResetEventSlim(false);
        try
        {
            var saver = new PictureSaver(HelpPack.Embedded, () =>
            {
                release.Wait(Bounded.Io);
                return root;
            }, () => new DateTime(2026, 11, 22, 14, 30, 5));
            var vm = Image(saver, new FakeTimeProvider(), new QueueDispatcher(), auto: false);
            vm.Append(Chunk(0, 5));
            Task save = vm.SaveAsync();
            Task dispose = Task.Run(vm.Dispose);
            Thread.Sleep(300);
            Assert.IsFalse(dispose.IsCompleted, "Dispose waits for the write that is in flight");
            release.Set();
            Assert.IsTrue(dispose.Wait(Bounded.Io));
            Assert.HasCount(1, Directory.GetFiles(root, "*.png"), "the manual save is on disk when Dispose returns");
            Assert.IsTrue(save.Wait(Bounded.Io));
        }
        finally
        {
            release.Set();
            Delete(root);
        }
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void TabDisposeStartsEveryWriteBeforeWaiting()
    {
        string root = TempFolder();
        using var release = new ManualResetEventSlim(false);
        int started = 0;
        try
        {
            var saver = new PictureSaver(HelpPack.Embedded, () =>
            {
                Interlocked.Increment(ref started);
                release.Wait(Bounded.Io);
                return root;
            }, () => new DateTime(2026, 11, 22, 14, 30, 5));
            var time = new FakeTimeProvider();
            var ui = new QueueDispatcher();
            DecoderImageViewModel[] vms = [Image(saver, time, ui), Image(saver, time, ui), Image(saver, time, ui)];
            foreach (DecoderImageViewModel v in vms)
            {
                v.Append(Chunk(0, 70));
            }

            Task[][] waits = [.. vms.Select(v => v.BeginDispose())];
            Bounded.Wait(() => Volatile.Read(ref started) == 3, Bounded.Io, "all three writes to start together", TestContext.CancellationToken);
            release.Set();
            DecoderImageViewModel.WaitForWrites([.. waits.SelectMany(w => w)]);
            Assert.HasCount(3, Directory.GetFiles(root, "*.png"));
        }
        finally
        {
            release.Set();
            Delete(root);
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void PictureSaverSweepsStaleTemporaryFiles()
    {
        string root = TempFolder();
        try
        {
            string stale = Path.Combine(root, "old.part");
            string fresh = Path.Combine(root, "new.part");
            File.WriteAllText(stale, "x");
            File.WriteAllText(fresh, "x");
            File.SetLastWriteTimeUtc(stale, DateTime.UtcNow.AddHours(-2));
            Assert.IsTrue(Saver(root).Save([1], "meteor", "ch1").Ok);
            Assert.IsFalse(File.Exists(stale), "a leftover from a killed run is removed");
            Assert.IsTrue(File.Exists(fresh), "a recent one may be a write in progress");
        }
        finally
        {
            Delete(root);
        }
    }

    [TestMethod, Timeout(20000, CooperativeCancellation = true)]
    public void ImageManualSaveKeepsTheTurn()
    {
        string root = TempFolder();
        try
        {
            using DecoderImageViewModel vm = Image(Saver(root), new FakeTimeProvider(), new QueueDispatcher(), auto: false);
            vm.Append(new ImageChunk(1, 4, 8192, PixelFormat.Gray8, 0, 2, [1, 1, 1, 1, 2, 2, 2, 2]));
            vm.Rotate180 = true;
            Assert.IsTrue(vm.SaveAsync().Wait(Bounded.Io));
            string file = Directory.GetFiles(root, "*.png").Single();
            byte[] png = File.ReadAllBytes(file);
            int idatLen = (int)BinaryPrimitives.ReadUInt32BigEndian(png.AsSpan(33, 4));
            using var z = new ZLibStream(new MemoryStream(png, 41, idatLen), CompressionMode.Decompress);
            var raw = new MemoryStream();
            z.CopyTo(raw);
            CollectionAssert.AreEqual((byte[])[0, 2, 2, 2, 2, 0, 1, 1, 1, 1], raw.ToArray(), "the picture as shown: turned half a turn");
            StringAssert.Contains(vm.Message, Path.GetFileName(file));
        }
        finally
        {
            Delete(root);
        }
    }
}
