// THROWAWAY spike (Task 14). App.xaml exists only to pull in XamlControlsResources
// (code-only XamlControlsResources fails: "Cannot find a resource with the given key:
// AcrylicBackgroundFillColorDefaultBrush" because no IXamlMetadataProvider is generated).
// Everything else (MainWindow) is built in code.
//
// Usage: SpikeApp.exe [--measure] [--out <findings dir>]
using System;
using System.IO;
using System.Linq;
using Microsoft.UI.Xaml;

namespace SpikeApp;

public partial class App : Application
{
    private MainWindow? _window;

    public App()
    {
        InitializeComponent();
        UnhandledException += (_, e) => File.AppendAllText(
            Path.Combine(AppContext.BaseDirectory, "crash.txt"), e.Exception + "\n" + e.Message + "\n");
    }

    protected override void OnLaunched(LaunchActivatedEventArgs args)
    {
        var argv = Environment.GetCommandLineArgs();
        bool measure = argv.Contains("--measure");
        int oi = Array.IndexOf(argv, "--out");
        string outDir = oi >= 0 && oi + 1 < argv.Length ? argv[oi + 1] : Path.Combine(AppContext.BaseDirectory, "findings");

        _window = new MainWindow(measure);
        _window.Activate();
        if (measure)
        {
            var m = new Measure(_window, outDir);
            _ = m.RunAsync();
        }
    }
}
