// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Recording;

namespace ZeeSDR.Shell.Tests;

/// <summary>What the Recordings list may hand to Explorer and to a file's Windows app (the launcher's checks).</summary>
[TestClass]
public class LaunchRulesTests
{
    private const string Rec = @"C:\Rec";

    private static bool Yes(string _) => true;

    private static FileAttributes Plain(string _) => FileAttributes.Directory;

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FolderRefusals()
    {
        Assert.IsNull(LaunchRules.FolderProblem(@"C:\Users\a\ZeeSDR Recordings", Yes, Plain));
        foreach (string bad in new[] { "", @"\\nas\share", @"C:\a,b", "/select,C:\\x", @"C:\a\..\b", "rec", @"C:\NUL" })
        {
            Assert.IsNotNull(LaunchRules.FolderProblem(bad, Yes, Plain), bad);
        }

        Assert.IsNotNull(LaunchRules.FolderProblem(@"C:\missing", _ => false, Plain), "missing");
        Assert.AreEqual("it is a link", LaunchRules.FolderProblem(@"C:\link", Yes, _ => FileAttributes.Directory | FileAttributes.ReparsePoint));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void FileRefusals()
    {
        FileAttributes Archive(string _) => FileAttributes.Archive;
        Assert.IsNull(LaunchRules.FileProblem(@"C:\Rec\audio_1.wav", Rec, Yes, Archive));
        Assert.IsNull(LaunchRules.FileProblem(@"C:\Rec\AUDIO.WAV", @"c:\rec\", Yes, Archive));
        foreach (string bad in new[] { "", "audio.wav", @"\\nas\s\a.wav", @"\\?\C:\a.wav", @"C:\Rec\a.exe", @"C:\Rec\a.wav.lnk", @"C:\Rec\a.bat", @"C:\Rec\a.wav:evil.wav", @"C:\Other\a.wav", @"C:\Rec\sub\a.wav", @"C:\Rec\..\Other\a.wav" })
        {
            Assert.IsNotNull(LaunchRules.FileProblem(bad, Rec, Yes, Archive), bad);
        }

        Assert.IsNotNull(LaunchRules.FileProblem(@"C:\Rec\gone.wav", Rec, _ => false, Archive), "deleted since it was listed");
        Assert.AreEqual("it is a link", LaunchRules.FileProblem(@"C:\Rec\a.wav", Rec, Yes, _ => FileAttributes.ReparsePoint), "a link put in its place");
    }
}
