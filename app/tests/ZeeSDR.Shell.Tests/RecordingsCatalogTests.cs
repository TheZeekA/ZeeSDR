// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text;
using ZeeSDR.Shell.Recording;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class RecordingsCatalogTests
{
    /// <summary>A canonical 44-byte PCM (format 1) or IEEE float (format 3) header followed by <paramref name="dataBytes"/> zero bytes.</summary>
    internal static byte[] Wav(int rate, short channels, short bits, int dataBytes, uint? claimedData = null, bool floating = false, int? claimedRiff = null)
    {
        using var ms = new MemoryStream();
        using var w = new BinaryWriter(ms);
        w.Write("RIFF"u8);
        w.Write(claimedRiff ?? (36 + dataBytes));
        w.Write("WAVE"u8);
        w.Write("fmt "u8);
        w.Write(16);
        w.Write((short)(floating ? 3 : 1));
        w.Write(channels);
        w.Write(rate);
        w.Write(rate * channels * bits / 8);
        w.Write((short)(channels * bits / 8));
        w.Write(bits);
        w.Write("data"u8);
        w.Write(claimedData ?? (uint)dataBytes);
        w.Write(new byte[dataBytes]);
        w.Flush();
        return ms.ToArray();
    }

    private static WavInfo? Read(byte[] bytes)
    {
        using var ms = new MemoryStream(bytes);
        return WavHeader.Read(ms);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ReadsAPcmHeader()
    {
        WavInfo h = Read(Wav(48_000, 2, 16, 48_000 * 4))!;
        Assert.AreEqual(new WavInfo(48_000, 2, 16, 192_000, false), h);
        Assert.AreEqual(TimeSpan.FromSeconds(1), h.Length);
        Assert.IsTrue(Read(Wav(2_400_000, 2, 32, 800, floating: true))!.IsFloat, "IEEE float (format 3)");
    }

    /// <summary>Ruling I1: a size of 0 (a recording still being written) or past the end of the file means "to the end of the file".</summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void LyingSizesClamped()
    {
        Assert.AreEqual(1000L, Read(Wav(48_000, 2, 16, 1000, claimedData: 0xFFFFFFF0, claimedRiff: -16))!.DataBytes, "4 GiB claimed in a 1 KiB file");
        Assert.AreEqual(1000L, Read(Wav(48_000, 2, 16, 1000, claimedData: 0, claimedRiff: 0))!.DataBytes, "0 while the recorder still writes");
        Assert.AreEqual(600L, Read(Wav(48_000, 2, 16, 1000, claimedData: 600))!.DataBytes, "an honest size inside the file is kept");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void BadHeadersAreNull()
    {
        Assert.IsNull(Read([]));
        Assert.IsNull(Read(Wav(48_000, 2, 16, 100)[..30]), "truncated before data");
        byte[] notWav = Wav(48_000, 2, 16, 100);
        notWav[8] = (byte)'X';
        Assert.IsNull(Read(notWav), "not WAVE");
        Assert.IsNull(Read(Wav(0, 2, 16, 100)), "a zero rate");
        Assert.IsNull(Read(Wav(48_000, 0, 16, 100)), "no channels");
        Assert.IsNull(Read([.. "RIFF\0\0\0\0WAVEjunk"u8.ToArray(), 0xFF, 0xFF, 0xFF, 0x7F]), "a chunk claiming 2 GiB, then nothing");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SkipsUnknownChunksBeforeData()
    {
        byte[] plain = Wav(8_000, 1, 16, 160);
        byte[] list = [.. plain[..36], .. "LIST"u8.ToArray(), 4, 0, 0, 0, .. "INFO"u8.ToArray(), .. plain[36..]];
        Assert.AreEqual(160L, Read(list)!.DataBytes);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ListsNewestFirstWithKindAndFrequency()
    {
        string dir = TestPaths.NewTempDir("rec");
        DateTime t0 = new(2026, 11, 20, 10, 0, 0, DateTimeKind.Utc);
        void Make(string name, byte[] bytes, int minutes)
        {
            string p = Path.Combine(dir, name);
            File.WriteAllBytes(p, bytes);
            File.SetLastWriteTimeUtc(p, t0.AddMinutes(minutes));
        }

        Make("audio_2026-11-20_10-00-00_100300000Hz_Radio Hauraki.wav", Wav(48_000, 2, 16, 48_000 * 4 * 3), 0);
        Make("baseband_2026-11-20_10-05-00_99000000Hz.wav", Wav(1_024_000, 2, 16, 4096), 5);
        Make("broken.wav", Encoding.ASCII.GetBytes("RIFFxx"), 1);
        Make("notes.txt", [1, 2, 3], 9);
        Directory.CreateDirectory(Path.Combine(dir, "sub"));
        File.WriteAllBytes(Path.Combine(dir, "sub", "audio_deep.wav"), Wav(48_000, 2, 16, 100));

        IReadOnlyList<RecordingFile> list = RecordingsCatalog.List(dir, 20, _ => { });
        CollectionAssert.AreEqual(
            (string[])["baseband_2026-11-20_10-05-00_99000000Hz.wav", "broken.wav", "audio_2026-11-20_10-00-00_100300000Hz_Radio Hauraki.wav"],
            list.Select(f => f.Name).ToArray(), "newest first, top level .wav only");
        RecordingFile bb = list[0];
        Assert.AreEqual(RecordingKind.Baseband, bb.Kind);
        Assert.AreEqual(99_000_000d, bb.FrequencyHz);
        Assert.IsTrue(bb.Readable);
        Assert.AreEqual(1_024_000, bb.Header!.Rate);
        RecordingFile audio = list[2];
        Assert.AreEqual(RecordingKind.Audio, audio.Kind);
        Assert.AreEqual(100_300_000d, audio.FrequencyHz);
        Assert.AreEqual(TimeSpan.FromSeconds(3), audio.Length);
        Assert.IsFalse(list[1].Readable, "a truncated header");
        Assert.AreEqual(RecordingKind.Unknown, list[1].Kind);
        Assert.IsNull(list[1].Length);

        Assert.HasCount(2, RecordingsCatalog.List(dir, 2, _ => { }), "capped");
        Assert.IsEmpty(RecordingsCatalog.List(Path.Combine(dir, "missing"), 20, _ => { }), "a missing folder is empty");
    }

    /// <summary>Review I1: more than 500 files, the newest named last alphabetically, still come first.</summary>
    [TestMethod, Timeout(30000, CooperativeCancellation = true)]
    public void NewestFoundInALargeFolder()
    {
        string dir = TestPaths.NewTempDir("rec");
        DateTime t0 = new(2026, 11, 1, 0, 0, 0, DateTimeKind.Utc);
        byte[] wav = Wav(8_000, 1, 16, 16);
        for (int i = 0; i < 600; i++)
        {
            string p = Path.Combine(dir, $"a{i:000}.wav");
            File.WriteAllBytes(p, wav);
            File.SetLastWriteTimeUtc(p, t0.AddMinutes(i % 300));
        }

        string newest = Path.Combine(dir, "zzz_newest.wav");
        File.WriteAllBytes(newest, wav);
        File.SetLastWriteTimeUtc(newest, t0.AddDays(5));
        string second = Path.Combine(dir, "zzy_second.wav");
        File.WriteAllBytes(second, wav);
        File.SetLastWriteTimeUtc(second, t0.AddDays(4));

        IReadOnlyList<RecordingFile> list = RecordingsCatalog.List(dir, 20, _ => { });
        Assert.HasCount(20, list);
        CollectionAssert.AreEqual((string[])["zzz_newest.wav", "zzy_second.wav"], list.Take(2).Select(f => f.Name).ToArray());
        CollectionAssert.AreEqual(list.OrderByDescending(f => f.When).Select(f => f.Name).ToArray(), list.Select(f => f.Name).ToArray(), "newest first");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void OddChunksExtensibleFormatAndUnseekableStreams()
    {
        // A 3-byte chunk is padded to 4 before the next one.
        byte[] plain = Wav(8_000, 1, 16, 160);
        byte[] odd = [.. plain[..36], .. "junk"u8.ToArray(), 3, 0, 0, 0, 1, 2, 3, 0, .. plain[36..]];
        Assert.AreEqual(160L, Read(odd)!.DataBytes, "the pad byte is skipped");

        // WAVE_FORMAT_EXTENSIBLE with an IEEE float sub-format.
        using var ms = new MemoryStream();
        using (var w = new BinaryWriter(ms, Encoding.ASCII, leaveOpen: true))
        {
            w.Write("RIFF"u8);
            w.Write(4 + 8 + 40 + 8 + 64);
            w.Write("WAVE"u8);
            w.Write("fmt "u8);
            w.Write(40);
            w.Write((ushort)0xFFFE);
            w.Write((short)2);
            w.Write(48_000);
            w.Write(48_000 * 8);
            w.Write((short)8);
            w.Write((short)32);
            w.Write((short)22);
            w.Write((short)32);
            w.Write(3); // channel mask
            w.Write((ushort)3); // the sub-format GUID starts with the format code (3 = IEEE float)
            w.Write(new byte[14]);
            w.Write("data"u8);
            w.Write(64);
            w.Write(new byte[64]);
        }

        WavInfo ext = Read(ms.ToArray())!;
        Assert.IsTrue(ext.IsFloat);
        Assert.AreEqual((48_000, 2, 32, 64L), (ext.Rate, ext.Channels, ext.Bits, ext.DataBytes));

        // A stream that can't seek: an honest size past the 64 KiB read is kept; a small file's sizes still clamp.
        using (var s = new Unseekable(Wav(48_000, 2, 16, 200_000)))
        {
            Assert.AreEqual(200_000L, WavHeader.Read(s)!.DataBytes);
        }

        using (var s = new Unseekable(Wav(48_000, 2, 16, 1000, claimedData: 0xFFFFFFF0)))
        {
            Assert.AreEqual(1000L, WavHeader.Read(s)!.DataBytes);
        }
    }

    private sealed class Unseekable(byte[] bytes) : Stream
    {
        private readonly MemoryStream inner = new(bytes);

        public override bool CanRead => true;

        public override bool CanSeek => false;

        public override bool CanWrite => false;

        public override long Length => throw new NotSupportedException();

        public override long Position { get => throw new NotSupportedException(); set => throw new NotSupportedException(); }

        public override int Read(byte[] buffer, int offset, int count) => inner.Read(buffer, offset, Math.Min(count, 4096));

        public override void Flush()
        {
        }

        public override long Seek(long offset, SeekOrigin origin) => throw new NotSupportedException();

        public override void SetLength(long value) => throw new NotSupportedException();

        public override void Write(byte[] buffer, int offset, int count) => throw new NotSupportedException();

        protected override void Dispose(bool disposing)
        {
            inner.Dispose();
            base.Dispose(disposing);
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SkipsReparsePoints()
    {
        string dir = TestPaths.NewTempDir("rec");
        File.WriteAllBytes(Path.Combine(dir, "audio_a.wav"), Wav(48_000, 2, 16, 100));
        File.WriteAllBytes(Path.Combine(dir, "audio_link.wav"), Wav(48_000, 2, 16, 100));
        var logs = new List<string>();
        IReadOnlyList<RecordingFile> list = RecordingsCatalog.List(dir, 20, logs.Add,
            p => Path.GetFileName(p) == "audio_link.wav" ? FileAttributes.ReparsePoint : FileAttributes.Archive);
        CollectionAssert.AreEqual((string[])["audio_a.wav"], list.Select(f => f.Name).ToArray());
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void OneDrivePrefixMatchesWholeSegments()
    {
        string? Env(string name) => name switch
        {
            "OneDrive" => @"C:\Users\a\OneDrive",
            "OneDriveCommercial" => @"C:\Users\a\OneDrive - Work\",
            _ => null,
        };

        Assert.IsTrue(OneDrive.Contains(@"C:\Users\a\OneDrive\Rec", Env));
        Assert.IsTrue(OneDrive.Contains(@"c:\users\A\onedrive", Env), "the folder itself, any case");
        Assert.IsTrue(OneDrive.Contains(@"C:\Users\a\OneDrive - Work\Radio", Env));
        Assert.IsFalse(OneDrive.Contains(@"C:\Users\a\OneDriveX\Rec", Env), "a whole segment only");
        Assert.IsFalse(OneDrive.Contains(@"D:\Recordings", Env));
        Assert.IsFalse(OneDrive.Contains(@"C:\Rec", _ => null), "no OneDrive at all");
        Assert.IsFalse(OneDrive.Contains("", Env));
    }
}
