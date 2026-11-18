// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class LocalFilePathTests
{
    private static readonly string[] Wav = [".wav"];

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void TrimsAndUnquotesCopyAsPath()
    {
        Assert.IsTrue(LocalFilePath.TryNormalize("  \"C:\\Users\\Zoë\\rec.wav\"  ", Wav, out string path, out string? error), error);
        Assert.AreEqual(@"C:\Users\Zoë\rec.wav", path);
        Assert.IsTrue(LocalFilePath.TryNormalize("'D:/radio/x.WAV'", Wav, out path, out error), error);
        Assert.AreEqual(@"D:\radio\x.WAV", path);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ExpandsNothing()
    {
        Assert.IsFalse(LocalFilePath.TryNormalize(@"%USERPROFILE%\rec.wav", Wav, out _, out string? error));
        Assert.AreEqual(LocalFilePath.NotFullPath, error);
        Assert.IsFalse(LocalFilePath.TryNormalize(@"~\rec.wav", Wav, out _, out _));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RefusesNetworkAndDevicePaths()
    {
        foreach (string p in new[] { @"\\nas\radio\x.wav", @"\\?\C:\x.wav", @"\\.\pipe\x", @"//nas/radio/x.wav", @"\??\C:\x.wav" })
        {
            Assert.IsFalse(LocalFilePath.TryNormalize(p, Wav, out _, out string? error), p);
            Assert.AreEqual(LocalFilePath.NetworkPath, error, p);
        }

        foreach (string p in new[] { @"C:\CON", @"C:\dir\nul.wav", @"C:\com1.wav", @"C:\LPT9", @"C:\aux .wav" })
        {
            Assert.IsFalse(LocalFilePath.TryNormalize(p, [], out _, out string? error), p);
            Assert.AreEqual(LocalFilePath.ReservedName, error, p);
        }
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RefusesRelativeAndMalformedPaths()
    {
        foreach (string p in new[] { "rec.wav", @"recordings\rec.wav", @"\rec.wav", "C:rec.wav", @"C:\a\b:stream.wav", @"C:\a?b.wav", "C:\\a\u0001.wav", @"1:\x.wav" })
        {
            Assert.IsFalse(LocalFilePath.TryNormalize(p, Wav, out _, out string? error), p);
            Assert.AreEqual(LocalFilePath.NotFullPath, error, p);
        }

        Assert.IsFalse(LocalFilePath.TryNormalize(@"C:\" + new string('a', 5000) + ".wav", Wav, out _, out _), "too long");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ChecksTheExtension()
    {
        Assert.IsFalse(LocalFilePath.TryNormalize(@"C:\radio\x.mp3", Wav, out _, out string? error));
        Assert.AreEqual("This needs a .wav file.", error);
        Assert.IsFalse(LocalFilePath.TryNormalize(@"C:\radio\x", [".wav", "raw"], out _, out error));
        Assert.AreEqual("This needs a .wav or .raw file.", error);
        Assert.IsTrue(LocalFilePath.TryNormalize(@"C:\radio\x.mp3", [], out _, out _), "no extensions: any file");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EmptyIsNoPathAndNoError()
    {
        Assert.IsFalse(LocalFilePath.TryNormalize("  \"\" ", Wav, out _, out string? error));
        Assert.IsNull(error);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FolderAcceptsLocalFoldersAndDriveRoots()
    {
        Assert.IsTrue(LocalFilePath.TryNormalizeFolder("  \"C:\\Users\\Zoë\\SDR++\\\"  ", out string path, out string? error), error);
        Assert.AreEqual(@"C:\Users\Zoë\SDR++", path, "quotes and the trailing separator go");
        Assert.IsTrue(LocalFilePath.TryNormalizeFolder("d:/sdrpp_windows_x64/", out path, out error), error);
        Assert.AreEqual(@"d:\sdrpp_windows_x64", path);
        Assert.IsTrue(LocalFilePath.TryNormalizeFolder(@"E:\", out path, out error), error);
        Assert.AreEqual(@"E:\", path, "a drive root keeps its separator");
        Assert.IsTrue(LocalFilePath.TryNormalizeFolder(@"C:\radio.v2", out path, out error), "a dot in a folder name is fine: " + error);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FolderRefusesNetworkDeviceAndRelativePaths()
    {
        foreach (string p in new[] { @"\\nas\sdrpp", @"\\?\C:\sdrpp", @"\\.\PhysicalDrive0", @"//nas/sdrpp", @"\??\C:\sdrpp" })
        {
            Assert.IsFalse(LocalFilePath.TryNormalizeFolder(p, out _, out string? error), p);
            Assert.AreEqual(LocalFilePath.NetworkFolder, error, p);
        }

        foreach (string p in new[] { @"C:\CON", @"C:\dir\nul", @"C:\com1\x", @"C:\aux .d" })
        {
            Assert.IsFalse(LocalFilePath.TryNormalizeFolder(p, out _, out string? error), p);
            Assert.AreEqual(LocalFilePath.ReservedFolderName, error, p);
        }

        foreach (string p in new[] { "sdrpp", @"x\sdrpp", @"\sdrpp", "C:", "C:sdrpp", @"C:\a?b", @"C:\a:b", @"1:\x", "C:\\a\u0001" })
        {
            Assert.IsFalse(LocalFilePath.TryNormalizeFolder(p, out _, out string? error), p);
            Assert.AreEqual(LocalFilePath.NotFullFolder, error, p);
        }

        Assert.IsFalse(LocalFilePath.TryNormalizeFolder("  ", out _, out string? none));
        Assert.IsNull(none, "nothing typed: no path and no error");
        Assert.IsFalse(LocalFilePath.TryNormalizeFolder(@"C:\" + new string('a', 5000), out _, out _), "too long");
    }
}
