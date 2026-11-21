// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using System.IO.Compression;
using System.Text;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

/// <summary>scripts/check-source-bundle.ps1: the release must carry its GPL source (GPLv3 6(a)) and the installer must install it.</summary>
[TestClass]
public class SourceBundleCheckTests
{
    private const string Folder = "ZeeSDR-1.0.0-win-x64";
    private const string Src = "ZeeSDR-1.0.0-source.zip";
    private const string Deps = "ZeeSDR-1.0.0-third-party-source.zip";
    private readonly string commit = new('a', 40);

    private static string Script => Path.Combine(TestPaths.RepoRoot, "scripts", "check-source-bundle.ps1");

    private static string Iss => Path.Combine(TestPaths.RepoRoot, "installer", "zeesdr.iss");

    private string Readme() => $"source {Src} {Deps}\r\n  {commit}\r\nteddyjones@outlook.co.nz ADDITIONAL-PERMISSIONS AlexandreRouma/SDRPlusPlus TheZeekA/ZeeSDR\r\n";

    private bool backslashNames;

    private void Entry(ZipArchive z, string name, byte[] data)
    {
        using Stream s = z.CreateEntry(backslashNames ? name.Replace((char)47, (char)92) : name).Open();
        s.Write(data);
    }

    // Builds a portable zip; each flag removes one thing the check requires.
    private (string dir, string portable) Build(bool withSrc = true, bool withDeps = true, bool withReadme = true, bool corruptDeps = false, bool withPerm = true)
    {
        string dir = Path.Combine(Path.GetTempPath(), "zeesdr-sbc-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(dir);
        byte[] srcBytes = [1, 2, 3, 4], depsBytes = [5, 6, 7, 8];
        File.WriteAllBytes(Path.Combine(dir, Src), srcBytes);
        File.WriteAllBytes(Path.Combine(dir, Deps), depsBytes);
        string portable = Path.Combine(dir, "p.zip");
        using (ZipArchive z = ZipFile.Open(portable, ZipArchiveMode.Create))
        {
            if (withSrc) Entry(z, $"{Folder}/source/{Src}", srcBytes);
            if (withDeps) Entry(z, $"{Folder}/source/{Deps}", corruptDeps ? [9, 9] : depsBytes);
            if (withReadme) Entry(z, $"{Folder}/source/README-SOURCE.txt", Encoding.UTF8.GetBytes(Readme()));
            foreach (string f in new[] { "SOURCE.txt", "LICENSE.txt", "THIRD-PARTY-NOTICES.txt" }) Entry(z, $"{Folder}/{f}", [65]);
            if (withPerm) Entry(z, $"{Folder}/ADDITIONAL-PERMISSIONS.txt", [65]);
        }

        return (dir, portable);
    }

    private static (int code, string output) Run(string dir, string portable, string? iss)
    {
        var psi = new ProcessStartInfo("powershell.exe") { RedirectStandardOutput = true, RedirectStandardError = true, UseShellExecute = false, CreateNoWindow = true };
        foreach (string a in new[] { "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", Script, "-PortableZip", portable, "-Folder", Folder,
            "-SourceZip", Path.Combine(dir, Src), "-DepsZip", Path.Combine(dir, Deps) })
        {
            psi.ArgumentList.Add(a);
        }

        if (iss is not null)
        {
            psi.ArgumentList.Add("-InstallerScript");
            psi.ArgumentList.Add(iss);
        }

        using Process p = Process.Start(psi)!;
        string o = p.StandardOutput.ReadToEnd() + p.StandardError.ReadToEnd();
        p.WaitForExit();
        return (p.ExitCode, o);
    }

    [TestMethod]
    public void PassesWhenTheZipCarriesTheSourceAndTheInstallerInstallsIt()
    {
        (string dir, string portable) = Build();
        try
        {
            (int code, string output) = Run(dir, portable, Iss);
            Assert.AreEqual(0, code, output);
        }
        finally { Directory.Delete(dir, true); }
    }

    [TestMethod]
    [DataRow("src")]
    [DataRow("deps")]
    [DataRow("readme")]
    [DataRow("corrupt")]
    [DataRow("perm")]
    public void FailsWhenSomethingIsMissingFromTheZip(string what)
    {
        (string dir, string portable) = what switch
        {
            "src" => Build(withSrc: false),
            "deps" => Build(withDeps: false),
            "readme" => Build(withReadme: false),
            "corrupt" => Build(corruptDeps: true),
            _ => Build(withPerm: false),
        };
        try
        {
            (int code, string output) = Run(dir, portable, null);
            Assert.AreEqual(1, code, output);
        }
        finally { Directory.Delete(dir, true); }
    }

    [TestMethod]
    public void AcceptsBackslashEntryNamesAsWindowsPowerShellWritesThem()
    {
        backslashNames = true;
        (string dir, string portable) = Build();
        try
        {
            (int code, string output) = Run(dir, portable, Iss);
            Assert.AreEqual(0, code, output);
        }
        finally { Directory.Delete(dir, true); }
    }

    [TestMethod]
    public void FailsWhenTheInstallerScriptDoesNotInstallTheSource()
    {
        (string dir, string portable) = Build();
        try
        {
            string bad = Path.Combine(dir, "bad.iss");
            File.WriteAllText(bad, "[Files]\r\nSource: \"{#AppSourceDir}\\*\"; DestDir: \"{app}\"; Flags: ignoreversion recursesubdirs\r\n");
            (int code, string output) = Run(dir, portable, bad);
            Assert.AreEqual(1, code, output);
            StringAssert.Contains(output, "installer script");
        }
        finally { Directory.Delete(dir, true); }
    }

    [TestMethod]
    public void TheRealInstallerScriptAndAdditionalPermissionAreWiredUp()
    {
        string perm = File.ReadAllText(Path.Combine(TestPaths.RepoRoot, "docs", "ADDITIONAL-PERMISSIONS.md"));
        StringAssert.Contains(perm, "section 7");
        StringAssert.Contains(perm, "WinUI");
        StringAssert.Contains(perm, "lawyer");
        StringAssert.Contains(File.ReadAllText(Path.Combine(TestPaths.RepoRoot, "README.md")), "ADDITIONAL-PERMISSIONS");
        StringAssert.Contains(File.ReadAllText(Path.Combine(TestPaths.RepoRoot, "scripts", "make-notices.ps1")), "ADDITIONAL-PERMISSIONS");
        StringAssert.Contains(File.ReadAllText(Path.Combine(TestPaths.RepoRoot, "installer", "README-SOURCE.template.txt")), "ADDITIONAL-PERMISSIONS");
    }
}
