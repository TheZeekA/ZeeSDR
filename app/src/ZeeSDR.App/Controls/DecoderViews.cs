// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Specialized;
using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Markup;
using Microsoft.UI.Xaml.Media;
using ZeeSDR.App.Services;
using ZeeSDR.Shell.Decoders;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Controls;

/// <summary>
/// A decoder's table view (Phase 4a P7): a header from the columns, then a virtualised list, newest first. A sensitive
/// table (pager messages, P4) has no selection, no context menu and no text selection; nothing in it can be copied,
/// saved or exported. Each row's cells are filled in code (no bindings), and Narrator reads the row as one sentence
/// ("Time 14:02:03, Pager number 1234567, …"). Built in code; UI thread only.
/// </summary>
public sealed class DecoderTableView : UserControl
{
    private readonly DecoderTableViewModel vm;
    private readonly ListView list;
    private readonly TextBlock empty;
    private readonly InfoBar gap;

    public DecoderTableView(DecoderTableViewModel vm, string automationId)
    {
        this.vm = vm ?? throw new ArgumentNullException(nameof(vm));
        list = new ListView
        {
            SelectionMode = ListViewSelectionMode.None,
            IsItemClickEnabled = false,
            CanDragItems = false,
            ItemsSource = vm.Rows,
            ItemTemplate = (DataTemplate)XamlReader.Load(
                "<DataTemplate xmlns=\"http://schemas.microsoft.com/winfx/2006/xaml/presentation\"><Grid ColumnSpacing=\"12\" /></DataTemplate>"),
        };
        list.ContainerContentChanging += OnContainer;
        AutomationProperties.SetAutomationId(list, automationId);
        AutomationProperties.SetName(list, vm.View.Title);
        empty = new TextBlock
        {
            Text = vm.EmptyText,
            Margin = new Thickness(12),
            Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
        };
        gap = new InfoBar { Message = vm.GapNoticeText, Severity = InfoBarSeverity.Warning, IsClosable = false, IsOpen = false };

        var header = Columns(true);
        foreach (DecoderColumn c in vm.Columns)
        {
            int i = header.Children.Count;
            var t = new TextBlock { Text = c.Title, Style = (Style)Application.Current.Resources["CaptionTextBlockStyle"], FontWeight = Microsoft.UI.Text.FontWeights.SemiBold };
            Grid.SetColumn(t, i);
            header.Children.Add(t);
        }

        header.Margin = new Thickness(12, 4, 12, 4);
        var root = new Grid();
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
        root.Children.Add(header);
        Grid.SetRow(gap, 1);
        root.Children.Add(gap);
        Grid.SetRow(list, 2);
        root.Children.Add(list);
        Grid.SetRow(empty, 2);
        root.Children.Add(empty);
        Content = root;
        vm.Rows.CollectionChanged += OnRows;
        vm.PropertyChanged += OnChanged;
        Show();
    }

    /// <summary>A grid with one column definition per table column: fixed widths for time and numbers, the rest shared.</summary>
    private Grid Columns(bool header)
    {
        var g = new Grid { ColumnSpacing = 12 };
        _ = header;
        foreach (DecoderColumn c in vm.Columns)
        {
            g.ColumnDefinitions.Add(new ColumnDefinition
            {
                Width = c.Kind switch
                {
                    CellKind.Time => new GridLength(72),
                    CellKind.Number => new GridLength(96),
                    CellKind.Frequency => new GridLength(110),
                    _ => new GridLength(1, GridUnitType.Star),
                },
            });
        }

        return g;
    }

