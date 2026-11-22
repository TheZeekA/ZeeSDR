// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using ZeeSDR.App.Controls;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>
/// The settings side panel. Set <see cref="Panel"/> once. It shows the sections, lets the user reorder them
/// (<see cref="SettingsPanelViewModel.MoveSection"/>), tells the rows the tier (for the pin), and reveals a setting
/// on request (expand, scroll to it, focus its control, flash it). UI thread only.
/// </summary>
public sealed partial class SidePanel : UserControl
{
    /// <summary>A reveal polls this often, this many times (about 3 s: a cold panel on WARP lays out slowly), for its row.</summary>
    private const int RevealAttempts = 120;
    private static readonly TimeSpan RevealPoll = TimeSpan.FromMilliseconds(25);

    private SettingsPanelViewModel panel = null!;
    private ContentControl? bookmarksHost;
    private UIElement? bookmarksContent;
    private TextBlock? bookmarksPlaceholder;
    private ContentControl? recorderHost;
    private UIElement? recorderContent;
    private ContentControl? receiversHost;
    private UIElement? receiversContent;
    private ContentControl? decodersHost;
    private UIElement? decodersContent;
    private ContentControl? signalsHost;
    private ContentControl? satellitesHost;
    private UIElement? satellitesContent;
    private UIElement? signalsContent;
    private ContentControl? connectionsHost;
    private UIElement? connectionsContent;
    private int dragFrom = -1;
    private SectionViewModel? menuSection;
    private SettingViewModel? advancedOffer; // the advanced setting the InfoBar is about

    public SidePanel()
    {
        InitializeComponent();
    }

    /// <summary>A reveal could not show its setting; the text tells the user where to find it.</summary>
    public event Action<string>? RevealFailed;

    /// <summary>The "Import from SDR++…" link at the bottom of the panel was clicked.</summary>
    public event Action? ImportRequested;

    /// <summary>Switches the window to Advanced (the main view-model is the tier's only writer; set by the window).</summary>
    public Func<Task>? ShowAdvanced { get; set; }

    public SettingsPanelViewModel Panel
    {
        get => panel;
        set
        {
            if (panel is not null)
            {
                panel.RevealRequested -= OnRevealRequested;
                panel.AdvancedRevealRequested -= OnAdvancedRevealRequested;
                panel.PropertyChanged -= OnPanelChanged;
            }

            panel = value ?? throw new ArgumentNullException(nameof(value));
            panel.RevealRequested += OnRevealRequested;
            panel.AdvancedRevealRequested += OnAdvancedRevealRequested;
            panel.PropertyChanged += OnPanelChanged;
            Bindings.Update();
        }
    }

    /// <summary>What the Bookmarks section shows (Task 15's bookmark list); a placeholder until it is set.</summary>
    public UIElement? BookmarksContent
    {
        get => bookmarksContent;
        set
        {
            bookmarksContent = value;
            UpdateBookmarksHost();
        }
    }

    public static Visibility WhenText(string? text) => string.IsNullOrEmpty(text) ? Visibility.Collapsed : Visibility.Visible;

    public static Visibility WhenBookmarks(string? sectionId) => sectionId == SectionIds.Bookmarks ? Visibility.Visible : Visibility.Collapsed;

    public static Visibility WhenRecorder(string? sectionId) => sectionId == SectionIds.Recorder ? Visibility.Visible : Visibility.Collapsed;

    public static Visibility WhenConnections(string? sectionId) => sectionId == SectionIds.Connections ? Visibility.Visible : Visibility.Collapsed;

    public static Visibility WhenRadio(string? sectionId) => sectionId == SectionIds.Radio ? Visibility.Visible : Visibility.Collapsed;

    /// <summary>What the Radio section shows above its rows (the receivers bar); nothing until it is set.</summary>
    public UIElement? ReceiversContent
    {
        get => receiversContent;
        set
        {
            receiversContent = value;
            if (receiversHost is not null)
            {
                receiversHost.Content = value;
            }
        }
    }

    public static Visibility WhenSatellites(string? sectionId) => sectionId == SectionIds.Satellites ? Visibility.Visible : Visibility.Collapsed;

