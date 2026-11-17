// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Xaml;

namespace ZeeSDR.App;

/// <summary>The application. Command-line arguments are tolerated but not parsed yet (CommandLine comes in Task 12).</summary>
public partial class App : Application
{
    private MainWindow? window;

    public App()
    {
        InitializeComponent();
    }

    protected override void OnLaunched(LaunchActivatedEventArgs args)
    {
        window = new MainWindow();
        window.Activate();
    }
}
