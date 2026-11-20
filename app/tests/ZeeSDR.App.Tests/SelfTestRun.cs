// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.App.Tests;

/// <summary>Runs <c>ZeeSDR.exe --self-test &lt;seconds&gt; &lt;args&gt;</c> with a throwaway config root and returns what the self-test wrote.</summary>
internal static class SelfTestRun
{
    public static (int Code, string[] Lines, string Diagnostics) Steps(string args, int seconds, CancellationToken ct)
    {
        string root = TestPaths.NewTempDir("selftest-steps");
        string outFile = Path.Combine(root, "self-test-out.txt");
        var psi = new ProcessStartInfo(TestPaths.AppExe)
        {
            UseShellExecute = false,
            Environment = { [TestPaths.NoAudioVariable] = "1", [TestPaths.NoRtlSdrVariable] = "1" },
            WorkingDirectory = Path.GetDirectoryName(TestPaths.AppExe)!,
            Arguments = $"--config-root \"{root}\" --adapter warp --mute --iq-file \"{UiSession.WavPath}\" --self-test {seconds} {args} --self-test-out \"{outFile}\"",
        };

        Process? p = null;
        try
        {
            p = Process.Start(psi);
            Assert.IsNotNull(p, "Process.Start returned null");
            Process proc = p;
            Bounded.Wait(() => proc.HasExited, TimeSpan.FromSeconds(seconds + 5), "the self-test to finish", ct);
            string[] lines = File.Exists(outFile) ? File.ReadAllLines(outFile) : [];
            string diag = "--- self-test output ---\n" + string.Join('\n', lines);
            Assert.IsNotEmpty(lines, "no self-test output");
            return (proc.ExitCode, lines, diag);
        }
        finally
        {
            if (p is not null)
            {
                UiSession.Kill(p, CancellationToken.None);
                p.Dispose();
            }
        }
    }
}