    /// <summary>What the Satellites section shows above its rows (location, data, list and passes); nothing until it is set.</summary>
    public UIElement? SatellitesContent
    {
        get => satellitesContent;
        set
        {
            satellitesContent = value;
            if (satellitesHost is not null)
            {
                satellitesHost.Content = value;
            }
        }
    }

    public static Visibility WhenSignals(string? sectionId) => sectionId == SectionIds.Signals ? Visibility.Visible : Visibility.Collapsed;

    /// <summary>What the Signals section shows above the signal finder's own rows (the list of found signals); nothing until it is set.</summary>
    public UIElement? SignalsContent
    {
        get => signalsContent;
        set
        {
            signalsContent = value;
            if (signalsHost is not null)
            {
                signalsHost.Content = value;
            }
        }
    }

    public static Visibility WhenDecoders(string? sectionId) => sectionId == SectionIds.Decoders ? Visibility.Visible : Visibility.Collapsed;

    /// <summary>What the Decoders section shows above its rows (the decoder cards); nothing until it is set.</summary>
    public UIElement? DecodersContent
    {
        get => decodersContent;
        set
        {
            decodersContent = value;
            if (decodersHost is not null)
            {
                decodersHost.Content = value;
            }
        }
    }

    /// <summary>What the Connections section shows above its rows (the tool cards); nothing until it is set.</summary>
    public UIElement? ConnectionsContent
    {
        get => connectionsContent;
        set
        {
            connectionsContent = value;
            if (connectionsHost is not null)
            {
                connectionsHost.Content = value;
            }
        }
    }

    /// <summary>What the Recorder section shows above its settings (Task 12's Recordings list); nothing until it is set.</summary>
    public UIElement? RecorderContent
    {
        get => recorderContent;
        set
        {
            recorderContent = value;
            if (recorderHost is not null)
            {
                recorderHost.Content = value;
            }
        }
    }

    /// <summary>The setting rows the panel has realised now (a recycled row has no setting).</summary>
    public IReadOnlyList<SettingRow> RealisedRows()
    {
        var rows = new List<SettingRow>();
        Collect(this, rows);
        return rows;
    }

    /// <summary>The realised row of <paramref name="vm"/>, or null.</summary>
    public SettingRow? RowOf(SettingViewModel vm) => RealisedRows().FirstOrDefault(r => ReferenceEquals(r.Setting, vm));

    private static void Collect(DependencyObject d, List<SettingRow> rows)
    {
        int n = VisualTreeHelper.GetChildrenCount(d);
        for (int i = 0; i < n; i++)
        {
            DependencyObject child = VisualTreeHelper.GetChild(d, i);
            if (child is SettingRow row)
            {
                if (row.Setting is not null)
                {
                    rows.Add(row);
                }
            }
            else
            {
                Collect(child, rows);
            }
        }
    }

    private bool Advanced => panel?.Tier == Tier.Advanced;

    private void OnPanelChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(SettingsPanelViewModel.Tier))
        {
            bool advanced = Advanced;
            foreach (SettingRow row in RealisedRows())
            {
                row.IsAdvanced = advanced;
            }
        }
    }

    private void OnRowPrepared(ItemsRepeater sender, ItemsRepeaterElementPreparedEventArgs args)
    {
        if (args.Element is SettingRow row)
        {
            row.IsAdvanced = Advanced;
        }
    }

    /// <summary>A row going back to the repeater's pool lets go of its setting.</summary>
#pragma warning disable CA1822 // XAML hooks it up on this instance.
    private void OnRowClearing(ItemsRepeater sender, ItemsRepeaterElementClearingEventArgs args)
    {
        if (args.Element is SettingRow row)
        {
            row.Setting = null;
        }
    }
