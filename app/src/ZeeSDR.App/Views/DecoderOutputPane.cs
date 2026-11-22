// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Specialized;
using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using ZeeSDR.App.Controls;
using ZeeSDR.App.Services;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>
/// The decoder output pane under the waterfall (Phase 4a P7): a tab per decoder that is on, each with its status and
/// its table, log and meter views; a 6 DIP grip on top drags its height (120–600 DIP, saved). Hidden while no decoder is
/// on. Built in code; UI thread only.
/// </summary>
public sealed class DecoderOutputPane : UserControl
{
    private readonly DecoderOutputPaneViewModel vm;
    private readonly TabView tabs = new()
    {
        IsAddTabButtonVisible = false,
        CanReorderTabs = false,
        CanDragTabs = false,
        TabWidthMode = TabViewWidthMode.SizeToContent,
    };

    private readonly Border grip;
    private double dragFromY;
    private double dragFromHeight;
    private bool dragging;

    public DecoderOutputPane(DecoderOutputPaneViewModel vm)
    {
        this.vm = vm ?? throw new ArgumentNullException(nameof(vm));
        AutomationProperties.SetAutomationId(this, AutomationIds.DecoderPane);
        AutomationProperties.SetName(this, Localization.S.Text(HelpKeys.DecodersOutputName));
        AutomationProperties.SetLandmarkType(this, Microsoft.UI.Xaml.Automation.Peers.AutomationLandmarkType.Custom);
        AutomationProperties.SetLocalizedLandmarkType(this, Localization.S.Text(HelpKeys.RegionsOutput));
        grip = new Border
        {
            Height = 6,
            Background = (Brush)Application.Current.Resources["CardStrokeColorDefaultBrush"],
        };
        AutomationProperties.SetName(grip, Localization.S.Text(HelpKeys.DecodersResizeOutput));
        grip.PointerPressed += OnGripPressed;
        grip.PointerMoved += OnGripMoved;
        grip.PointerReleased += OnGripReleased;
        grip.PointerCaptureLost += (_, _) => dragging = false;

        var root = new Grid { Background = (Brush)Application.Current.Resources["LayerFillColorDefaultBrush"] };
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
        root.Children.Add(grip);
        Grid.SetRow(tabs, 1);
        root.Children.Add(tabs);
        Content = root;
        tabs.SelectionChanged += (_, _) =>
        {
            if (!UiLifetime.IsClosed && tabs.SelectedItem is TabViewItem { Tag: DecoderTabViewModel t })
            {
                vm.SelectedTab = t;
            }
        };
        vm.Tabs.CollectionChanged += OnTabs;
        vm.PropertyChanged += OnChanged;
        Build();
    }

    protected override Microsoft.UI.Xaml.Automation.Peers.AutomationPeer OnCreateAutomationPeer() =>
        new Microsoft.UI.Xaml.Automation.Peers.FrameworkElementAutomationPeer(this);

    private void OnTabs(object? sender, NotifyCollectionChangedEventArgs e)
    {
        if (!UiLifetime.IsClosed)
        {
            Build();
        }
    }

    private void OnChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (UiLifetime.IsClosed)
        {
            return;
        }

