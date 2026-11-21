// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Specialized;
using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using ZeeSDR.App.Services;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>
/// The Connections section's cards (Phase 3b P13), above the generated rows: for each network tool its status sentence,
/// last notice, address with Copy address, the connected programs (or "No programs connected.") with Disconnect all,
/// and for the rigctl server the WSJT-X, Gpredict and fldigi steps. Built in code; UI thread only.
/// </summary>
public sealed class ConnectionsSection : UserControl
{
    private readonly ConnectionsViewModel vm;
    private readonly HelpPack help;
    private readonly StackPanel cards = new() { Spacing = 12 };

    public ConnectionsSection(ConnectionsViewModel vm, HelpPack help)
    {
        this.vm = vm ?? throw new ArgumentNullException(nameof(vm));
        this.help = help ?? throw new ArgumentNullException(nameof(help));
        AutomationProperties.SetAutomationId(this, AutomationIds.ConnectionsSection);
        var intro = new TextBlock { Text = help.Text(HelpKeys.ConnectionsIntro), TextWrapping = TextWrapping.Wrap, Foreground = Secondary };
        Content = new StackPanel { Margin = new Thickness(12, 4, 12, 8), Spacing = 8, Children = { intro, cards } };
        vm.Tools.CollectionChanged += OnTools;
        Build();
    }

    private static Brush Secondary => (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];

    /// <summary>A UserControl has no automation peer of its own; the section is a group in UI Automation.</summary>
    protected override Microsoft.UI.Xaml.Automation.Peers.AutomationPeer OnCreateAutomationPeer() => new GroupPeer(this);

    private sealed class GroupPeer(FrameworkElement owner) : Microsoft.UI.Xaml.Automation.Peers.FrameworkElementAutomationPeer(owner)
    {
        protected override Microsoft.UI.Xaml.Automation.Peers.AutomationControlType GetAutomationControlTypeCore() =>
            Microsoft.UI.Xaml.Automation.Peers.AutomationControlType.Group;

        protected override string GetClassNameCore() => "ConnectionsGroup";
    }

    private void OnTools(object? sender, NotifyCollectionChangedEventArgs e)
    {
        if (!UiLifetime.IsClosed)
        {
            Build();
        }
    }

    private void Build()
    {
        cards.Children.Clear();
        foreach (ConnectionToolViewModel t in vm.Tools)
        {
            cards.Children.Add(new ToolCard(t, help));
        }
    }

    /// <summary>One tool's card; it follows its view-model.</summary>
    private sealed class ToolCard : UserControl
    {
        private readonly ConnectionToolViewModel t;
        private readonly HelpPack help;
        private readonly TextBlock status = new() { TextWrapping = TextWrapping.Wrap };
        private readonly TextBlock notice = new() { TextWrapping = TextWrapping.Wrap, FontSize = Services.TextScale.Caption };
        private readonly TextBlock address = new() { VerticalAlignment = VerticalAlignment.Center, FontFamily = new FontFamily("Consolas") };
        private readonly StackPanel list = new() { Spacing = 2 };
        private readonly TextBlock none = new() { FontSize = Services.TextScale.Caption };
        private readonly Button disconnect = new();
        private readonly TextBlock explanation = new() { TextWrapping = TextWrapping.Wrap };
        private readonly TextBlock bandwidth = new() { TextWrapping = TextWrapping.Wrap };
        private readonly TextBlock dataRate = new() { TextWrapping = TextWrapping.Wrap };
        private readonly TextBlock dropped = new() { TextWrapping = TextWrapping.Wrap };

