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
        FocusVisualKind = FocusVisualKind.HighVisibility; // a thick two-colour focus rectangle on every focusable element (5a P8)
        UnhandledException += OnUnhandledException;
        AppDomain.CurrentDomain.UnhandledException += OnDomainUnhandledException;
        TaskScheduler.UnobservedTaskException += OnUnobservedTaskException;
    }

    /// <summary>The main window once launched; the single-instance redirect brings it to the front.</summary>
    public MainWindow? Window { get; private set; }

    protected override void OnLaunched(LaunchActivatedEventArgs args)
    {
        // Windows "Text size" is scaled by WinUI itself; --text-scale stands in for it (test only). The resources exist only now, and no window yet.
        if (commandLine.TextScale is { } scale)
        {
            Services.TextScale.Apply(scale, Resources);
        }

        MainWindow w = new(commandLine);
        Window = w;
        Microsoft.UI.Dispatching.DispatcherQueue dq = w.DispatcherQueue;
        Program.SecondLaunch = () => dq.TryEnqueue(w.BringToFront);
        w.Activate();
        w.Begin();
    }

    /// <summary>A crash on any other thread (5a P13): the reason is on disk before the process ends (ruling I7: only this line is flushed).</summary>
    private void OnDomainUnhandledException(object sender, System.UnhandledExceptionEventArgs e)
    {
        try
        {
            Window?.Composition.Log.Error($"unhandled exception: {e.ExceptionObject}", flushToDisk: true);
        }
#pragma warning disable CA1031 // The process is going down; logging must not throw instead.
        catch (Exception)
#pragma warning restore CA1031
        {
        }
    }

    /// <summary>A task that failed and nobody looked at: logged, not marked observed (5a P13: behaviour isn't changed).</summary>
    private void OnUnobservedTaskException(object? sender, UnobservedTaskExceptionEventArgs e)
    {
        try
        {
            Window?.Composition.Log.Error($"unobserved task exception: {e.Exception}");
        }
#pragma warning disable CA1031 // A finalizer thread: logging must not throw.
        catch (Exception)
#pragma warning restore CA1031
        {
        }
    }

    /// <summary>
    /// A crash on the UI thread: the reason goes to the log before the process ends (it is not marked handled). FileLog
    /// writes and closes the file for every line, so the line is on disk when this returns.
    /// </summary>
    private void OnUnhandledException(object sender, Microsoft.UI.Xaml.UnhandledExceptionEventArgs e)
    {
        try
        {
            Window?.Composition.Log.Error($"unhandled exception: {e.Exception?.ToString() ?? e.Message}", flushToDisk: true);
        }
#pragma warning disable CA1031 // The process is going down; logging must not throw instead.
        catch (Exception)
#pragma warning restore CA1031
        {
        }
    }
}