        if (e.PropertyName == nameof(DecoderOutputPaneViewModel.Height))
        {
            Height = vm.Height;
        }
        else if (e.PropertyName == nameof(DecoderOutputPaneViewModel.SelectedTab))
        {
            foreach (TabViewItem item in tabs.TabItems.OfType<TabViewItem>())
            {
                if (ReferenceEquals(item.Tag, vm.SelectedTab))
                {
                    tabs.SelectedItem = item;
                }
            }
        }
    }

    /// <summary>The tabs built so far, with the status handler to take off when the tab goes (review M-7).</summary>
    private readonly Dictionary<DecoderTabViewModel, (TabViewItem Item, PropertyChangedEventHandler Handler)> built = [];

    /// <summary>Adds a tab once for each new decoder and removes the tabs of decoders that went; existing tabs are kept.</summary>
    private void Build()
    {
        Visibility = vm.IsVisible ? Visibility.Visible : Visibility.Collapsed;
        Height = vm.Height;
        foreach (DecoderTabViewModel gone in built.Keys.Where(t => !vm.Tabs.Contains(t)).ToList())
        {
            (TabViewItem item, PropertyChangedEventHandler handler) = built[gone];
            gone.PropertyChanged -= handler;
            tabs.TabItems.Remove(item);
            built.Remove(gone);
        }

        foreach (DecoderTabViewModel t in vm.Tabs)
        {
            if (built.ContainsKey(t))
            {
                continue;
            }

            var status = new TextBlock { Margin = new Thickness(12, 6, 12, 2), TextWrapping = TextWrapping.Wrap, FontSize = Services.TextScale.Caption, Text = t.Status };
            status.Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];
            PropertyChangedEventHandler handler = (_, _) =>
            {
                if (!UiLifetime.IsClosed)
                {
                    status.Text = t.Status;
                }
            };
            t.PropertyChanged += handler;
            var item = new TabViewItem { Header = t.Title, IsClosable = false, Tag = t, Content = TabContent(t, vm.Help, status) };
            AutomationProperties.SetAutomationId(item, AutomationIds.DecoderTab(t.Instance));
            tabs.TabItems.Add(item);
            built[t] = (item, handler);
        }

        foreach (KeyValuePair<DecoderTabViewModel, (TabViewItem Item, PropertyChangedEventHandler Handler)> kv in built)
        {
            if (ReferenceEquals(kv.Key, vm.SelectedTab))
            {
                tabs.SelectedItem = kv.Value.Item;
            }
        }
    }

    private static Grid TabContent(DecoderTabViewModel t, Shell.Help.HelpPack help, TextBlock status)
    {        var g = new Grid { ColumnSpacing = 8 };
        g.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        g.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
        g.Children.Add(status);
        var views = new Grid { ColumnSpacing = 8 };
        Grid.SetRow(views, 1);
        g.Children.Add(views);
        foreach (object v in t.Views)
        {
            UIElement? e = v switch
            {
                DecoderTableViewModel table => new DecoderTableView(table, AutomationIds.DecoderTable(t.Instance, table.View.Id)),
                DecoderLogViewModel log => new DecoderLogView(log, AutomationIds.DecoderLog(t.Instance, log.View.Id)),
                DecoderMeterViewModel { Style: "compass" } compass => new CompassMeter(compass, help, AutomationIds.DecoderMeter(t.Instance, compass.View.Id)),
                DecoderMeterViewModel meter => new DecoderMeterView(meter),
                _ => null,
            };
            if (e is null)
            {
                continue;
            }

            // The table takes the room; a log or meter sits to its right at a third of the width.
            views.ColumnDefinitions.Add(new ColumnDefinition { Width = v is DecoderTableViewModel ? new GridLength(2, GridUnitType.Star) : new GridLength(1, GridUnitType.Star) });
            Grid.SetColumn((FrameworkElement)e, views.ColumnDefinitions.Count - 1);
            views.Children.Add(e);
        }

        var images = t.Views.OfType<DecoderImageViewModel>().ToList();
        if (images.Count > 0)
        {
            // The pictures take the room (Phase 4b): the first column, ahead of any log.
            var pictures = new DecoderImagesView(t.Instance, images, help);
            views.ColumnDefinitions.Insert(0, new ColumnDefinition { Width = new GridLength(3, GridUnitType.Star) });
            foreach (UIElement child in views.Children)
            {
                Grid.SetColumn((FrameworkElement)child, Grid.GetColumn((FrameworkElement)child) + 1);
            }

            Grid.SetColumn(pictures, 0);
            views.Children.Add(pictures);
        }

        return g;
    }

    private void OnGripPressed(object sender, PointerRoutedEventArgs e)
    {
        dragging = grip.CapturePointer(e.Pointer);
        dragFromY = e.GetCurrentPoint(null).Position.Y;
        dragFromHeight = vm.Height;
    }

    private void OnGripMoved(object sender, PointerRoutedEventArgs e)
    {
        if (dragging && !UiLifetime.IsClosed)
        {
            vm.Height = dragFromHeight - (e.GetCurrentPoint(null).Position.Y - dragFromY); // up makes it taller
        }
    }

    private void OnGripReleased(object sender, PointerRoutedEventArgs e)
    {
        dragging = false;
        grip.ReleasePointerCapture(e.Pointer);
    }
}

