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
/// The Decoders section's cards (Phase 4a P8), above the decoders' own settings rows: a card per decoder the engine
/// has, with its title and one-sentence summary, Turn on / Turn off, the decoder's status sentence, "Move to where I'm
/// listening" while on, a refusal's sentence, and a preset's offer. Built in code; UI thread only.
/// </summary>
public sealed class DecodersSection : UserControl
{
    private readonly DecodersViewModel vm;
    private readonly StackPanel cards = new() { Spacing = 12 };

    public DecodersSection(DecodersViewModel vm)
    {
        this.vm = vm ?? throw new ArgumentNullException(nameof(vm));
        AutomationProperties.SetAutomationId(this, AutomationIds.DecodersSection);
        AutomationProperties.SetName(this, Localization.S.Text(HelpKeys.DecodersSectionName));
        Content = new StackPanel { Margin = new Thickness(12, 4, 12, 8), Children = { cards } };
        vm.Cards.CollectionChanged += OnCards;
        Build();
    }

    protected override Microsoft.UI.Xaml.Automation.Peers.AutomationPeer OnCreateAutomationPeer() => new GroupPeer(this);

    private static Brush Secondary => (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];

    private void OnCards(object? sender, NotifyCollectionChangedEventArgs e)
    {
        if (!UiLifetime.IsClosed)
        {
            Build();
        }
    }

    private void Build()
    {
        cards.Children.Clear();
        if (vm.Cards.Count == 0)
        {
            cards.Children.Add(new TextBlock { Text = Localization.S.Text(HelpKeys.DecodersNoneInstalled), Foreground = Secondary, TextWrapping = TextWrapping.Wrap });
        }

        foreach (DecoderCardViewModel c in vm.Cards)
        {
            cards.Children.Add(new Card(c));
        }
    }

    private sealed class GroupPeer(FrameworkElement owner) : Microsoft.UI.Xaml.Automation.Peers.FrameworkElementAutomationPeer(owner)
    {
        protected override Microsoft.UI.Xaml.Automation.Peers.AutomationControlType GetAutomationControlTypeCore() =>
            Microsoft.UI.Xaml.Automation.Peers.AutomationControlType.Group;

        protected override string GetClassNameCore() => "DecodersGroup";
    }

    /// <summary>One decoder's card; it follows its view-model.</summary>
    private sealed class Card : UserControl
    {
        private readonly DecoderCardViewModel c;
        private readonly Button toggle = new();
        private readonly Button move = new();
        private readonly Button offer = new();
        private readonly TextBlock badge = new() { TextWrapping = TextWrapping.Wrap };
        private readonly TextBlock info = new() { TextWrapping = TextWrapping.Wrap };
        private readonly Expander more = new() { HorizontalAlignment = HorizontalAlignment.Stretch, HorizontalContentAlignment = HorizontalAlignment.Stretch };
        private readonly TextBlock status = new() { TextWrapping = TextWrapping.Wrap };
        private readonly TextBlock error = new() { TextWrapping = TextWrapping.Wrap };

        public Card(DecoderCardViewModel c)
        {
            this.c = c;
            AutomationProperties.SetAutomationId(this, AutomationIds.DecoderCard(c.Instance));
            AutomationProperties.SetName(this, c.Title);
            AutomationProperties.SetAutomationId(toggle, AutomationIds.DecoderToggle(c.Instance));
            AutomationProperties.SetAutomationId(move, AutomationIds.DecoderMove(c.Instance));
            AutomationProperties.SetAutomationId(status, AutomationIds.DecoderStatus(c.Instance));
            AutomationProperties.SetLiveSetting(status, Microsoft.UI.Xaml.Automation.Peers.AutomationLiveSetting.Polite);
            toggle.Command = c.ToggleCommand;
            move.Command = c.MoveCommand;
            move.Content = c.MoveText;
            badge.Text = c.Badge ?? "";
            badge.Visibility = c.Badge is null ? Visibility.Collapsed : Visibility.Visible;
            badge.Foreground = (Brush)Application.Current.Resources["SystemFillColorCautionBrush"];
            badge.FontWeight = Microsoft.UI.Text.FontWeights.SemiBold;
            AutomationProperties.SetAutomationId(badge, AutomationIds.DecoderBadge(c.Instance));
            info.Text = c.InfoText ?? "";
            info.Visibility = c.InfoText is null ? Visibility.Collapsed : Visibility.Visible;
            info.Foreground = Secondary;
            AutomationProperties.SetAutomationId(info, AutomationIds.DecoderInfo(c.Instance));
            more.Visibility = c.HelpText is null ? Visibility.Collapsed : Visibility.Visible;
            more.Header = c.HelpHeader;
            more.Content = new TextBlock { Text = c.HelpText ?? "", TextWrapping = TextWrapping.Wrap, Foreground = Secondary };
            AutomationProperties.SetAutomationId(more, AutomationIds.DecoderHelp(c.Instance));
            offer.Command = c.ToggleCommand;
            offer.Content = c.OfferText;
            offer.Style = (Style)Application.Current.Resources["AccentButtonStyle"];
            error.Foreground = (Brush)Application.Current.Resources["SystemFillColorCriticalBrush"];
            status.Foreground = Secondary;

            var buttons = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, Children = { toggle, move } };
            Content = new Border
            {
                CornerRadius = new CornerRadius(6),
                BorderThickness = new Thickness(1),
                BorderBrush = (Brush)Application.Current.Resources["CardStrokeColorDefaultBrush"],
                Background = (Brush)Application.Current.Resources["CardBackgroundFillColorDefaultBrush"],
                Child = new StackPanel
                {
                    Spacing = 6,
                    Padding = new Thickness(12),
                    Children =
                    {
                        new TextBlock { Text = c.Title, Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"] },
                        badge,
                        new TextBlock { Text = c.Summary, TextWrapping = TextWrapping.Wrap, Foreground = Secondary },
                        info, more,
                        offer, buttons, status, error,
                    },
                },
            };
            c.PropertyChanged += OnChanged;
            Show();
        }

        protected override Microsoft.UI.Xaml.Automation.Peers.AutomationPeer OnCreateAutomationPeer() => new GroupPeer(this);

        private void OnChanged(object? sender, PropertyChangedEventArgs e)
        {
            if (!UiLifetime.IsClosed)
            {
                Show();
            }
        }

        private void Show()
        {
            toggle.Content = c.ToggleText;
            AutomationProperties.SetName(toggle, Localization.S.Fill(HelpKeys.DecodersToggleName, ("toggle", c.ToggleText), ("title", c.Title.ToLowerInvariant())));
            move.Visibility = c.IsOn ? Visibility.Visible : Visibility.Collapsed;
            offer.Visibility = c.OfferedByPreset && !c.IsOn ? Visibility.Visible : Visibility.Collapsed;
            status.Text = c.Status;
            AutomationProperties.SetName(status, c.Status);
            status.Visibility = c.Status.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
            error.Text = c.Error ?? "";
            error.Visibility = string.IsNullOrEmpty(c.Error) ? Visibility.Collapsed : Visibility.Visible;
        }
    }
}