#pragma warning restore CA1822

    private void OnBookmarksHostLoaded(object sender, RoutedEventArgs e)
    {
        if (sender is ContentControl host && host.Visibility == Visibility.Visible)
        {
            if (bookmarksHost is not null && !ReferenceEquals(bookmarksHost, host))
            {
                bookmarksHost.Content = null; // a recycled section: one element can't have two parents
            }

            bookmarksHost = host;
            UpdateBookmarksHost();
        }
    }

    /// <summary>
    /// Owner bug (0.2.0-beta.2): the Bookmarks section showed open on launch although it was saved closed and its
    /// view-model said closed. A recycled or newly realised section container takes the state from its view-model
    /// here, so the Expander never shows a state its section doesn't have.
    /// </summary>
#pragma warning disable CA1822 // XAML hooks it up on this instance.
    private void OnSectionContainerChanging(ListViewBase sender, ContainerContentChangingEventArgs args)
    {
        if (!args.InRecycleQueue && args.Item is SectionViewModel s && args.ItemContainer?.ContentTemplateRoot is Expander x)
        {
            SyncExpander(x, s);
            NameHeaderButton(x, s.Title);
        }
    }

    private void OnSectionExpanderLoaded(object sender, RoutedEventArgs e)
    {
        if (sender is Expander { DataContext: SectionViewModel s } x)
        {
            SyncExpander(x, s);
            NameHeaderButton(x, s.Title);
        }
    }
