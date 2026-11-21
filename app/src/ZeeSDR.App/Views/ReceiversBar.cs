// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Specialized;
using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Automation.Peers;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using ZeeSDR.App.Services;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>
/// The receivers bar (3c), at the top of the Radio section: a pill per receiver (its colour, name, frequency and mode;
/// the selected one outlined) that selects it, a mute button and, while there are several, a remove button; then "Add a
/// receiver", disabled at four with the reason as its tooltip, and a refusal's sentence. Click-to-select on the
/// waterfall and the chip hover card wait for renderer ABI 3. Built in code; UI thread only.
/// </summary>
public sealed class ReceiversBar : UserControl
{
    /// <summary>The receivers' accent colours by <see cref="ReceiverItem.ColorIndex"/> (0 is the theme's accent).</summary>
    private static readonly Windows.UI.Color[] Accents =
    [
        Windows.UI.Color.FromArgb(0xFF, 0x3A, 0x96, 0xDD),
        Windows.UI.Color.FromArgb(0xFF, 0xE8, 0x91, 0x2D),
        Windows.UI.Color.FromArgb(0xFF, 0x2D, 0xB8, 0xA8),
        Windows.UI.Color.FromArgb(0xFF, 0xC4, 0x51, 0xC9),
    ];

    private readonly ReceiversViewModel vm;
    private readonly HelpPack help;
    private readonly Action<string> log;
    private readonly StackPanel pills = new() { Spacing = 6 };
    private readonly Button add = new();
    private readonly TextBlock error = new() { TextWrapping = TextWrapping.Wrap };
    private bool busy;

