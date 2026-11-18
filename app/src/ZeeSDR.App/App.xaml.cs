// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Xaml;

namespace ZeeSDR.App;

/// <summary>The application: one main window for the parsed command line (<see cref="Program.Main"/>).</summary>
public partial class App : Application
{
    private readonly CommandLine commandLine;

    public App(CommandLine commandLine)
    {
        this.commandLine = commandLine ?? throw new ArgumentNullException(nameof(commandLine));
        InitializeComponent();
        UnhandledException += OnUnhandledException;
    }

    /// <summary>The main window once launched; the single-instance redirect brings it to the front.</summary>
    public MainWindow? Window { get; private set; }

    protected override void OnLaunched(LaunchActivatedEventArgs args)
    {
        MainWindow w = new(commandLine);
        Window = w;
        Microsoft.UI.Dispatching.DispatcherQueue dq = w.DispatcherQueue;
        Program.SecondLaunch = () => dq.TryEnqueue(w.BringToFront);
        w.Activate();
        w.Begin();
    }

    /// <summary>
    /// A crash on the UI thread: the reason goes to the log before the process ends (it is not marked handled). FileLog
    /// writes and closes the file for every line, so the line is on disk when this returns.
    /// </summary>
    private void OnUnhandledException(object sender, Microsoft.UI.Xaml.UnhandledExceptionEventArgs e)
    {
        try
        {
            Window?.Composition.Log.Error($"unhandled exception: {e.Exception?.ToString() ?? e.Message}");
        }
#pragma warning disable CA1031 // The process is going down; logging must not throw instead.
        catch (Exception)
#pragma warning restore CA1031
        {
        }
    }
}