#pragma warning restore CA1822

    /// <summary>The expander's own header button is what Tab lands on: it carries the section's name too (the expander's name is not read for it).</summary>
    private static void NameHeaderButton(Expander x, string title)
    {
        if (FindByName(x, "ExpanderHeader") is Microsoft.UI.Xaml.Controls.Primitives.ToggleButton b)
        {
            AutomationProperties.SetName(b, title);
        }
    }

    private static DependencyObject? FindByName(DependencyObject root, string name)
    {
        int n = VisualTreeHelper.GetChildrenCount(root);
        for (int i = 0; i < n; i++)
        {
            DependencyObject child = VisualTreeHelper.GetChild(root, i);
            if (child is FrameworkElement { Name: var nm } && nm == name)
            {
                return child;
            }

            if (FindByName(child, name) is { } found)
            {
                return found;
            }
        }

        return null;
    }

    private static void SyncExpander(Expander x, SectionViewModel s)
    {
        if (x.IsExpanded != s.IsExpanded)
        {
            x.IsExpanded = s.IsExpanded;
        }
    }

    private void OnReceiversHostLoaded(object sender, RoutedEventArgs e)
    {
        if (sender is ContentControl host && host.Visibility == Visibility.Visible)
        {
            if (receiversHost is not null && !ReferenceEquals(receiversHost, host))
            {
                receiversHost.Content = null; // a recycled section: one element can't have two parents
            }

            receiversHost = host;
            host.Content = receiversContent;
        }
    }

    private void OnSatellitesHostLoaded(object sender, RoutedEventArgs e)
    {
        if (sender is ContentControl host && host.Visibility == Visibility.Visible)
        {
            if (satellitesHost is not null && !ReferenceEquals(satellitesHost, host))
            {
                satellitesHost.Content = null; // a recycled section: one element can't have two parents
            }

            satellitesHost = host;
            host.Content = satellitesContent;
        }
    }

    private void OnSignalsHostLoaded(object sender, RoutedEventArgs e)
    {
        if (sender is ContentControl host && host.Visibility == Visibility.Visible)
        {
            if (signalsHost is not null && !ReferenceEquals(signalsHost, host))
            {
                signalsHost.Content = null; // a recycled section: one element can't have two parents
            }

            signalsHost = host;
            host.Content = signalsContent;
        }
    }

    private void OnDecodersHostLoaded(object sender, RoutedEventArgs e)
    {
        if (sender is ContentControl host && host.Visibility == Visibility.Visible)
        {
            if (decodersHost is not null && !ReferenceEquals(decodersHost, host))
            {
                decodersHost.Content = null; // a recycled section: one element can't have two parents
            }

            decodersHost = host;
            host.Content = decodersContent;
        }
    }

    private void OnConnectionsHostLoaded(object sender, RoutedEventArgs e)
    {
        if (sender is ContentControl host && host.Visibility == Visibility.Visible)
        {
            if (connectionsHost is not null && !ReferenceEquals(connectionsHost, host))
            {
                connectionsHost.Content = null; // a recycled section: one element can't have two parents
            }

            connectionsHost = host;
            host.Content = connectionsContent;
        }
    }

    private void OnRecorderHostLoaded(object sender, RoutedEventArgs e)
    {
        if (sender is ContentControl host && host.Visibility == Visibility.Visible)
        {
            if (recorderHost is not null && !ReferenceEquals(recorderHost, host))
            {
                recorderHost.Content = null; // a recycled section: one element can't have two parents
            }

            recorderHost = host;
            host.Content = recorderContent;
        }
    }

    private void UpdateBookmarksHost()
    {
        if (bookmarksHost is null)
        {
            return;
        }

        bookmarksPlaceholder ??= new TextBlock
        {
            Margin = new Thickness(12, 4, 12, 8),
            TextWrapping = TextWrapping.Wrap,
            Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
            Text = Localization.S.Text(HelpKeys.SidePanelBookmarksPlaceholder),
        };
        bookmarksHost.Content = bookmarksContent ?? bookmarksPlaceholder;
    }

    private void OnDragItemsStarting(object sender, DragItemsStartingEventArgs e)
    {
        dragFrom = e.Items.Count == 1 && e.Items[0] is SectionViewModel s ? panel.Sections.IndexOf(s) : -1;
    }

    /// <summary>
    /// The list has already moved the section in the collection; put it back and move it through the view-model, which
    /// saves the order.
    /// </summary>
    private void OnDragItemsCompleted(ListViewBase sender, DragItemsCompletedEventArgs args)
    {
        int from = dragFrom;
        dragFrom = -1;
        if (from >= 0 && args.Items.Count == 1 && args.Items[0] is SectionViewModel s)
        {
            ApplyReorder(s, from);
        }
    }

    /// <summary>
    /// The list has moved <paramref name="s"/> from <paramref name="from"/> in the collection itself: put it back and move
    /// it through the view-model, which saves the order.
    /// </summary>
    public void ApplyReorder(SectionViewModel s, int from)
    {
        ArgumentNullException.ThrowIfNull(s);
        int to = panel.Sections.IndexOf(s);
        if (from < 0 || from >= panel.Sections.Count || to < 0 || to == from)
        {
            return;
        }

        panel.Sections.Move(to, from);
        panel.MoveSection(from, to);
    }

    /// <summary>Keyboard reordering: moves <paramref name="s"/> above (-1) or below (+1) the next shown section. False when it can't move.</summary>
    public bool MoveSectionBy(SectionViewModel s, int direction)
    {
        ArgumentNullException.ThrowIfNull(s);
        int i = panel.Sections.IndexOf(s);
        int j = TargetIndex(s, direction);
        if (i < 0 || j < 0)
        {
            return false;
        }

        panel.MoveSection(i, j);
        return true;
    }

    /// <summary>Where <paramref name="s"/> goes when moved past the next shown section in <paramref name="direction"/>; -1 when it can't.</summary>
    private int TargetIndex(SectionViewModel s, int direction)
    {
        int i = panel.Sections.IndexOf(s);
        if (i < 0 || direction == 0)
        {
            return -1;
        }

        int step = Math.Sign(direction);
        int j = i + step;
        while (j >= 0 && j < panel.Sections.Count && !panel.Sections[j].IsShown)
        {
            j += step;
        }

        return j >= 0 && j < panel.Sections.Count ? j : -1;
    }

    private void OnSectionMenuOpening(object? sender, object e)
    {
        if (sender is MenuFlyout { Target: FrameworkElement { DataContext: SectionViewModel s } } menu)
        {
            menuSection = s;
            foreach (MenuFlyoutItemBase item in menu.Items)
            {
                if (item is MenuFlyoutItem { Tag: string dir })
                {
                    item.IsEnabled = TargetIndex(s, dir == "up" ? -1 : 1) >= 0;
                }
            }
        }
    }

    private void OnMoveSectionClick(object sender, RoutedEventArgs e)
    {
        if (sender is MenuFlyoutItem { Tag: string dir } && menuSection is { } s)
        {
            MoveSectionBy(s, dir == "up" ? -1 : 1);
        }
    }

    private void OnRevealRequested(SettingViewModel vm)
    {
        if (ReferenceEquals(vm, advancedOffer))
        {
            CloseAdvancedOffer();
        }

        _ = RevealAsync(vm);
    }

    /// <summary>An advanced setting chosen while in Simple: the InfoBar offers to pin it into Simple or to show Advanced.</summary>
    private void OnAdvancedRevealRequested(SettingViewModel vm)
    {
        advancedOffer = vm;
        AdvancedBar.Title = Localization.S.Fill(HelpKeys.SettingsAdvancedIs, ("label", vm.Label));
        AdvancedBar.Message = vm.CanPin
            ? Localization.S.Text(HelpKeys.SettingsPinOrShow)
            : Localization.S.Text(HelpKeys.SettingsShowAllToSee);
        PinToSimpleButton.Visibility = vm.CanPin ? Visibility.Visible : Visibility.Collapsed;
        AdvancedBar.IsOpen = true;
        AdvancedBar.StartBringIntoView();
        (vm.CanPin ? PinToSimpleButton : ShowAdvancedButton).Focus(FocusState.Programmatic);
    }

    private void CloseAdvancedOffer()
    {
        advancedOffer = null;
        AdvancedBar.IsOpen = false;
    }

    private void OnPinToSimpleClick(object sender, RoutedEventArgs e)
    {
        if (advancedOffer is not { } vm)
        {
            return;
        }

        CloseAdvancedOffer();
        if (!vm.IsPinned && vm.TogglePinCommand.CanExecute(null))
        {
            vm.TogglePinCommand.Execute(null); // the panel saves the pin and shows the row in Simple
        }

        panel.Reveal(vm.Id);
    }

    private async void OnShowAdvancedClick(object sender, RoutedEventArgs e)
    {
        if (advancedOffer is not { } vm)
        {
            return;
        }

        CloseAdvancedOffer();
        try
        {
            if (ShowAdvanced is { } show)
            {
                await show().ConfigureAwait(true);
            }
        }
#pragma warning disable CA1031 // A refused tier change is reported by the view-model; this only guards the UI.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            RevealFailed?.Invoke("ZeeSDR couldn't switch to Advanced: " + ex.Message);
            return;
        }

        panel.Reveal(vm.Id);
    }

    private void OnImportLinkClick(object sender, RoutedEventArgs e) => ImportRequested?.Invoke();

    /// <summary>
    /// Waits (up to about 3 s) for the row to be realised and laid out after its section expanded, then reveals it.
    /// When it can't (the setting is hidden, or the panel never laid it out), <see cref="RevealFailed"/> says where it is.
    /// </summary>
    private async Task RevealAsync(SettingViewModel vm)
    {
        for (int i = 0; i < RevealAttempts; i++)
        {
            if (Services.UiLifetime.IsClosed)
            {
                return; // the window is closing: nothing to show, nothing to report
            }

            if (RowOf(vm) is { ActualHeight: > 0 } row)
            {
                row.StartBringIntoView(new BringIntoViewOptions { AnimationDesired = true, VerticalAlignmentRatio = 0.3 });
                row.FocusControl();
                row.Flash();
                return;
            }

            await Task.Delay(RevealPoll).ConfigureAwait(true);
        }

        if (!Services.UiLifetime.IsClosed)
        {
            RevealFailed?.Invoke(RevealFailedText(vm));
        }
    }

    /// <summary>The plain message when <paramref name="vm"/> could not be shown.</summary>
    private string RevealFailedText(SettingViewModel vm)
    {
        string? section = panel.Sections.FirstOrDefault(s => s.Groups.Any(g => g.Settings.Contains(vm)))?.Title;
        if (!vm.IsShown)
        {
            return Localization.S.Fill(HelpKeys.SettingsNotShownNow, ("label", vm.Label));
        }

        return section is null
            ? Localization.S.Fill(HelpKeys.SettingsCouldNotShow, ("label", vm.Label))
            : Localization.S.Fill(HelpKeys.SettingsCouldNotShowIn, ("label", vm.Label), ("section", section));
    }
}
