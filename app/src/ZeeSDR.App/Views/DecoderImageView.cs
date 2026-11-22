// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using System.Runtime.InteropServices.WindowsRuntime;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using ZeeSDR.App.Services;
using ZeeSDR.Shell.Decoders;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>
/// A decoder's pictures (Phase 4b Task 6, 4a P7): one tab for each image view that has rows (a Meteor pass shows a tab for
/// every channel that is coming in, plus the colour picture), each with Fit to window or Actual size, Turn upside
/// down (northbound passes arrive upside down) and Save picture...; "No picture yet." while nothing has arrived. Built in
/// code; UI thread only.
/// </summary>
public sealed class DecoderImagesView : UserControl
{
    private readonly string instance;
    private readonly IReadOnlyList<DecoderImageViewModel> images;
    private readonly HelpPack help;
    private readonly TabView tabs = new() { IsAddTabButtonVisible = false, CanReorderTabs = false, CanDragTabs = false, TabWidthMode = TabViewWidthMode.SizeToContent };
    private readonly TextBlock empty;
    private readonly Dictionary<DecoderImageViewModel, TabViewItem> shown = [];
    private readonly Dictionary<DecoderImageViewModel, PropertyChangedEventHandler> handlers = [];

    public DecoderImagesView(string instance, IReadOnlyList<DecoderImageViewModel> images, HelpPack help)
    {
        this.instance = instance ?? throw new ArgumentNullException(nameof(instance));
        this.images = images ?? throw new ArgumentNullException(nameof(images));
        this.help = help ?? throw new ArgumentNullException(nameof(help));
        empty = new TextBlock
        {
            Text = help.Text(HelpKeys.DecodersImageEmpty),
            Margin = new Thickness(12),
            Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
        };
        AutomationProperties.SetAutomationId(tabs, AutomationIds.DecoderImageTabs(instance));
        tabs.SelectionChanged += (_, _) => UpdateActive();
        Content = new Grid { Children = { tabs, empty } };
        foreach (DecoderImageViewModel vm in images)
        {
            PropertyChangedEventHandler h = (_, e) =>
            {
                if (!UiLifetime.IsClosed && e.PropertyName == nameof(DecoderImageViewModel.IsEmpty))
                {
                    Rebuild();
                }
            };
            vm.PropertyChanged += h;
            handlers[vm] = h;
        }

        Unloaded += (_, _) =>
        {
            foreach ((DecoderImageViewModel vm, PropertyChangedEventHandler h) in handlers)
            {
                vm.PropertyChanged -= h;
            }

            handlers.Clear();
        };
        Rebuild();
    }

    /// <summary>Adds a tab for each picture that has rows and drops the tabs of pictures that were cleared.</summary>
    private void Rebuild()
    {
        foreach (DecoderImageViewModel vm in images)
        {
            bool has = shown.TryGetValue(vm, out TabViewItem? item);
            if (!vm.IsEmpty && !has)
            {
                item = new TabViewItem { Header = vm.Title, IsClosable = false, Content = new ImagePage(instance, vm, help) };
                AutomationProperties.SetAutomationId(item, AutomationIds.DecoderImageTab(instance, vm.View.Id));
                shown[vm] = item;
                tabs.TabItems.Add(item);
                tabs.SelectedItem ??= item;
            }
            else if (vm.IsEmpty && has && item is not null)
            {
                tabs.TabItems.Remove(item);
                shown.Remove(vm);
            }
        }

        bool any = shown.Count > 0;
        tabs.Visibility = any ? Visibility.Visible : Visibility.Collapsed;
        empty.Visibility = any ? Visibility.Collapsed : Visibility.Visible;
        if (any && tabs.SelectedItem is null)
        {
            tabs.SelectedItem = tabs.TabItems[0];
        }

        UpdateActive();
    }

    /// <summary>Only the selected tab's picture is converted and drawn; the others catch up when they are selected.</summary>
    private void UpdateActive()
    {
        foreach (TabViewItem item in shown.Values)
        {
            if (item.Content is ImagePage page)
            {
                page.SetActive(ReferenceEquals(item, tabs.SelectedItem));
            }
        }
    }

    /// <summary>One picture with its buttons.</summary>
    private sealed class ImagePage : UserControl
    {
        private const int RefreshDelayMs = 200;
        private const int MaxRefreshDelayMs = 1500;
        private const int BitmapStepRows = 256;

