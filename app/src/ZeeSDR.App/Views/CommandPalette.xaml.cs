// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Specialized;
using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Automation.Peers;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media.Animation;
using Windows.System;
using ZeeSDR.App.Services;
using ZeeSDR.Shell.Palette;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>
/// The command palette overlay. Set <see cref="ViewModel"/> once; <see cref="PaletteViewModel.IsOpen"/> shows and hides
/// it (a 120 ms fade and scale-in from 0.98). Opening remembers the focused element and closing gives the focus back.
/// UI thread only.
/// </summary>
public sealed partial class CommandPalette : UserControl
{
    private static readonly Duration OpenTime = new(TimeSpan.FromMilliseconds(120));

    private PaletteViewModel? vm;
    private UIElement? returnFocus;
    private bool syncing;
    private Storyboard? openStory;

    public CommandPalette()
    {
        InitializeComponent();
        PreviewKeyDown += OnPreviewKeyDown;

        // Focus stays in the box while Up/Down move through the results: screen readers learn that the box controls the
        // list, and each move is announced (as AutoSuggestBox does).
        AutomationProperties.GetControlledPeers(PaletteBox).Add(PaletteResults);
    }

    /// <summary>Raised after the overlay was shown (true) or hidden (false); the title bar widens its click-through area while it shows.</summary>
    public event Action<bool>? IsOpenChanged;

    /// <summary>A failed command is logged here.</summary>
    public Action<string>? Log { get; set; }

    public PaletteViewModel? ViewModel
    {
        get => vm;
        set
        {
            if (vm is not null)
            {
                vm.PropertyChanged -= OnVmChanged;
                vm.Results.CollectionChanged -= OnResultsChanged;
            }

            vm = value;
            PaletteResults.ItemsSource = vm?.Results;
            if (vm is not null)
            {
                vm.PropertyChanged += OnVmChanged;
                vm.Results.CollectionChanged += OnResultsChanged;
            }

            Apply();
        }
    }

    /// <summary>The Segoe Fluent glyph for a result's kind.</summary>
    public static string GlyphOf(PaletteItemKind kind) => kind switch
    {
        PaletteItemKind.Frequency => "", // play: tune
        PaletteItemKind.Mode => "", // audio
        PaletteItemKind.Setting => "", // settings
        PaletteItemKind.Option => "", // check mark
        PaletteItemKind.Action => "", // lightning bolt
        PaletteItemKind.Bookmark => "", // star
        PaletteItemKind.Band => "", // map layers
        _ => "",
    };

    private void OnVmChanged(object? sender, PropertyChangedEventArgs e)
    {
        switch (e.PropertyName)
        {
            case nameof(PaletteViewModel.IsOpen):
                Apply();
                break;
            case nameof(PaletteViewModel.SelectedIndex):
                SyncSelection();
                break;
            case nameof(PaletteViewModel.Query):
                SyncQuery();
                break;
        }
    }

    private void OnResultsChanged(object? sender, NotifyCollectionChangedEventArgs e)
    {
        NoResults.Visibility = vm is { IsOpen: true, Results.Count: 0 } && vm.Query.Trim().Length > 0 ? Visibility.Visible : Visibility.Collapsed;
    }

    /// <summary>Shows or hides the overlay to match the view-model.</summary>
    private void Apply()
    {
        bool open = vm?.IsOpen == true;
        if (open == (Visibility == Visibility.Visible))
        {
            if (open)
            {
                SyncQuery();
                FocusBox();
            }

            return;
        }

        if (open)
        {
            returnFocus = XamlRoot is { } root ? FocusManager.GetFocusedElement(root) as UIElement : null;
            SyncQuery();
            Visibility = Visibility.Visible;
            Animate();
            FocusBox();
            SyncSelection();
            IsOpenChanged?.Invoke(true);
        }
        else
        {
            openStory?.Stop();
            Visibility = Visibility.Collapsed;
            UIElement? back = returnFocus;
            returnFocus = null;
            if (back is not null && back.XamlRoot is not null && back.Visibility == Visibility.Visible)
            {
                back.Focus(FocusState.Programmatic);
            }

            IsOpenChanged?.Invoke(false);
        }
    }

    private void Animate()
    {
        openStory?.Stop();
        var story = new Storyboard();
        var fade = new DoubleAnimation { From = 0, To = 1, Duration = OpenTime, EasingFunction = new CubicEase { EasingMode = EasingMode.EaseOut } };
        Storyboard.SetTarget(fade, Root);
        Storyboard.SetTargetProperty(fade, "Opacity");
        story.Children.Add(fade);
        foreach (string axis in new[] { "ScaleX", "ScaleY" })
        {
            var scale = new DoubleAnimation { From = 0.98, To = 1, Duration = OpenTime, EasingFunction = new CubicEase { EasingMode = EasingMode.EaseOut } };
            Storyboard.SetTarget(scale, CardScale);
            Storyboard.SetTargetProperty(scale, axis);
            story.Children.Add(scale);
        }

        openStory = story;
        story.Begin();
    }