/// <summary>
/// A notice before sensitive decoded content is first shown (pager messages, Phase 4a P4; APRS, Phase 4b Q8): the help pack's
/// copy, "I understand" or Cancel (the default, for Enter and Escape). Opened through <c>DialogGate</c> by the window.
/// </summary>
public abstract class DecoderNoticeDialog : ContentDialog
{
    private readonly string acceptId;
    private readonly string cancelId;

    protected DecoderNoticeDialog(Shell.Help.HelpPack help, (string Title, string Body, string Accept, string Cancel) keys,
        (string Dialog, string Text, string Accept, string Cancel) ids)
    {
        ArgumentNullException.ThrowIfNull(help);
        acceptId = ids.Accept;
        cancelId = ids.Cancel;
        Title = help.Text(keys.Title);
        PrimaryButtonText = help.Text(keys.Accept);
        CloseButtonText = help.Text(keys.Cancel);
        DefaultButton = ContentDialogButton.Close;
        AutomationProperties.SetAutomationId(this, ids.Dialog);
        var body = new TextBlock { Text = help.Text(keys.Body), TextWrapping = TextWrapping.Wrap, MaxWidth = 460 };
        AutomationProperties.SetAutomationId(body, ids.Text);
        Content = body;
        Opened += (_, _) => NameButtons(this);
    }

    private void NameButtons(DependencyObject d)
    {
        int n = VisualTreeHelper.GetChildrenCount(d);
        for (int i = 0; i < n; i++)
        {
            DependencyObject child = VisualTreeHelper.GetChild(d, i);
            if (child is Button b)
            {
                if (b.Name == "PrimaryButton" || Equals(b.Content, PrimaryButtonText))
                {
                    AutomationProperties.SetAutomationId(b, acceptId);
                }
                else if (b.Name == "CloseButton" || Equals(b.Content, CloseButtonText))
                {
                    AutomationProperties.SetAutomationId(b, cancelId);
                }
            }

            NameButtons(child);
        }
    }
}

/// <summary>The notice before pager messages are first shown (Phase 4a P4): the <c>pager.notice.*</c> copy.</summary>
public sealed class PagerNoticeDialog(Shell.Help.HelpPack help) : DecoderNoticeDialog(help,
    (Shell.Help.HelpKeys.PagerNoticeTitle, Shell.Help.HelpKeys.PagerNoticeBody, Shell.Help.HelpKeys.PagerNoticeAccept, Shell.Help.HelpKeys.PagerNoticeCancel),
    (AutomationIds.PagerNoticeDialog, AutomationIds.PagerNoticeText, AutomationIds.PagerNoticeAccept, AutomationIds.PagerNoticeCancel));

/// <summary>The notice before APRS positions and messages are first shown (Phase 4b Q8): the <c>aprs.notice.*</c> copy.</summary>
public sealed class AprsNoticeDialog(Shell.Help.HelpPack help) : DecoderNoticeDialog(help,
    (Shell.Help.HelpKeys.AprsNoticeTitle, Shell.Help.HelpKeys.AprsNoticeBody, Shell.Help.HelpKeys.AprsNoticeAccept, Shell.Help.HelpKeys.AprsNoticeCancel),
    (AutomationIds.AprsNoticeDialog, AutomationIds.AprsNoticeText, AutomationIds.AprsNoticeAccept, AutomationIds.AprsNoticeCancel));