        private readonly DecoderImageViewModel vm;
        private readonly Image image = new() { Stretch = Stretch.Uniform, HorizontalAlignment = HorizontalAlignment.Left, VerticalAlignment = VerticalAlignment.Top };
        private readonly ScrollViewer scroller = new();
        private readonly TextBlock message = new() { TextWrapping = TextWrapping.Wrap, FontSize = TextScale.Caption };
        private byte[] bgra = [];
        private int convertedRows;
        private int epoch;
        private bool refreshing;
        private bool active;
        private WriteableBitmap? bitmap;

        public ImagePage(string instance, DecoderImageViewModel vm, HelpPack help)
        {
            this.vm = vm;
            string id = vm.View.Id;
            var fit = new ToggleButton { Content = help.Text(HelpKeys.DecodersImageFit), IsChecked = vm.Fit };
            var actual = new ToggleButton { Content = help.Text(HelpKeys.DecodersImageActual), IsChecked = !vm.Fit };
            var rotate = new ToggleButton { Content = help.Text(HelpKeys.DecodersImageRotate), IsChecked = vm.Rotate180 };
            var save = new Button { Content = help.Text(HelpKeys.DecodersImageSave), Command = vm.SaveCommand };
            AutomationProperties.SetAutomationId(fit, AutomationIds.DecoderImageFit(instance, id));
            AutomationProperties.SetAutomationId(actual, AutomationIds.DecoderImageActual(instance, id));
            AutomationProperties.SetAutomationId(rotate, AutomationIds.DecoderImageRotate(instance, id));
            AutomationProperties.SetAutomationId(save, AutomationIds.DecoderImageSave(instance, id));
            AutomationProperties.SetAutomationId(image, AutomationIds.DecoderImage(instance, id));
            AutomationProperties.SetName(image, help.Text(HelpKeys.DecodersImageName).Replace("{title}", vm.Title, StringComparison.Ordinal));
            AutomationProperties.SetAutomationId(message, AutomationIds.DecoderImageMessage(instance, id));
            AutomationProperties.SetLiveSetting(message, Microsoft.UI.Xaml.Automation.Peers.AutomationLiveSetting.Polite);
            image.RenderTransformOrigin = new Windows.Foundation.Point(0.5, 0.5);
            image.RenderTransform = new RotateTransform { Angle = 0 };
            message.Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];
            scroller.Content = image;
            ApplyFit();

            fit.Click += (_, _) => { vm.Fit = true; actual.IsChecked = false; fit.IsChecked = true; ApplyFit(); };
            actual.Click += (_, _) => { vm.Fit = false; fit.IsChecked = false; actual.IsChecked = true; ApplyFit(); };
            rotate.Click += (_, _) =>
            {
                vm.Rotate180 = rotate.IsChecked == true;
                ((RotateTransform)image.RenderTransform).Angle = vm.Rotate180 ? 180 : 0;
            };

            var bar = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, Margin = new Thickness(12, 4, 12, 4), Children = { fit, actual, rotate, save } };
            var root = new Grid();
            root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
            root.Children.Add(bar);
            Grid.SetRow(message, 1);
            message.Margin = new Thickness(12, 0, 12, 2);
            root.Children.Add(message);
            Grid.SetRow(scroller, 2);
            root.Children.Add(scroller);
            Content = root;

