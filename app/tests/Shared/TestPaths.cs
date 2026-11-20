// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Concurrent;

namespace ZeeSDR.Tests.Shared;

/// <summary>Well-known paths for tests: the repository root, the built app and per-test temporary directories.</summary>
internal static class TestPaths
{
#if DEBUG
    public const string Configuration = "Debug";
#else
    public const string Configuration = "Release";
#endif

    private static readonly ConcurrentBag<string> TempDirs = [];
    private static readonly Lazy<string> RepoRootLazy = new(FindRepoRoot);
    private static int processExitHooked;

    /// <summary>The repository root (the directory that contains <c>app\ZeeSDR.sln</c>).</summary>
    public static string RepoRoot => RepoRootLazy.Value;

    /// <summary>
    /// Set to 1 for every app and engine a test starts: the engine's audio sink then never opens a sound device (it still
    /// consumes the stream in real time). No test may make sound on the owner's speakers.
    /// </summary>
    public const string NoAudioVariable = "ZEESDR_TEST_NO_AUDIO";

    /// <summary>Set to 1 for every app and engine a test starts: the engine never opens a real RTL-SDR (the owner's may be in use).</summary>
    public const string NoRtlSdrVariable = "ZEESDR_TEST_NO_RTLSDR";

    /// <summary>The built <c>ZeeSDR.exe</c> for this configuration, or <c>ZEESDR_APP_EXE</c> when set.</summary>
    public static string AppExe
    {
        get
        {
            string? env = Environment.GetEnvironmentVariable("ZEESDR_APP_EXE");
            if (!string.IsNullOrWhiteSpace(env))
            {
                return Path.GetFullPath(env);
            }

            return Path.Combine(RepoRoot, "app", "src", "ZeeSDR.App", "bin", "x64", Configuration,
                "net10.0-windows10.0.26100.0", "win-x64", "ZeeSDR.exe");
        }
    }

    /// <summary>Creates a new, unique, empty directory. It is deleted at assembly cleanup (<see cref="DeleteTempDirs"/>).</summary>
    public static string NewTempDir(string prefix)
    {
        if (Interlocked.Exchange(ref processExitHooked, 1) == 0)
        {
            // Backstop for an assembly that has no [AssemblyCleanup] calling DeleteTempDirs.
            AppDomain.CurrentDomain.ProcessExit += (_, _) => DeleteTempDirs();
        }

        string dir = Path.Combine(Path.GetTempPath(), "zeesdr-tests", $"{prefix}-{Guid.NewGuid():N}");
        Directory.CreateDirectory(dir);
        TempDirs.Add(dir);
        return dir;
    }

    /// <summary>Deletes every directory made by <see cref="NewTempDir"/>. Best effort: never throws.</summary>
    public static void DeleteTempDirs()
    {
        while (TempDirs.TryTake(out string? dir))
        {
            try
            {
                if (Directory.Exists(dir))
                {
                    Directory.Delete(dir, recursive: true);
                }
            }
            catch (IOException)
            {
                // A child process may still hold a file; leave it for the OS temp cleanup.
            }
            catch (UnauthorizedAccessException)
            {
            }
        }
    }

    private static string FindRepoRoot()
    {
        for (var dir = new DirectoryInfo(AppContext.BaseDirectory); dir is not null; dir = dir.Parent)
        {
            if (File.Exists(Path.Combine(dir.FullName, "app", "ZeeSDR.sln")))
            {
                return dir.FullName;
            }
        }

        throw new InvalidOperationException($"repository root (with app\\ZeeSDR.sln) not found above {AppContext.BaseDirectory}");
    }
}
