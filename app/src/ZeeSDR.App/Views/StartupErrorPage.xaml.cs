// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>The full-window startup error: a centred icon, the title, the (selectable) message, "Open log folder" and "Quit".</summary>
public sealed partial class StartupErrorPage : UserControl
{
    private readonly string logsDir;
    private readonly Action quit;

    public StartupErrorPage(StartupResult result, string logsDir, Action quit)
    {
        ArgumentNullException.ThrowIfNull(result);
        this.logsDir = logsDir ?? throw new ArgumentNullException(nameof(logsDir));
        this.quit = quit ?? throw new ArgumentNullException(nameof(quit));
        InitializeComponent();
        Result = result;
        TitleText.Text = result.Title;
        MessageText.Text = result.Message;
    }

    /// <summary>What failed.</summary>
    public StartupResult Result { get; }

    private void OnOpenLogs(object sender, RoutedEventArgs e)
    {
        try
        {
            Directory.CreateDirectory(logsDir);
            using Process? p = Process.Start(new ProcessStartInfo("explorer.exe") { ArgumentList = { logsDir }, UseShellExecute = false });
        }
#pragma warning disable CA1031 // Opening the folder is a convenience; the path is shown instead.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            MessageText.Text = Result.Message + Environment.NewLine + Environment.NewLine + Localization.S.Fill(HelpKeys.StartupErrorLogsIn, ("dir", logsDir), ("reason", ex.Message));
        }
    }

    private void OnQuit(object sender, RoutedEventArgs e) => quit();
}