            vm.RowsAdded += OnRows;
            vm.Cleared += OnCleared;
            vm.PropertyChanged += OnChanged;
            Unloaded += (_, _) =>
            {
                vm.RowsAdded -= OnRows;
                vm.Cleared -= OnCleared;
                vm.PropertyChanged -= OnChanged;
            };
        }

        /// <summary>The page of the selected tab draws; the others only remember how far they are. Selecting brings a page up to date.</summary>
        public void SetActive(bool value)
        {
            if (active == value)
            {
                return;
            }

            active = value;
            if (active && vm.Height > convertedRows)
            {
                _ = RefreshAsync();
            }
        }

        private void ApplyFit()
        {
            ScrollMode mode = vm.Fit ? ScrollMode.Disabled : ScrollMode.Auto;
            scroller.HorizontalScrollMode = mode;
            scroller.VerticalScrollMode = mode;
            ScrollBarVisibility bars = vm.Fit ? ScrollBarVisibility.Disabled : ScrollBarVisibility.Auto;
            scroller.HorizontalScrollBarVisibility = bars;
            scroller.VerticalScrollBarVisibility = bars;
            image.Stretch = vm.Fit ? Stretch.Uniform : Stretch.None;
            image.HorizontalAlignment = vm.Fit ? HorizontalAlignment.Stretch : HorizontalAlignment.Left;
            image.VerticalAlignment = vm.Fit ? VerticalAlignment.Stretch : VerticalAlignment.Top;
        }

        private void OnChanged(object? sender, PropertyChangedEventArgs e)
        {
            if (!UiLifetime.IsClosed && e.PropertyName == nameof(DecoderImageViewModel.Message))
            {
                message.Text = vm.Message ?? "";
                message.Visibility = string.IsNullOrEmpty(vm.Message) ? Visibility.Collapsed : Visibility.Visible;
                AutomationProperties.SetName(message, message.Text);
            }
        }

        private void OnRows(int from, int count)
        {
            if (!UiLifetime.IsClosed && active)
            {
                _ = RefreshAsync();
            }
        }

        private void OnCleared()
        {
            epoch++;
            convertedRows = 0;
            bgra = [];
            bitmap = null;
            image.Source = null;
        }

        /// <summary>
        /// Converts the rows that arrived since the last refresh to BGRA on the thread pool and writes only those rows into
        /// the bitmap, which is replaced only when the picture outgrows it (it grows in steps of <see cref="BitmapStepRows"/>
        /// rows; the unwritten rest is transparent). Rows that arrive close together are done together, the wait grows with
        /// the picture's size, and one refresh runs at a time. Only the selected tab does this.
        /// </summary>
        private async Task RefreshAsync()
        {
            if (refreshing)
            {
                return;
            }

            refreshing = true;
            try
            {
                long pixels = (long)vm.Width * Math.Max(vm.Height, 1);
                await Task.Delay((int)Math.Clamp(RefreshDelayMs + pixels / 4000, RefreshDelayMs, MaxRefreshDelayMs)).ConfigureAwait(true);
                while (!UiLifetime.IsClosed && active && vm.Height > convertedRows)
                {
                    int mine = epoch;
                    int from = convertedRows;
                    int to = vm.Height;
                    int w = vm.Width;
                    int bpp = vm.BytesPerPixel;
                    byte[] src = vm.Pixels.Span.Slice(from * w * bpp, (to - from) * w * bpp).ToArray();
                    byte[] part = await Task.Run(() => ToBgra(src, bpp)).ConfigureAwait(true);
                    if (UiLifetime.IsClosed || mine != epoch)
                    {
                        continue; // cleared meanwhile: start again from the new picture
                    }

                    int need = to * w * 4;
                    if (bgra.Length < need)
                    {
                        Array.Resize(ref bgra, Math.Max(need, bgra.Length * 2));
                    }

                    Buffer.BlockCopy(part, 0, bgra, from * w * 4, part.Length);
                    convertedRows = to;
                    if (bitmap is null || bitmap.PixelHeight < to)
                    {
                        // a new, larger bitmap: written whole this once (rows beyond the picture stay transparent)
                        int capacity = (to + BitmapStepRows - 1) / BitmapStepRows * BitmapStepRows;
                        bitmap = new WriteableBitmap(w, capacity);
                        using (Stream s = bitmap.PixelBuffer.AsStream())
                        {
                            s.Write(bgra, 0, need);
                        }

                        image.Source = bitmap;
                    }
                    else
                    {
                        using Stream s = bitmap.PixelBuffer.AsStream();
                        s.Position = (long)from * w * 4;
                        s.Write(part, 0, part.Length);
                    }

                    bitmap.Invalidate();
                }
            }
            finally
            {
                refreshing = false;
            }
        }

        /// <summary>Grey or red-green-blue bytes to opaque BGRA.</summary>
        private static byte[] ToBgra(byte[] src, int bpp)
        {
            int n = src.Length / bpp;
            var o = new byte[n * 4];
            for (int i = 0; i < n; i++)
            {
                if (bpp == 3)
                {
                    o[i * 4] = src[i * 3 + 2];
                    o[i * 4 + 1] = src[i * 3 + 1];
                    o[i * 4 + 2] = src[i * 3];
                }
                else
                {
                    o[i * 4] = o[i * 4 + 1] = o[i * 4 + 2] = src[i];
                }

                o[i * 4 + 3] = 255;
            }

            return o;
        }
    }
}
