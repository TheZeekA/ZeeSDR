// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using Windows.Foundation;
using ZeeSDR.App.Services;
using ZeeSDR.Shell.Satellites;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Controls;

/// <summary>
/// The polar plot of the selected satellite pass (Phase 4c Task 8): zenith in the centre, the horizon on the rim, north up and east to
/// the right (the letters on the rim say so), rings at 30 and 60 degrees, the track as a line, its rising and setting ends labelled, and
/// a marker for where the satellite is now. XAML shapes only; theme brushes only (so high contrast follows the system); the marker
/// moves in steps, never animated. The text beside it (the sentence and the minute table) is what UI Automation exposes.
/// </summary>
public sealed class SkyTrackView : UserControl
{
    private const double Size = 240;
    private const double Pad = 22;
    private const double Radius = (Size / 2) - Pad;

    private readonly SkyTrackViewModel vm;
    private readonly Canvas plot = new() { Width = Size, Height = Size };
    private readonly TextBlock summary = new() { TextWrapping = TextWrapping.Wrap };
    private readonly TextBlock tableTitle = new() { Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"] };
    private readonly TextBlock table = new() { TextWrapping = TextWrapping.Wrap, FontSize = TextScale.Caption, IsTextSelectionEnabled = true };
    private readonly TextBlock heading = new() { Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"], TextWrapping = TextWrapping.Wrap };
    private Ellipse? marker;

    public SkyTrackView(SatellitesViewModel satellites)
    {
        ArgumentNullException.ThrowIfNull(satellites);
        vm = satellites.Sky;
        tableTitle.Text = satellites.Text(Shell.Help.HelpKeys.SatellitesSkyTableTitle);
        AutomationProperties.SetAutomationId(this, AutomationIds.SkyTrack);
        AutomationProperties.SetAutomationId(summary, AutomationIds.SkyTrackSummary);
        AutomationProperties.SetAutomationId(table, AutomationIds.SkyTrackTable);
        AutomationProperties.SetName(table, tableTitle.Text);
        AutomationProperties.SetAccessibilityView(plot, Microsoft.UI.Xaml.Automation.Peers.AccessibilityView.Raw); // the text is the accessible form
        AutomationProperties.SetHeadingLevel(heading, Microsoft.UI.Xaml.Automation.Peers.AutomationHeadingLevel.Level3);
        AutomationProperties.SetHeadingLevel(tableTitle, Microsoft.UI.Xaml.Automation.Peers.AutomationHeadingLevel.Level4);
        summary.FontSize = TextScale.Caption;

        Content = new StackPanel
        {
            Spacing = 6,
            Children = { heading, new Border { Child = plot, HorizontalAlignment = HorizontalAlignment.Left }, summary, tableTitle, table },
        };
        vm.PropertyChanged += OnChanged;
        Loaded += (_, _) => Redraw();
        Redraw();
    }

    private void OnChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (UiLifetime.IsClosed)
        {
            return;
        }

        if (e.PropertyName == nameof(SkyTrackViewModel.NowOffsetSeconds))
        {
            MoveMarker();
        }
        else
        {
            Redraw();
        }
    }

    private static Brush Res(string key) => (Brush)Application.Current.Resources[key];

    private void Redraw()
    {
        heading.Text = vm.Title;
        summary.Text = vm.Summary;
        table.Text = vm.TableText;
        bool has = vm.HasPass;
        table.Visibility = vm.TableText.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
        tableTitle.Visibility = table.Visibility;
        plot.Visibility = has ? Visibility.Visible : Visibility.Collapsed;
        AutomationProperties.SetName(summary, vm.Summary);
        AutomationProperties.SetName(this, vm.Title + ". " + vm.Summary);
        plot.Children.Clear();
        marker = null;
        if (!has)
        {
            return;
        }

        double c = Size / 2;
        Brush grid = Res("TextFillColorSecondaryBrush");
        Brush ink = Res("TextFillColorPrimaryBrush");
        AddRing(c, Radius, grid, 1.5);
        foreach (int el in SkyTrackModel.RingElevations)
        {
            AddRing(c, (90 - el) / 90.0 * Radius, grid, 0.75);
        }

        plot.Children.Add(Line(c - Radius, c, c + Radius, c, grid));
        plot.Children.Add(Line(c, c - Radius, c, c + Radius, grid));
        Letter(vm.Letter('N'), c, 2, ink);
        Letter(vm.Letter('S'), c, Size - 18, ink);
        Letter(vm.Letter('W'), 4, c - 9, ink);
        Letter(vm.Letter('E'), Size - 16, c - 9, ink);

        SkyTrackModel m = vm.Model;
        if (m.HasTrack)
        {
            var line = new Polyline { Stroke = Res("AccentFillColorDefaultBrush"), StrokeThickness = 2.5, StrokeLineJoin = PenLineJoin.Round };
            foreach (PlotPoint p in m.PlotPoints(Radius))
            {
                line.Points.Add(new Point(c + p.X, c + p.Y));
            }

            plot.Children.Add(line);
            TrackPoint first = m.Points[0];
            TrackPoint last = m.Points[^1];
            Tick(first, c, ink, vm.RisesLabel);
            Tick(last, c, ink, vm.SetsLabel);
        }

        marker = new Ellipse { Width = 12, Height = 12, Fill = ink, Stroke = Res("AccentFillColorDefaultBrush"), StrokeThickness = 2, Visibility = Visibility.Collapsed };
        plot.Children.Add(marker);
        MoveMarker();
    }

    private void MoveMarker()
    {
        if (marker is null)
        {
            return;
        }

        if (!vm.NowVisible || vm.Model.At(vm.NowOffsetSeconds) is not { } now)
        {
            marker.Visibility = Visibility.Collapsed;
            return;
        }

        PlotPoint p = SkyTrackModel.ToPlot(now.Azimuth, now.Elevation, Radius);
        Canvas.SetLeft(marker, (Size / 2) + p.X - 6);
        Canvas.SetTop(marker, (Size / 2) + p.Y - 6);
        marker.Visibility = Visibility.Visible;
    }

    private void AddRing(double c, double r, Brush brush, double thickness)
    {
        var e = new Ellipse { Width = 2 * r, Height = 2 * r, Stroke = brush, StrokeThickness = thickness };
        Canvas.SetLeft(e, c - r);
        Canvas.SetTop(e, c - r);
        plot.Children.Add(e);
    }

    private static Line Line(double x1, double y1, double x2, double y2, Brush brush) =>
        new() { X1 = x1, Y1 = y1, X2 = x2, Y2 = y2, Stroke = brush, StrokeThickness = 0.5 };

    private void Letter(string text, double x, double y, Brush brush)
    {
        var t = new TextBlock { Text = text, Foreground = brush, FontSize = TextScale.Caption };
        Canvas.SetLeft(t, x - (text.Length > 0 ? 4 : 0));
        Canvas.SetTop(t, y);
        plot.Children.Add(t);
    }

    private void Tick(TrackPoint p, double c, Brush brush, string label)
    {
        PlotPoint pp = SkyTrackModel.ToPlot(p.Azimuth, p.Elevation, Radius);
        var dot = new Ellipse { Width = 8, Height = 8, Fill = brush };
        Canvas.SetLeft(dot, c + pp.X - 4);
        Canvas.SetTop(dot, c + pp.Y - 4);
        plot.Children.Add(dot);
        var t = new TextBlock { Text = label, Foreground = brush, FontSize = TextScale.Caption };
        Canvas.SetLeft(t, Math.Clamp(c + pp.X + 6, 0, Size - 44));
        Canvas.SetTop(t, Math.Clamp(c + pp.Y - 8, 0, Size - 16));
        plot.Children.Add(t);
    }
}