        public ToolCard(ConnectionToolViewModel t, HelpPack help)
        {
            this.t = t;
            this.help = help;
            string owner = t.Owner;
            AutomationProperties.SetAutomationId(this, AutomationIds.ConnectionTool(owner));
            AutomationProperties.SetName(this, t.Title);
            AutomationProperties.SetAutomationId(status, AutomationIds.ConnectionStatus(owner));
            AutomationProperties.SetLiveSetting(status, Microsoft.UI.Xaml.Automation.Peers.AutomationLiveSetting.Polite);
            AutomationProperties.SetAutomationId(list, AutomationIds.ConnectionList(owner));
            AutomationProperties.SetAutomationId(address, AutomationIds.ConnectionAddress(owner));
            AutomationProperties.SetName(list, Localization.S.Fill(HelpKeys.ConnectionsProgramsOf, ("title", t.Title)));
            notice.Foreground = Secondary;
            none.Foreground = Secondary;

            var copy = new Button { Content = help.Text(HelpKeys.ConnectionsCopyAddress), Command = t.CopyAddressCommand };
            AutomationProperties.SetAutomationId(copy, AutomationIds.ConnectionCopy(owner));
            disconnect.Content = help.Text(HelpKeys.ConnectionsDisconnectAll);
            disconnect.Command = t.DisconnectAllCommand;

            explanation.Foreground = Secondary;
            AutomationProperties.SetAutomationId(explanation, AutomationIds.ConnectionExplain(owner));
            AutomationProperties.SetAutomationId(bandwidth, AutomationIds.ConnectionBandwidth(owner));
            AutomationProperties.SetAutomationId(dataRate, AutomationIds.ConnectionDataRate(owner));
            AutomationProperties.SetAutomationId(dropped, AutomationIds.ConnectionDropped(owner));
            AutomationProperties.SetLiveSetting(dropped, Microsoft.UI.Xaml.Automation.Peers.AutomationLiveSetting.Polite);
            AutomationProperties.SetName(copy, Localization.S.Fill(HelpKeys.ConnectionsCopyAddressOf, ("title", t.Title)));
            AutomationProperties.SetName(disconnect, Localization.S.Fill(HelpKeys.ConnectionsDisconnectAllOf, ("title", t.Title)));

            var addressRow = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, Children = { address, copy } };
            var panel = new StackPanel
            {
                Spacing = 6,
                Padding = new Thickness(12),
                Children =
                {
                    new TextBlock { Text = t.Title, Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"] },
                    explanation, status, notice, addressRow, bandwidth, dataRate, dropped, none, list, disconnect,
                },
            };

            if (t.HowToSteps.Count > 0)
            {
                var steps = new StackPanel { Spacing = 8 };
                foreach (HowTo h in t.HowToSteps)
                {
                    var block = new StackPanel { Spacing = 2 };
                    block.Children.Add(new TextBlock { Text = h.Program, Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"] });
                    int n = 1;
                    foreach (string s in h.Steps)
                    {
                        block.Children.Add(new TextBlock { Text = Localization.S.Fill(HelpKeys.ConnectionsStep, ("n", (n++).ToString(System.Globalization.CultureInfo.InvariantCulture)), ("step", s)), TextWrapping = TextWrapping.Wrap });
                    }

                    steps.Children.Add(block);
                }

                var howTo = new Expander
                {
                    Header = new TextBlock { Text = t.HowToTitle, TextWrapping = TextWrapping.Wrap },
                    Content = steps,
                    HorizontalAlignment = HorizontalAlignment.Stretch,
                    HorizontalContentAlignment = HorizontalAlignment.Stretch,
                };
                AutomationProperties.SetAutomationId(howTo, AutomationIds.ConnectionHowTo(owner));
                AutomationProperties.SetName(howTo, t.HowToTitle);
                panel.Children.Add(howTo);
            }

            Content = new Border
            {
                CornerRadius = new CornerRadius(6),
                BorderThickness = new Thickness(1),
                BorderBrush = (Brush)Application.Current.Resources["CardStrokeColorDefaultBrush"],
                Background = (Brush)Application.Current.Resources["CardBackgroundFillColorDefaultBrush"],
                Child = panel,
            };

            t.PropertyChanged += OnChanged;
            t.Connections.CollectionChanged += OnRows;
            Show();
            ShowRows();
        }

        protected override Microsoft.UI.Xaml.Automation.Peers.AutomationPeer OnCreateAutomationPeer() => new GroupPeer(this);

        private void OnChanged(object? sender, PropertyChangedEventArgs e)
        {
            if (!UiLifetime.IsClosed)
            {
                Show();
            }
        }

        private void OnRows(object? sender, NotifyCollectionChangedEventArgs e)
        {
            if (!UiLifetime.IsClosed)
            {
                ShowRows();
            }
        }

        private void Show()
        {
            status.Text = t.Status;
            AutomationProperties.SetName(status, t.Status);
            notice.Text = t.Notice;
            notice.Visibility = t.Notice.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
            address.Text = t.Address;
            address.Visibility = t.Address.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
            ShowLine(explanation, t.Explanation);
            ShowLine(bandwidth, t.BandwidthText);
            ShowLine(dataRate, t.DataRateText);
            ShowLine(dropped, t.DroppedText);
            none.Text = t.NoPrograms;
            none.Visibility = t.NoPrograms.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
            disconnect.Visibility = t.Clients > 0 ? Visibility.Visible : Visibility.Collapsed;
        }

        private static void ShowLine(TextBlock block, string text)
        {
            block.Text = text;
            AutomationProperties.SetName(block, text);
            block.Visibility = text.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
        }

        private void ShowRows()
        {
            list.Children.Clear();
            foreach (ConnectionRow r in t.Connections)
            {
                var row = new TextBlock { Text = t.Describe(r), FontSize = Services.TextScale.Caption };
                AutomationProperties.SetName(row, row.Text);
                list.Children.Add(row);
            }

            Show();
        }
    }
}