    public ReceiversBar(ReceiversViewModel vm, HelpPack help, Action<string> log)
    {
        this.vm = vm ?? throw new ArgumentNullException(nameof(vm));
        this.help = help ?? throw new ArgumentNullException(nameof(help));
        this.log = log ?? throw new ArgumentNullException(nameof(log));
        AutomationProperties.SetAutomationId(this, AutomationIds.ReceiversBar);
        AutomationProperties.SetName(this, help.Text(HelpKeys.ReceiversTitle));
        AutomationProperties.SetAutomationId(add, AutomationIds.ReceiverAdd);
        add.Content = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            Spacing = 6,
            Children = { new FontIcon { Glyph = "", FontSize = 12 }, new TextBlock { Text = help.Text(HelpKeys.ReceiversAddLabel) } },
        };
        add.Click += (_, _) => Run(vm.AddAsync);
        error.Foreground = (Brush)Application.Current.Resources["SystemFillColorCriticalBrush"];
        AutomationProperties.SetLiveSetting(error, AutomationLiveSetting.Polite);
        Content = new StackPanel { Margin = new Thickness(12, 4, 12, 8), Spacing = 6, Children = { pills, add, error } };
        vm.Items.CollectionChanged += OnItems;
        vm.PropertyChanged += OnVm;
        Build();
        ShowState();
    }

    protected override AutomationPeer OnCreateAutomationPeer() => new GroupPeer(this);

    private static Brush Secondary => (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];

    private void OnItems(object? sender, NotifyCollectionChangedEventArgs e)
    {
        if (!UiLifetime.IsClosed)
        {
            Build();
            ShowState();
        }
    }

    private void OnVm(object? sender, PropertyChangedEventArgs e)
    {
        if (!UiLifetime.IsClosed)
        {
            ShowState();
        }
    }

    private void ShowState()
    {
        add.IsEnabled = vm.CanAdd && !busy;
        ToolTipService.SetToolTip(add, vm.AddTooltip);
        AutomationProperties.SetName(add, vm.CanAdd ? help.Text(HelpKeys.ReceiversAddLabel) : vm.AddTooltip);
        AutomationProperties.SetHelpText(add, vm.AddTooltip);
        error.Text = vm.Error ?? "";
        error.Visibility = string.IsNullOrEmpty(vm.Error) ? Visibility.Collapsed : Visibility.Visible;
    }

    /// <summary>One action at a time; the bar stays usable when it fails (the view-model keeps the reason).</summary>
    private async void Run(Func<Task> action)
    {
        if (busy)
        {
            return;
        }

        busy = true;
        ShowState();
        try
        {
            await action().ConfigureAwait(true);
        }
#pragma warning disable CA1031 // A UI event handler: never crash the app over a receiver action.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            log("receivers: " + ex.Message);
        }
        finally
        {
            busy = false;
            if (!UiLifetime.IsClosed)
            {
                ShowState();
            }
        }
    }

    private void Build()
    {
        pills.Children.Clear();
        bool several = vm.HasSeveral;
        pills.Visibility = several ? Visibility.Visible : Visibility.Collapsed; // one receiver: just "Add a receiver"
        foreach (ReceiverItem item in vm.Items)
        {
            pills.Children.Add(Pill(item, several));
        }
    }

    private Grid Pill(ReceiverItem item, bool several)
    {
        string name = item.Name;
        var accent = new SolidColorBrush(Accents[Math.Clamp(item.ColorIndex, 0, Accents.Length - 1)]);
        var select = new Button
        {
            HorizontalAlignment = HorizontalAlignment.Stretch,
            HorizontalContentAlignment = HorizontalAlignment.Left,
            BorderBrush = item.Selected ? accent : (Brush)Application.Current.Resources["ControlStrokeColorDefaultBrush"],
            BorderThickness = new Thickness(item.Selected ? 2 : 1),
            Content = new StackPanel
            {
                Orientation = Orientation.Horizontal,
                Spacing = 8,
                Children =
                {
                    new Microsoft.UI.Xaml.Shapes.Ellipse { Width = 10, Height = 10, Fill = accent, VerticalAlignment = VerticalAlignment.Center },
                    new TextBlock { Text = name, Style = (Style)Application.Current.Resources[item.Selected ? "BodyStrongTextBlockStyle" : "BodyTextBlockStyle"] },
                    new TextBlock { Text = Describe(item), Foreground = Secondary },
                },
            },
        };
        AutomationProperties.SetAutomationId(select, AutomationIds.Receiver(name));
        AutomationProperties.SetName(select, item.Selected
            ? TextTemplate.Fill(help.Text(HelpKeys.ReceiversItemNameSelected), ("name", name), ("description", Describe(item)), ("selected", help.Text(HelpKeys.ReceiversSelected)))
            : TextTemplate.Fill(help.Text(HelpKeys.ReceiversItemName), ("name", name), ("description", Describe(item))));
        ToolTipService.SetToolTip(select, help.Text(HelpKeys.ReceiversSelect).Replace("{name}", name, StringComparison.Ordinal));
        select.Click += (_, _) => Run(() => item.Selected ? Task.CompletedTask : vm.SelectAsync(name));

        string muteText = help.Text(item.Muted ? HelpKeys.ReceiversUnmute : HelpKeys.ReceiversMute).Replace("{name}", name, StringComparison.Ordinal);
        var mute = new Button { Content = new FontIcon { Glyph = item.Muted ? "" : "", FontSize = 14 }, Margin = new Thickness(4, 0, 0, 0) };
        AutomationProperties.SetAutomationId(mute, AutomationIds.ReceiverMute(name));
        AutomationProperties.SetName(mute, muteText);
        ToolTipService.SetToolTip(mute, muteText);
        mute.Click += (_, _) => Run(() => vm.ToggleMuteAsync(name));

        var remove = new Button
        {
            Content = new FontIcon { Glyph = "", FontSize = 12 },
            Margin = new Thickness(4, 0, 0, 0),
            Visibility = several ? Visibility.Visible : Visibility.Collapsed,
        };
        string removeText = help.Text(HelpKeys.ReceiversRemoveTitle).Replace("{name}", name, StringComparison.Ordinal).TrimEnd('?');
        AutomationProperties.SetAutomationId(remove, AutomationIds.ReceiverRemove(name));
        AutomationProperties.SetName(remove, removeText);
        ToolTipService.SetToolTip(remove, removeText);
        remove.Click += (_, _) => Run(() => vm.RemoveAsync(name));

        var row = new Grid { ColumnDefinitions = { new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) }, new ColumnDefinition(), new ColumnDefinition() } };
        Grid.SetColumn(mute, 1);
        Grid.SetColumn(remove, 2);
        row.Children.Add(select);
        row.Children.Add(mute);
        row.Children.Add(remove);
        return row;
    }

    private static string Describe(ReceiverItem item) => item.Mode.Length > 0 ? $"{item.FrequencyText} {item.Mode}" : item.FrequencyText;

    private sealed class GroupPeer(FrameworkElement owner) : FrameworkElementAutomationPeer(owner)
    {
        protected override AutomationControlType GetAutomationControlTypeCore() => AutomationControlType.Group;

        protected override string GetClassNameCore() => "ReceiversGroup";
    }
}