    private void OnContainer(ListViewBase sender, ContainerContentChangingEventArgs args)
    {
        if (args.InRecycleQueue || args.Item is not DecoderTableRow row || args.ItemContainer.ContentTemplateRoot is not Grid g)
        {
            return;
        }

        if (g.ColumnDefinitions.Count != vm.Columns.Count)
        {
            g.ColumnDefinitions.Clear();
            foreach (ColumnDefinition d in Columns(false).ColumnDefinitions.ToList())
            {
                g.ColumnDefinitions.Add(new ColumnDefinition { Width = d.Width });
            }
        }

        g.Children.Clear();
        for (int i = 0; i < vm.Columns.Count; i++)
        {
            var t = new TextBlock
            {
                Text = i < row.Cells.Count ? row.Cells[i] : "",
                IsTextSelectionEnabled = false, // nothing to copy (P4)
                TextTrimming = TextTrimming.CharacterEllipsis,
                TextWrapping = vm.Columns[i].Kind == CellKind.Text ? TextWrapping.Wrap : TextWrapping.NoWrap,
                FontFamily = vm.Columns[i].Kind == CellKind.Text ? FontFamily.XamlAutoFontFamily : new FontFamily("Consolas"),
            };
            Grid.SetColumn(t, i);
            g.Children.Add(t);
        }

        AutomationProperties.SetName(args.ItemContainer, row.Spoken);
        args.ItemContainer.ContextFlyout = null;
        args.Handled = true;
    }

    private void OnRows(object? sender, NotifyCollectionChangedEventArgs e)
    {
        if (!UiLifetime.IsClosed)
        {
            Show();
        }
    }

    private void OnChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (!UiLifetime.IsClosed)
        {
            Show();
        }
    }

    private void Show()
    {
        empty.Visibility = vm.IsEmpty ? Visibility.Visible : Visibility.Collapsed;
        gap.IsOpen = vm.ShowGapNotice;
    }
}

/// <summary>A decoder's log view: one line per row, the newest at the bottom, scrolled along unless the user scrolled up.</summary>
public sealed class DecoderLogView : UserControl
{
    private readonly DecoderLogViewModel vm;
    private readonly ListView list;
    private ScrollViewer? scroller;

    public DecoderLogView(DecoderLogViewModel vm, string automationId)
    {
        this.vm = vm ?? throw new ArgumentNullException(nameof(vm));
        list = new ListView { SelectionMode = ListViewSelectionMode.None, IsItemClickEnabled = false, ItemsSource = vm.Lines };
        AutomationProperties.SetAutomationId(list, automationId);
        AutomationProperties.SetName(list, vm.View.Title);
        Content = new Grid
        {
            Children =
            {
                list,
            },
        };
        list.Loaded += (_, _) =>
        {
            scroller = Find<ScrollViewer>(list);
            if (scroller is not null)
            {
                scroller.ViewChanged += (_, _) =>
                {
                    if (!UiLifetime.IsClosed && scroller is { } s)
                    {
                        vm.OnScrolled(s.VerticalOffset >= s.ScrollableHeight - 2);
                    }
                };
            }
        };
        vm.Lines.CollectionChanged += (_, _) =>
        {
            if (!UiLifetime.IsClosed && vm.FollowTail && vm.Lines.Count > 0)
            {
                list.ScrollIntoView(vm.Lines[^1]);
            }
        };
    }

    private static T? Find<T>(DependencyObject d)
        where T : DependencyObject
    {
        int n = VisualTreeHelper.GetChildrenCount(d);
        for (int i = 0; i < n; i++)
        {
            DependencyObject c = VisualTreeHelper.GetChild(d, i);
            if (c is T t)
            {
                return t;
            }

            if (Find<T>(c) is { } found)
            {
                return found;
            }
        }

        return null;
    }
}

/// <summary>A decoder's meter (level or compass) as text until the compass control lands (Task 10, stretch).</summary>
public sealed class DecoderMeterView : UserControl
{
    public DecoderMeterView(DecoderMeterViewModel vm)
    {
        ArgumentNullException.ThrowIfNull(vm);
        var text = new TextBlock { Style = (Style)Application.Current.Resources["SubtitleTextBlockStyle"], Margin = new Thickness(12) };
        void Show() => text.Text = vm.Value is double v
            ? (vm.Style == "compass" ? $"{v:0}°" : $"{v:0.#}") + (vm.Quality is double q ? $"  ({q:0} %)" : "")
            : "—";
        vm.PropertyChanged += (_, _) =>
        {
            if (!UiLifetime.IsClosed)
            {
                Show();
            }
        };
        Show();
        Content = text;
    }
}

