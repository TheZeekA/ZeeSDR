// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using ZeeSDR.Shell.Help;

namespace ZeeSDR.App.Views;

/// <summary>
/// The plain warning before other computers can connect (Phase 3b P8, ruling I2): which tool on which port, then the
/// help pack's <c>connections.lanWarning</c>. "Keep it on this computer" is the default button (Enter and Escape both
/// keep it local); only "Allow other computers" turns it on. Opened through <c>DialogGate</c> by the window.
/// </summary>
public sealed class LanWarningDialog : ContentDialog
{
    public LanWarningDialog(HelpPack help, string toolTitle, int port)
    {
        ArgumentNullException.ThrowIfNull(help);
        Title = help.Text(HelpKeys.ConnectionsLanWarningTitle);
        PrimaryButtonText = help.Text(HelpKeys.ConnectionsLanWarningConfirm);
        CloseButtonText = help.Text(HelpKeys.ConnectionsLanWarningCancel);
        DefaultButton = ContentDialogButton.Close;
        AutomationProperties.SetAutomationId(this, AutomationIds.LanWarningDialog);
        string tool = help.Text(HelpKeys.ConnectionsLanWarningTool).Replace("{tool}", toolTitle ?? "", StringComparison.Ordinal)
            .Replace("{port}", port > 0 ? port.ToString(System.Globalization.CultureInfo.InvariantCulture) : "?", StringComparison.Ordinal);
        var warning = new TextBlock { Text = help.Text(HelpKeys.ConnectionsLanWarning), TextWrapping = TextWrapping.Wrap };
        AutomationProperties.SetAutomationId(warning, AutomationIds.LanWarningText);
        Content = new StackPanel
        {
            Spacing = 10,
            MaxWidth = 460,
            Children =
            {
                new TextBlock { Text = tool, TextWrapping = TextWrapping.Wrap, Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"] },
                warning,
            },
        };
        Opened += (_, _) => NameButtons(this);
    }

    /// <summary>The buttons are template parts: they get their UI Automation ids once the dialog is open.</summary>
    private void NameButtons(DependencyObject d)
    {
        int n = Microsoft.UI.Xaml.Media.VisualTreeHelper.GetChildrenCount(d);
        for (int i = 0; i < n; i++)
        {
            DependencyObject child = Microsoft.UI.Xaml.Media.VisualTreeHelper.GetChild(d, i);
            if (child is Button b)
            {
                if (b.Name == "PrimaryButton" || Equals(b.Content, PrimaryButtonText))
                {
                    AutomationProperties.SetAutomationId(b, AutomationIds.LanWarningConfirm);
                }
                else if (b.Name == "CloseButton" || Equals(b.Content, CloseButtonText))
                {
                    AutomationProperties.SetAutomationId(b, AutomationIds.LanWarningCancel);
                }
            }

            NameButtons(child);
        }
    }
}