    /// <summary>The box gets the focus once it is laid out (right after it became visible).</summary>
    private void FocusBox()
    {
        if (!PaletteBox.Focus(FocusState.Programmatic))
        {
            DispatcherQueue.TryEnqueue(() =>
            {
                if (vm?.IsOpen == true && !UiLifetime.IsClosed)
                {
                    PaletteBox.Focus(FocusState.Programmatic);
                }
            });
        }
    }

    private void SyncQuery()
    {
        if (vm is null || PaletteBox.Text == vm.Query)
        {
            return;
        }

        syncing = true;
        try
        {
            PaletteBox.Text = vm.Query;
            PaletteBox.SelectionStart = PaletteBox.Text.Length;
        }
        finally
        {
            syncing = false;
        }
    }

    private void SyncSelection()
    {
        if (vm is null)
        {
            return;
        }

        syncing = true;
        try
        {
            int i = vm.SelectedIndex;
            PaletteResults.SelectedIndex = i < PaletteResults.Items.Count ? i : -1;
            if (i >= 0 && i < vm.Results.Count)
            {
                PaletteResults.ScrollIntoView(vm.Results[i]);
            }
        }
        finally
        {
            syncing = false;
        }
    }

    private void OnQueryChanged(object sender, TextChangedEventArgs e)
    {
        if (!syncing && vm is { IsOpen: true })
        {
            vm.Query = PaletteBox.Text;
            SyncSelection();
            AnnounceResults();
        }
    }

    private void OnSelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (!syncing && vm is not null && PaletteResults.SelectedIndex >= 0)
        {
            vm.SelectedIndex = PaletteResults.SelectedIndex;
        }
    }

    private void OnItemClick(object sender, ItemClickEventArgs e)
    {
        if (vm is null || e.ClickedItem is not PaletteItem item)
        {
            return;
        }

        int i = vm.Results.IndexOf(item);
        if (i >= 0)
        {
            vm.SelectedIndex = i;
            _ = ExecuteAsync();
        }
    }

    /// <summary>The row's name for screen readers and UI Automation: its title, then its subtitle.</summary>
#pragma warning disable CA1822 // XAML hooks it up on this instance.
    private void OnContainerContentChanging(ListViewBase sender, ContainerContentChangingEventArgs args)
    {
        if (args.Item is PaletteItem item)
        {
            AutomationProperties.SetName(args.ItemContainer, SpokenName(item));
        }
    }
#pragma warning restore CA1822

    /// <summary>What a row is called for screen readers: its title, then its subtitle.</summary>
    public static string SpokenName(PaletteItem item)
    {
        ArgumentNullException.ThrowIfNull(item);
        return item.Subtitle.Length > 0 ? item.Title + ", " + item.Subtitle : item.Title;
    }

    /// <summary>Up/Down: the highlighted row is read out (the focus stays in the box).</summary>
    private void AnnounceSelection()
    {
        if (vm is { SelectedIndex: >= 0 } v && v.SelectedIndex < v.Results.Count)
        {
            Announce(SpokenName(v.Results[v.SelectedIndex]));
        }
    }

    /// <summary>After typing: how many results there are and the first one, or that nothing matches.</summary>
    private void AnnounceResults()
    {
        if (vm is not { IsOpen: true } v || v.Query.Trim().Length == 0)
        {
            return;
        }

        Announce(v.Results.Count == 0
            ? NoResults.Text
            : (v.Results.Count == 1 ? "1 result. " : v.Results.Count.ToString(System.Globalization.CultureInfo.InvariantCulture) + " results. ") + SpokenName(v.Results[0]));
    }

    private void Announce(string text) =>
        FrameworkElementAutomationPeer.CreatePeerForElement(PaletteBox)?.RaiseNotificationEvent(AutomationNotificationKind.ActionCompleted,
            AutomationNotificationProcessing.ImportantMostRecent, text, "palette-selection");

    private void OnPreviewKeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (vm is not { IsOpen: true })
        {
            return;
        }

        switch (e.Key)
        {
            case VirtualKey.Down:
                vm.MoveSelection(1);
                AnnounceSelection();
                e.Handled = true;
                break;
            case VirtualKey.Up:
                vm.MoveSelection(-1);
                AnnounceSelection();
                e.Handled = true;
                break;
            case VirtualKey.Enter:
                e.Handled = true;
                _ = ExecuteAsync();
                break;
            case VirtualKey.Escape:
                e.Handled = true;
                vm.Close();
                break;
        }
    }

    private void OnSmokePressed(object sender, PointerRoutedEventArgs e)
    {
        e.Handled = true;
        vm?.Close();
    }

    private async Task ExecuteAsync()
    {
        if (vm is null)
        {
            return;
        }

        try
        {
            await vm.ExecuteSelectedAsync().ConfigureAwait(true);
        }
#pragma warning disable CA1031 // The view-model logs a failing command; this only guards the UI.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            Log?.Invoke("palette: " + ex.Message);
        }
    }
}