/// <summary>
/// A decoder's compass meter (Phase 4a Task 10, the VOR radial): a dial with N, E, S and W, a needle at the bearing,
/// and below it the radial in words ("Radial 123° (from magnetic north): the direction from the beacon to you") and
/// the signal quality. The needle is hidden while there is no bearing. Built in code; UI thread only.
/// </summary>
public sealed class CompassMeter : UserControl
{
    private const double Size = 120;
    private readonly DecoderMeterViewModel vm;
    private readonly Shell.Help.HelpPack help;
    private readonly RotateTransform turn = new() { CenterX = Size / 2, CenterY = Size / 2 };
    private readonly Microsoft.UI.Xaml.Shapes.Line needle;
    private readonly TextBlock radial = new() { TextWrapping = TextWrapping.Wrap, HorizontalAlignment = HorizontalAlignment.Center, TextAlignment = TextAlignment.Center };
    private readonly TextBlock quality = new() { FontSize = Services.TextScale.Caption, HorizontalAlignment = HorizontalAlignment.Center };

    public CompassMeter(DecoderMeterViewModel vm, Shell.Help.HelpPack help, string automationId)
    {
        this.vm = vm ?? throw new ArgumentNullException(nameof(vm));
        this.help = help ?? throw new ArgumentNullException(nameof(help));
        var fg = (Brush)Application.Current.Resources["TextFillColorPrimaryBrush"];
        var dim = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];
        var dial = new Canvas { Width = Size, Height = Size };
        dial.Children.Add(new Microsoft.UI.Xaml.Shapes.Ellipse { Width = Size, Height = Size, Stroke = dim, StrokeThickness = 2 });
        foreach ((string label, double x, double y) in new[] { ("N", (Size / 2) - 5, 4d), ("E", Size - 14, (Size / 2) - 9), ("S", (Size / 2) - 4, Size - 22), ("W", 6d, (Size / 2) - 9) })
        {
            var t = new TextBlock { Text = label, FontSize = Services.TextScale.Caption, Foreground = dim };
            Canvas.SetLeft(t, x);
            Canvas.SetTop(t, y);
            dial.Children.Add(t);
        }

        needle = new Microsoft.UI.Xaml.Shapes.Line
        {
            X1 = Size / 2, Y1 = Size / 2, X2 = Size / 2, Y2 = 14,
            Stroke = (Brush)Application.Current.Resources["AccentFillColorDefaultBrush"], StrokeThickness = 3,
            StrokeEndLineCap = PenLineCap.Triangle, RenderTransform = turn,
        };
        dial.Children.Add(needle);
        dial.Children.Add(new Microsoft.UI.Xaml.Shapes.Ellipse { Width = 8, Height = 8, Fill = fg, Margin = new Thickness((Size / 2) - 4, (Size / 2) - 4, 0, 0) });
        var root = new StackPanel { Spacing = 6, Margin = new Thickness(12), HorizontalAlignment = HorizontalAlignment.Center, Children = { dial, radial, quality } };
        quality.Foreground = dim;
        AutomationProperties.SetAutomationId(this, automationId);
        Content = root;
        vm.PropertyChanged += (_, _) =>
        {
            if (!UiLifetime.IsClosed)
            {
                Show();
            }
        };
        Show();
    }

    protected override Microsoft.UI.Xaml.Automation.Peers.AutomationPeer OnCreateAutomationPeer() =>
        new Microsoft.UI.Xaml.Automation.Peers.FrameworkElementAutomationPeer(this);

    private void Show()
    {
        if (vm.Value is double deg)
        {
            double d = ((deg % 360) + 360) % 360;
            turn.Angle = d;
            needle.Visibility = Visibility.Visible;
            radial.Text = help.Text(Shell.Help.HelpKeys.VorRadial).Replace("{deg}", d.ToString("0", System.Globalization.CultureInfo.InvariantCulture), StringComparison.Ordinal);
        }
        else
        {
            needle.Visibility = Visibility.Collapsed;
            radial.Text = help.Text(Shell.Help.HelpKeys.VorNoBearing);
        }

        quality.Text = vm.Quality is double q
            ? help.Text(Shell.Help.HelpKeys.VorQuality).Replace("{pct}", q.ToString("0", System.Globalization.CultureInfo.InvariantCulture), StringComparison.Ordinal)
            : "";
        AutomationProperties.SetName(this, radial.Text + (quality.Text.Length > 0 ? ". " + quality.Text : ""));
    }
}