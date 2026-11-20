// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Services;

/// <summary>
/// Opens what the Recordings list shows (P8): a folder in Explorer, started with an argument list (never a command line
/// built from the path), and a listed <c>.wav</c> with its Windows app (ShellExecute, verb <c>open</c>). Nothing else is
/// opened. Failures are logged and reported as false (the view-model posts <c>recordings.openFailed</c>).
/// </summary>
internal sealed class RecordingLauncher(Action<string> log) : IRecordingLauncher
{
    private readonly Action<string> log = log ?? throw new ArgumentNullException(nameof(log));

    public bool OpenFolder(string path)
    {
        // Only a local drive folder the engine would take (no switches, UNC or device paths reach Explorer).
        if (string.IsNullOrEmpty(path) || FolderPath.Problem(path) is not null || !Directory.Exists(path))
        {
            log("recordings: not opening the folder " + path);
            return false;
        }

        try
        {
            var psi = new ProcessStartInfo(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Windows), "explorer.exe"))
            {
                UseShellExecute = false,
            };
            psi.ArgumentList.Add(path);
            Process.Start(psi)?.Dispose();
            return true;
        }
#pragma warning disable CA1031 // A failed launch is reported, never a crash.
        catch (Exception e)
#pragma warning restore CA1031
        {
            log("recordings: opening the folder failed: " + e.Message);
            return false;
        }
    }

    public bool OpenFile(string path)
    {
        if (string.IsNullOrEmpty(path) || !Path.IsPathFullyQualified(path) || !path.EndsWith(".wav", StringComparison.OrdinalIgnoreCase) || !File.Exists(path))
        {
            log("recordings: not opening " + path);
            return false;
        }

        try
        {
            Process.Start(new ProcessStartInfo(path) { UseShellExecute = true, Verb = "open" })?.Dispose();
            return true;
        }
#pragma warning disable CA1031 // A failed launch (no app for .wav) is reported, never a crash.
        catch (Exception e)
#pragma warning restore CA1031
        {
            log("recordings: opening " + path + " failed: " + e.Message);
            return false;
        }
    }
}
