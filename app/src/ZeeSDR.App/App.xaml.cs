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
}
