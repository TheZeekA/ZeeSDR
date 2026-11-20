// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using ZeeSDR.Shell.Recording;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Services;

/// <summary>
/// Opens what the Recordings list shows (P8): a folder in Explorer, started with an argument list (never a command line
/// built from the path), and a listed <c>.wav</c> with its Windows app (ShellExecute, verb <c>open</c>). Nothing else is
/// opened: <see cref="LaunchRules"/> is checked right before each start. Failures are logged and reported as false
/// (the view-model posts <c>recordings.openFailed</c>).
/// </summary>
internal sealed class RecordingLauncher(Action<string> log) : IRecordingLauncher
{
    private readonly Action<string> log = log ?? throw new ArgumentNullException(nameof(log));

    public bool OpenFolder(string path)
    {
        string? why;
        try
        {
            why = LaunchRules.FolderProblem(path, Directory.Exists, File.GetAttributes);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            why = e.GetType().Name;
        }

        if (why is not null)
        {
            log($"recordings: not opening the folder {path}: {why}");
            return false;
        }

        try
        {
            var psi = new ProcessStartInfo(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Windows), "explorer.exe"))
            {
                UseShellExecute = false,
            };

            // A trailing separator, so Explorer takes the whole argument as the folder.
            psi.ArgumentList.Add(path.EndsWith('\\') ? path : path + "\\");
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

    public bool OpenFile(string path, string folder)
    {
        string? why;
        try
        {
            why = LaunchRules.FileProblem(path, folder, File.Exists, File.GetAttributes);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            why = e.GetType().Name;
        }

        if (why is not null)
        {
            log($"recordings: not opening {path}: {why}");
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
