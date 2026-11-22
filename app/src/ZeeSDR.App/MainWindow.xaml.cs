// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Specialized;
using System.ComponentModel;
using System.Globalization;
using System.Runtime.InteropServices;
using Microsoft.UI;
using Microsoft.UI.Input;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using ZeeSDR.App.Accessibility;
using ZeeSDR.App.Composition;
using ZeeSDR.App.SelfTest;
using ZeeSDR.App.Services;
using ZeeSDR.App.Views;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Import;
using ZeeSDR.Shell.Presets;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App;

/// <summary>
/// The main window: the title-bar toolbar, the side panel and waterfall area, the status bar, the keyboard shortcuts,
/// window placement, the startup error page and the orderly close (the first close is cancelled, the composition shuts
/// down, then the window really closes).
/// </summary>
public sealed partial class MainWindow : Window
{
    private readonly CommandLine cl;
    private readonly WindowPlacement placement;
    private readonly nint hwnd;
    private bool closeAllowed;
    private bool closing;
    private bool updatingTier;
    private bool updatingSource;
    private bool resizing;
    private bool radioReady;
    private double resizeStartX;
    private double resizeStartWidth;
    private readonly TitleBarRegions titleBarRegions;
    private PresetPickerViewModel? presets;
    private bool presetArmed;
    private bool syncingPreset;
    private readonly ContrastWatcher contrast;
    private readonly RegionNavigator regionNavigator;

    public MainWindow(CommandLine cl)
    {
        this.cl = cl ?? throw new ArgumentNullException(nameof(cl));
        Composition = ShellComposition.Create(cl, this, DispatcherQueue);
        InitializeComponent();

        // The title stays "ZeeSDR" for the taskbar, Alt+Tab and UI Automation while the title bar is custom.
        Title = "ZeeSDR";
        AppWindow.Title = "ZeeSDR";
        // The brand icon for the taskbar and Alt+Tab (an unpackaged window does not take it from the exe).
        string icon = Path.Combine(AppContext.BaseDirectory, "Assets", "zeesdr.ico");
        if (File.Exists(icon))
        {
            AppWindow.SetIcon(icon);
        }

        ExtendsContentIntoTitleBar = true;
        SetTitleBar(TitleBar); // the whole row: every empty pixel drags the window (P12)
        AppWindow.TitleBar.PreferredHeightOption = TitleBarHeightOption.Tall;

        // The toolbar controls take clicks through the caption; the palette widens that to the whole row (P12). Built
        // before any handler below that refits the toolbar (and so uses it) is subscribed.
        titleBarRegions = new TitleBarRegions(AppWindow, TitleBar, InteractiveToolbarParts, () => Composition.Palette.IsOpen)
        {
            Log = s => Composition.Log.Warn(s),
        };

        hwnd = WinRT.Interop.WindowNative.GetWindowHandle(this);
        placement = new WindowPlacement(AppWindow, hwnd);
        placement.Restore(Composition.Store.Current.Window);
        Composition.CapturePlacement = placement.Capture;

        StatusBarView.ViewModel = Main.Status;
        regionNavigator = new RegionNavigator(() => RootGrid.XamlRoot,
        [
            (TitleBar, null),
            (SidePanel, null),
            (WaterfallArea, () => Waterfall),
            (DecoderPaneHost, null),
            (StatusBarView, null),
        ]);
        SidePanel.Panel = Composition.Panel;
        Composition.Panel.RevealRequested += _ => OpenSidePanel(); // a revealed setting needs the panel open
        SidePanel.RevealFailed += text =>
        {
            if (UiLifetime.IsClosed)
            {
                return; // after MarkClosed the view-models are going away
            }

            Composition.Log.Info("reveal failed: " + text);
            Main.Status.PostMessage(text, StatusPriority.Info, TimeSpan.FromSeconds(8));
        };
        Composition.Panel.AdvancedRevealRequested += _ => OpenSidePanel(); // the pin/Advanced offer is in the panel
        SidePanel.ShowAdvanced = () => SetTierAsync(Tier.Advanced);
        SidePanel.ImportRequested += () => _ = ShowImportAsync(null);
        var bookmarks = new BookmarksSection { ViewModel = Main.Bookmarks, Log = s => Composition.Log.Warn(s) };
        bookmarks.Removed += OnBookmarkRemoved;
        SidePanel.BookmarksContent = bookmarks;
        WireRecorder();
        WireConnections();
        WireDecoders();
        WireSignals();
        WireSatellites();
        WireReceivers();
        Palette.ViewModel = Composition.Palette;
        Palette.Log = s => Composition.Log.Warn(s);
        Composition.ShowImport = () => ShowImportAsync(null);
        Composition.ShowAbout = ShowAboutAsync;
        StatusBarView.ShowAbout = ShowAboutAsync;
        var picker = new FilePickerService(hwnd, Main.Status, s => Composition.Log.Warn(s));
        Composition.FilePicker = picker;
        WireBookmarks(bookmarks, picker);
        Waterfall.Composition = Composition; // before it loads: it creates the renderer once startup has finished
        Main.PropertyChanged += OnMainChanged;
        AttachGain();
        AttachSquelch();
        Main.Sources.CollectionChanged += OnSourcesChanged;
        Main.Notifications.Visible.CollectionChanged += OnNotificationsChanged;
        Composition.Catalog.Changed += OnCatalogChanged;
        RootGrid.ActualThemeChanged += (_, _) => OnActualTheme();
        contrast = new ContrastWatcher(DispatcherQueue, cl.HighContrastTest);
        Main.HighContrast = contrast.Colors; // before the first display push
        contrast.Changed += () => Main.HighContrast = contrast.Colors;
        ApplyAnimationSetting();
        Activated += (_, _) => ApplyAnimationSetting(); // "Animation effects" has no change event
        RootGrid.Loaded += (_, _) => UpdateCaptionInset();
        RootGrid.SizeChanged += (_, _) => FitToolbar();
        SourcePicker.SizeChanged += OnToolbarItemSizeChanged; // the selected source's name sets its width
        ModePicker.SizeChanged += OnToolbarItemSizeChanged;
        PresetPicker.SizeChanged += OnToolbarItemSizeChanged; // a long preset name widens it
        StartButton.SizeChanged += OnToolbarItemSizeChanged; // "Starting…" is wider than "Start"
        AppWindow.Changed += (_, a) =>
        {
            if (a.DidSizeChange)
            {
                UpdateCaptionInset();
            }
        };
        AppWindow.Closing += OnClosing;

        TitleBar.LayoutUpdated += OnTitleBarLayoutUpdated;
        Palette.IsOpenChanged += OnPaletteIsOpenChanged;
        RootGrid.Loaded += OnRootGridFirstLoaded;
        Composition.OpenPresetPicker = OpenPresetPickerAsync;
        Composition.ChoosePreset = ChoosePresetAsync; // the palette's "Preset: …" goes through the same guarded path

        SidePanelThumb.PointerPressed += OnThumbPressed;
        SidePanelThumb.PointerMoved += OnThumbMoved;
        SidePanelThumb.PointerReleased += OnThumbReleased;
        SidePanelThumb.PointerCaptureLost += OnThumbCaptureLost;

        SetUpToolbarHelp();

        // First-use tips; coaching's "Choose a preset" opens the picker (or the "More" menu's submenu).
        Onboarding = new OnboardingHost(this, Composition.Tips, Composition.HelpPack) { WizardOpen = () => wizard is not null };

        // The first-run wizard and the driver dialog (plan P7, P8); the UAC prompt is owned by this window.
        Composition.DriverSetup.OwnerWindow = hwnd;
        Composition.ShowDriverSetup = ShowDriverDialogAsync;
        Composition.ShowWizard = () =>
        {
            ShowWizard();
            return Task.CompletedTask;
        };

        ApplyTheme();
        ApplySidePanel();
        UpdateStartButton();
        SyncTier();
        SyncSources();
        SetRadioControlsEnabled(false); // until the engine has started
    }

    public ShellComposition Composition { get; }

    public MainViewModel Main => Composition.Main;

    /// <summary>The settings side panel (the self-test checks its rows).</summary>
    public Views.SidePanel SidePanelView => SidePanel;

    /// <summary>The toolbar's frequency box (the self-test drives it).</summary>
    public Controls.FrequencyBox ToolbarFrequencyBox => FrequencyBox;

    /// <summary>The toolbar's mode picker (the self-test drives it).</summary>
    public ComboBox ToolbarModePicker => ModePicker;

    /// <summary>The toolbar's preset picker (the self-test reads it).</summary>
    public ComboBox ToolbarPresetPicker => PresetPicker;

    /// <summary>The title bar's click-through areas (the self-test checks them).</summary>
    public TitleBarRegions TitleBarRegions => titleBarRegions;

    /// <summary>The waterfall view (the self-test reads the size it sent to the renderer).</summary>
    public Controls.WaterfallView WaterfallView => Waterfall;

    /// <summary>The window's one TeachingTip (shown by <see cref="Onboarding"/>).</summary>
    public TeachingTip TeachingTipControl => Tip;

    /// <summary>The toolbar's settings-panel button (a tip's fallback target).</summary>
    public Button SidePanelToggleButton => SidePanelToggle;

    /// <summary>Shows the first-use tips (plan P4).</summary>
    public OnboardingHost Onboarding { get; }

    /// <summary>Opens or closes the settings side panel (the self-test's <c>tip-fallback</c> step).</summary>
    internal void SetSidePanelOpen(bool open)
    {
        if (Composition.Store.Current.SidePanelOpen != open)
        {
            ToggleSidePanel();
        }
    }

    /// <summary>
    /// Starts the composition, shows the startup error page if it fails, then runs the self-test when asked. Called once
    /// after the window is activated.
    /// </summary>
    public async void Begin()
    {
        try
        {
            // The self-test starts first, so its deadline also covers a startup that never finishes.
            Task<int>? selfTest = cl.SelfTestSeconds > 0 ? new SelfTestRunner(Composition, cl).RunAsync() : null;

            StartupResult r = await Composition.StartAsync().ConfigureAwait(true);
            if (closing || Composition.IsShuttingDown)
            {
                // Closed while starting: the window is hidden or gone; nothing more to show.
            }
            else if (!r.Ok)
            {
                ShowStartupError(r);
            }
            else
            {
                AttachPresets();
                SetRadioControlsEnabled(true);
                SyncTier();
                SyncSources();
                UpdateStartButton();
                if (FirstRunWizardViewModel.ShouldShowAtStartup(Composition.Store.Current, cl.SkipOnboarding))
                {
                    ShowWizardWhenLoaded();
                }
            }

            if (selfTest is not null)
            {
                int code = await selfTest.ConfigureAwait(true);
                Program.ExitCode = code;
                await CloseAsync().ConfigureAwait(true);
            }
        }
#pragma warning disable CA1031 // The window must never crash on startup; the log has the reason.
        catch (Exception e)
#pragma warning restore CA1031
        {
            Composition.Log.Error("window startup failed: " + e);
            if (cl.SelfTestSeconds > 0)
            {
                Program.ExitCode = 1;
                await CloseAsync().ConfigureAwait(true);
            }
        }
    }

    /// <summary>Brings the window to the front (a second launch was redirected here). Never while shutting down: the window is hidden for good then.</summary>
    public void BringToFront()
    {
        if (closing || Composition.IsShuttingDown)
        {
            return;
        }

        if (AppWindow.Presenter is OverlappedPresenter { State: OverlappedPresenterState.Minimized } p)
        {
            p.Restore();
        }

        Activate();
        SetForegroundWindow(hwnd);
    }

    /// <summary>Shuts the composition down (at most once), then closes the window for real, which ends the app.</summary>
    public async Task CloseAsync()
    {
        if (closing)
        {
            return;
        }

        closing = true;
        Composition.Satellites.SetSectionVisible(false); // the countdown stops before the window goes
        if (Composition.StopActiveSweep is { } stopSweep)
        {
            try
            {
                // A Find FM stations sweep puts the radio and the scanner back while the engine still runs (I5).
                await stopSweep().WaitAsync(TimeSpan.FromSeconds(10)).ConfigureAwait(true);
            }
#pragma warning disable CA1031 // Close regardless.
            catch (Exception e)
#pragma warning restore CA1031
            {
                Composition.Log.Warn("find stations: the sweep did not stop before closing: " + e.Message);
            }
        }

        try
        {
            await Composition.ShutdownAsync().ConfigureAwait(true);
        }
#pragma warning disable CA1031 // Close regardless.
        catch (Exception e)
#pragma warning restore CA1031
        {
            Composition.Log.Error("shutdown failed: " + e);
        }

        // The tips and the wizard stop before the window goes (the composition's shutdown has disposed the scheduler,
        // the coach and the driver page).
        try
        {
            Onboarding.Dispose();
            wizard?.ViewModel.Dispose();
            DetachTitleBarHandlers();
        }
#pragma warning disable CA1031 // Close regardless.
        catch (Exception e)
#pragma warning restore CA1031
        {
            Composition.Log.Warn("closing the tips failed: " + e.Message);
        }

        contrast.Stop();
        closeAllowed = true;
        UiLifetime.MarkClosed(); // queued UI work that runs after this leaves the window alone
        Close();
    }

    private XamlRoot? watchedRoot;

    /// <summary>
    /// After every layout pass (Update returns early when the rects are unchanged). Working them out only when marked
    /// dirty was tried and made a later settings-panel change fail inside WinUI on the self-test, so it stays per pass.
    /// </summary>
    private void OnTitleBarLayoutUpdated(object? sender, object e) => titleBarRegions.Update();

    private void OnPaletteIsOpenChanged(bool open)
    {
        titleBarRegions.Update();
        if (Composition.Palette.IsOpen)
        {
            Onboarding?.Close(); // one thing in front at a time: an open tip (already seen) goes
        }
    }

    /// <summary>The first Loaded only (Loaded fires again whenever the content is re-parented): watch the DPI.</summary>
    private void OnRootGridFirstLoaded(object sender, RoutedEventArgs e)
    {
        RootGrid.Loaded -= OnRootGridFirstLoaded;
        if (RootGrid.XamlRoot is { } xr && watchedRoot is null)
        {
            watchedRoot = xr;
            xr.Changed += OnXamlRootChanged;
        }

        titleBarRegions.Update();
    }

    /// <summary>A DPI change (or the window's visibility): the rects in physical pixels move.</summary>
    private void OnXamlRootChanged(XamlRoot sender, XamlRootChangedEventArgs args)
    {
        titleBarRegions.Update();
    }

    /// <summary>The title-bar handlers go before the window does (they would otherwise run against a closed window).</summary>
    private void DetachTitleBarHandlers()
    {
        TitleBar.LayoutUpdated -= OnTitleBarLayoutUpdated;
        Palette.IsOpenChanged -= OnPaletteIsOpenChanged;
        RootGrid.Loaded -= OnRootGridFirstLoaded;
        DialogGate.Closed -= ShowWizardAfterDialog; // a static event: never keep the closed window alive
        if (watchedRoot is { } xr)
        {
            xr.Changed -= OnXamlRootChanged;
            watchedRoot = null;
        }
    }

    private static string StartLabel(RunState s) => s switch
    {
        RunState.Starting => Localization.S.Text(HelpKeys.ToolbarStarting),
        RunState.Running => Localization.S.Text(HelpKeys.ToolbarStop),
        RunState.Stopping => Localization.S.Text(HelpKeys.ToolbarStopping),
        _ => Localization.S.Text(HelpKeys.ToolbarStart),
    };

    /// <summary>The toolbar's radio controls work only once the engine has started (a Start before that would fail).</summary>
    private void SetRadioControlsEnabled(bool on)
    {
        radioReady = on;
        StartButton.IsEnabled = on;
        FrequencyBox.IsEnabled = on;
        ModePicker.IsEnabled = on;
        PresetPicker.IsEnabled = on && presets is not null;
        OverflowPresets.IsEnabled = on && presets is not null;
        TierToggle.IsEnabled = on;
        OverflowSimple.IsEnabled = on;
        OverflowAdvanced.IsEnabled = on;
        SyncSources();
    }

    private void ShowStartupError(StartupResult r)
    {
        ExtendsContentIntoTitleBar = false; // the normal title bar, with its close button, over the page
        var page = new StartupErrorPage(r, Composition.Paths.LogsDir, () => _ = CloseAsync())
        {
            RequestedTheme = RootGrid.RequestedTheme,
        };
        Content = page;
    }

    private void OnClosing(AppWindow sender, AppWindowClosingEventArgs e)
    {
        if (closeAllowed)
        {
            return;
        }

        e.Cancel = true;
        _ = CloseAsync();
    }

    private void OnMainChanged(object? sender, PropertyChangedEventArgs e)
    {
        switch (e.PropertyName)
        {
            case nameof(MainViewModel.RunState):
                UpdateStartButton();
                break;
            case nameof(MainViewModel.Tier):
                SyncTier();
                break;
            case nameof(MainViewModel.SelectedSource):
            case nameof(MainViewModel.IsSourceSwitching):
                SyncSources();
                break;
            case nameof(MainViewModel.StationLabel):
            case nameof(MainViewModel.StationLabelSource):
            case nameof(MainViewModel.StationLabelTooltip):
                UpdateStationLabel();
                break;
        }
    }

    /// <summary>
    /// The station label's glyph (a mast for RDS, a list for a bookmark), tooltip (the label's tooltip, else what the name
    /// is) and accessible description; then refits the toolbar, after x:Bind has put the new name in, so the name shows
    /// only when it fits.
    /// </summary>
    private void UpdateStationLabel()
    {
        string? name = Main.StationLabel;
        if (name is null)
        {
            StationLabel.Visibility = Visibility.Collapsed; // at once: a stale name never stays until the refit
        }

        bool fromList = Main.StationLabelSource == Shell.Bookmarks.StationSource.Bookmark;
        StationGlyph.Text = fromList ? "" : "";
        string tip = Main.StationLabelTooltip ?? Composition.HelpPack.Toolbar(ToolbarHelpIds.Station).Short;
        ToolTipService.SetToolTip(StationLabel, name is null ? null : tip);
        string spoken = name is null ? "" : Composition.HelpPack.Text(fromList ? HelpKeys.StationLabelFromLists : HelpKeys.StationLabelFromStation)
            .Replace("{name}", name, StringComparison.Ordinal);
        if (name is not null && Main.StationLabelTooltip is { } t)
        {
            spoken = Composition.HelpPack.Text(HelpKeys.StationLabelWithTip).Replace("{label}", spoken, StringComparison.Ordinal)
                .Replace("{tip}", t, StringComparison.Ordinal);
        }

        AutomationProperties.SetHelpText(StationLabel, spoken);
        DispatcherQueue.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low, FitToolbar);
    }

    private void UpdateStartButton()
    {
        RunState s = Main.RunState;
        bool busy = s is RunState.Starting or RunState.Stopping;
        StartGlyph.Glyph = s == RunState.Running ? "" : "";
        StartGlyph.Visibility = busy ? Visibility.Collapsed : Visibility.Visible;
        StartRing.IsActive = busy;
        StartRing.Visibility = busy ? Visibility.Visible : Visibility.Collapsed;
        string label = StartLabel(s);
        StartText.Text = label;
        AutomationProperties.SetName(StartButton, label);
    }

    private void SyncTier()
    {
        updatingTier = true;
        try
        {
            TierToggle.SelectedIndex = Main.Tier == Tier.Advanced ? 1 : 0;
            OverflowSimple.IsChecked = Main.Tier != Tier.Advanced;
            OverflowAdvanced.IsChecked = Main.Tier == Tier.Advanced;
        }
        finally
        {
            updatingTier = false;
        }
    }

    /// <summary>The "More" menu's tier choice (a narrow window has no room for the toggle).</summary>
    private void OnOverflowTier(object sender, RoutedEventArgs e)
    {
        Tier wanted = ReferenceEquals(sender, OverflowAdvanced) ? Tier.Advanced : Tier.Simple;
        if (wanted != Main.Tier)
        {
            _ = SetTierAsync(wanted);
        }
        else
        {
            SyncTier();
        }
    }

    private void OnOverflowOpening(object? sender, object e)
    {
        SyncTier();
        SyncOverflowPresets();
    }

    private void OnTierSelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (updatingTier || TierToggle.SelectedIndex < 0)
        {
            return;
        }

        Tier wanted = TierToggle.SelectedIndex == 1 ? Tier.Advanced : Tier.Simple;
        if (wanted != Main.Tier)
        {
            _ = SetTierAsync(wanted);
        }
    }

    /// <summary>MainViewModel is the tier's only writer. Afterwards the toggle shows its tier: a refused change raises no
    /// <c>Tier</c> change, so without this the toggle would keep showing the refused choice.</summary>
    private async Task SetTierAsync(Tier wanted)
    {
        try
        {
            await Main.SetTierAsync(wanted).ConfigureAwait(true);
        }
#pragma warning disable CA1031 // A failed change is reported by the view-model; this only guards the UI.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            Composition.Log.Warn("tier change failed: " + ex.Message);
        }

        SyncTier();
    }

    private void OnSourcesChanged(object? sender, NotifyCollectionChangedEventArgs e) => SyncSources();

    private void SyncSources()
    {
        updatingSource = true;
        try
        {
            SourcePicker.SelectedItem = Main.SelectedSource is { } s && Main.Sources.Contains(s) ? s : null;
            SourcePicker.IsEnabled = radioReady && !Main.IsSourceSwitching;
        }
        finally
        {
            updatingSource = false;
        }
    }

    private void OnSourceSelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (updatingSource || SourcePicker.SelectedItem is not string name || name == Main.SelectedSource)
        {
            return;
        }

        _ = SelectSourceAsync(name);
    }

    /// <summary>
    /// The user picked a mode. The list is bound one way: while it is created, or when its options are replaced (a new
    /// mode setting), it moves its own selection, to nothing or to an option of the old list. Only a loaded list's
    /// choice of one of the current setting's own options that differs from the shown one is sent.
    /// </summary>
    private void OnModeSelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (!ModePicker.IsLoaded || Main.Mode is not { } mode || ModePicker.SelectedItem is not OptionViewModel o
            || ReferenceEquals(o, mode.SelectedOption) || !mode.Options.Contains(o))
        {
            return;
        }

        mode.SelectedOption = o;
    }

    private async Task SelectSourceAsync(string name)
    {
        try
        {
            await Main.SelectSourceAsync(name).ConfigureAwait(true);
        }
#pragma warning disable CA1031 // A failed switch is reported by the view-model; this only guards the UI.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            Composition.Log.Warn("source switch failed: " + ex.Message);
        }

        SyncSources();
    }

    /// <summary>The toolbar box committed a frequency: tune to it; a refusal puts the tuned frequency back with the reason below the box.</summary>
    private async void OnFrequencyCommitted(Controls.FrequencyBox sender, double hz)
    {
        string? problem;
        sender.RequestStarted(); // the box holds its display until the tune has answered
        try
        {
            problem = await Main.SubmitFrequencyAsync(hz.ToString("0.######", CultureInfo.InvariantCulture) + " Hz").ConfigureAwait(true);
        }
#pragma warning disable CA1031 // A failed tune is shown under the box.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            Composition.Log.Warn("tune failed: " + ex.Message);
            problem = "ZeeSDR couldn't tune there. Please try again.";
        }
        finally
        {
            sender.RequestEnded();
        }

        if (problem is not null)
        {
            sender.Revert();
            sender.ShowMessage(problem);
        }
    }

    private void OnNotificationsChanged(object? sender, NotifyCollectionChangedEventArgs e)
    {
        var bars = new List<InfoBar>();
        foreach (ShellNotification n in Main.Notifications.Visible)
        {
            var bar = new InfoBar
            {
                Title = n.Title,
                Message = n.Message,
                IsOpen = true,
                Severity = n.Severity switch
                {
                    NotificationSeverity.Success => InfoBarSeverity.Success,
                    NotificationSeverity.Warning => InfoBarSeverity.Warning,
                    NotificationSeverity.Error => InfoBarSeverity.Error,
                    _ => InfoBarSeverity.Informational,
                },
            };
            AutomationProperties.SetName(bar, n.Title);
            if (n.Actions.Count > 0)
            {
                var actions = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, Margin = new Thickness(0, 0, 0, 8) };
                foreach (NotificationAction a in n.Actions)
                {
                    var button = new Button { Content = a.Label };
                    NotificationAction action = a;
                    button.Click += async (_, _) =>
                    {
                        try
                        {
                            await action.Execute().ConfigureAwait(true);
                        }
#pragma warning disable CA1031 // A notification action must not take the window down.
                        catch (Exception ex)
#pragma warning restore CA1031
                        {
                            Composition.Log.Warn($"notification action '{action.Label}' failed: {ex.Message}");
                        }
                    };
                    actions.Children.Add(button);
                }

                bar.Content = actions;
            }

            string id = n.Id;
            bar.Closed += (_, _) => Main.Notifications.Dismiss(id);
            bars.Add(bar);
        }

        NotificationArea.ItemsSource = bars;
    }

    private void OnCatalogChanged(SettingsCatalogChange change)
    {
        if (change.Owner == AppDisplaySchema.Owner && (change.Kind == SettingsChangeKind.OwnerReplaced || change.Keys.Contains("theme")))
        {
            ApplyTheme();
        }
    }

    /// <summary>Follows <c>app.display/theme</c> (System, Dark, Light) on the window's content (P22).</summary>
    private void ApplyTheme()
    {
        ElementTheme theme = Composition.Store.Current.Display.Theme switch
        {
            "dark" => ElementTheme.Dark,
            "light" => ElementTheme.Light,
            _ => ElementTheme.Default,
        };
        if (Content is FrameworkElement root && root.RequestedTheme != theme)
        {
            root.RequestedTheme = theme;
        }

        OnActualTheme();
    }

    /// <summary>Windows "Animation effects" off makes the view changes the shell asks for jump instead of glide (5a P8).</summary>
    private void ApplyAnimationSetting()
    {
        try
        {
            Main.SetAnimationsEnabled(new Windows.UI.ViewManagement.UISettings().AnimationsEnabled);
        }
        catch (Exception e) when (e is COMException or InvalidOperationException)
        {
            // keep the last setting
        }
    }

    /// <summary>The renderer's theme and the caption buttons follow the theme actually shown.</summary>
    private void OnActualTheme()
    {
        bool light = (Content as FrameworkElement)?.ActualTheme == ElementTheme.Light;
        Main.IsLightTheme = light;
        AppWindowTitleBar bar = AppWindow.TitleBar;
        bar.ButtonBackgroundColor = Colors.Transparent;
        bar.ButtonInactiveBackgroundColor = Colors.Transparent;
        bar.ButtonForegroundColor = light ? Colors.Black : Colors.White;
        bar.ButtonInactiveForegroundColor = light ? Colors.DimGray : Colors.Gray;
    }

    private void UpdateCaptionInset()
    {
        double scale = RootGrid.XamlRoot?.RasterizationScale ?? placement.Scale;
        double inset = AppWindow.TitleBar.RightInset / (scale > 0 ? scale : 1);
        if (inset <= 0 && CaptionColumn.Width.Value > 0)
        {
            // During a resize the caption buttons can report no inset for a moment, and no size change follows when
            // they come back: keep the last inset and read it again once the resize has settled.
            Microsoft.UI.Dispatching.DispatcherQueue.GetForCurrentThread()?.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low, () =>
            {
                if (!UiLifetime.IsClosed && !closing && AppWindow.TitleBar.RightInset > 0)
                {
                    UpdateCaptionInset();
                }
            });
            FitToolbar();
            return;
        }

        CaptionColumn.Width = new GridLength(Math.Max(0, inset));
        FitToolbar();
    }

    /// <summary>The most compact toolbar step (see <see cref="ApplyToolbarStep"/>).</summary>
    private const int MostCompactToolbar = 8;

    /// <summary>The drag area the title bar always keeps (its column's MinWidth).</summary>
    private const double MinDragWidth = 32;

    private bool fittingToolbar;

    /// <summary>How compact the toolbar is now: 0 shows everything, <see cref="MostCompactToolbar"/> is the narrowest.</summary>
    public int ToolbarStep { get; private set; }

    private void OnToolbarItemSizeChanged(object sender, SizeChangedEventArgs e)
    {
        if (Math.Abs(e.NewSize.Width - e.PreviousSize.Width) > 0.5)
        {
            FitToolbar();
        }
    }

    /// <summary>
    /// Picks the least compact toolbar step whose controls fit left of the drag area and the caption buttons
    /// (<c>AppWindow.TitleBar.RightInset</c>, kept in <c>CaptionColumn</c>). Auto columns never shrink, so without this a
    /// window narrower than the full toolbar (about 1200 DIP) slid the right-hand controls under the caption buttons.
    /// </summary>
    private void FitToolbar()
    {
        if (fittingToolbar || UiLifetime.IsClosed || RootGrid.ActualWidth <= 0)
        {
            return;
        }

        fittingToolbar = true;
        try
        {
            // The window's width, not the title bar's: a toolbar wider than the window makes the title-bar grid wider too.
            double room = RootGrid.ActualWidth - TitleBar.Padding.Left - CaptionColumn.Width.Value - MinDragWidth;

            // The station name takes no part in choosing the step: it only uses the room left over (below).
            StationLabel.Visibility = Visibility.Collapsed;
            int step = 0;
            for (; step < MostCompactToolbar; step++)
            {
                ApplyToolbarStep(step);
                if (ToolbarDesiredWidth() <= room)
                {
                    break;
                }
            }

            ApplyToolbarStep(step);
            ToolbarStep = step;

            if (!string.IsNullOrEmpty(Main.StationLabel))
            {
                double spare = room - ToolbarDesiredWidth();
                StationLabel.Visibility = Visibility.Visible;
                StationLabel.Measure(new Windows.Foundation.Size(double.PositiveInfinity, TitleBar.ActualHeight > 0 ? TitleBar.ActualHeight : 48));
                StationLabel.Visibility = StationLabel.DesiredSize.Width <= spare ? Visibility.Visible : Visibility.Collapsed;
            }
        }
        finally
        {
            fittingToolbar = false;
        }

        titleBarRegions.Update();
    }

    /// <summary>
    /// 0 everything; 1 without the "ZeeSDR" name; 2 the Simple|Advanced toggle moves into the "More" menu; 3 the search
    /// button moves there too and the source and mode pickers narrow; 4 Start shows only its icon (its name and tooltip
    /// still say Start or Stop) and the frequency box narrows to what its longest text needs; 5
    /// Record moves into the "More" menu (Ctrl+R still works); 6 the preset picker moves there too, as a submenu and the gain slider narrows and loses its dB text; 7 the squelch control moves there too (On/Off, Lower, Higher); 8 the gain control moves there too (Auto, Lower, Higher), the last thing to go. The "Gain" and "Squelch" labels hide at step 5 (the sliders narrow at 6). The preset picker narrows from step 3. An 800 DIP window may need 8.
    /// </summary>
    private void ApplyToolbarStep(int step)
    {
        Brand.Visibility = step >= 1 ? Visibility.Collapsed : Visibility.Visible;
        TierToggle.Visibility = step >= 2 ? Visibility.Collapsed : Visibility.Visible;
        PaletteButton.Visibility = step >= 3 ? Visibility.Collapsed : Visibility.Visible;
        StartText.Visibility = step >= 4 ? Visibility.Collapsed : Visibility.Visible;
        StartButton.MinWidth = step >= 4 ? 48 : 104;
        ToolbarOverflow.Visibility = step >= 2 ? Visibility.Visible : Visibility.Collapsed;
        OverflowSearch.Visibility = step >= 3 ? Visibility.Visible : Visibility.Collapsed;
        OverflowSeparator.Visibility = OverflowSearch.Visibility;
        FrequencyBox.Width = step >= 4 ? 220 : 240;
        SourcePicker.MinWidth = step >= 3 ? 96 : 120;
        ModePicker.MinWidth = step >= 3 ? 80 : 96;
        // A fixed width: the width a label needs must not change the step (a long pick pushed the picker into "More").
        PresetPicker.Width = step >= 3 ? 152 : 208;
        PresetPicker.Visibility = step >= 6 ? Visibility.Collapsed : Visibility.Visible;
        OverflowPresets.Visibility = step >= 6 ? Visibility.Visible : Visibility.Collapsed;
        OverflowPresetsSeparator.Visibility = OverflowPresets.Visibility;
        bool recorder = Main.Recorder.IsAvailable;
        RecordButton.Visibility = recorder && step < 5 ? Visibility.Visible : Visibility.Collapsed;
        OverflowRecord.Visibility = recorder && step >= 5 ? Visibility.Visible : Visibility.Collapsed;
        ApplyGainStep(step);
        ApplySquelchStep(step);
    }

    /// <summary>The toolbar controls, left to right (the self-test checks their bounds).</summary>
    private IEnumerable<(FrameworkElement Element, string Name)> ToolbarParts() =>
    [
        (SidePanelToggle, "the settings-panel button"), (Brand, "the ZeeSDR name"), (StartButton, "the Start button"),
        (SourcePicker, "the source picker"), (FrequencyBox, "the frequency box"), (StationLabel, "the station name"),
        (ModePicker, "the mode picker"), (GainPanel, "the gain control"), (SquelchPanel, "the squelch control"), (RecordButton, "the Record button"), (PresetPicker, "the preset picker"), (TierToggle, "the Simple|Advanced toggle"), (PaletteButton, "the search button"),
        (ToolbarOverflow, "the More button"),
    ];

    private double ToolbarDesiredWidth()
    {
        double sum = 0;
        var unbounded = new Windows.Foundation.Size(double.PositiveInfinity, TitleBar.ActualHeight > 0 ? TitleBar.ActualHeight : 48);
        foreach ((FrameworkElement e, _) in ToolbarParts())
        {
            if (e.Visibility == Visibility.Visible)
            {
                e.Measure(unbounded);
                sum += e.DesiredSize.Width;
            }
        }

        return sum;
    }

    /// <summary>The window's content root, for the layout audit.</summary>
    internal FrameworkElement AuditRoot => RootGrid;

    /// <summary>
    /// For the self-test: null when every shown toolbar control ends left of the drag area and the caption buttons
    /// (<c>RightInset</c>), the radio controls are all shown, and the tier and search are reachable (on the toolbar or in
    /// the "More" menu); otherwise what is wrong.
    /// </summary>
    public string? ToolbarProblem()
    {
        double scale = RootGrid.XamlRoot?.RasterizationScale ?? placement.Scale;
        double inset = AppWindow.TitleBar.RightInset / (scale > 0 ? scale : 1);
        double limit = RootGrid.ActualWidth - inset - MinDragWidth;
        foreach ((FrameworkElement e, string name) in ToolbarParts())
        {
            if (e.Visibility != Visibility.Visible || e.ActualWidth <= 0)
            {
                continue;
            }

            Windows.Foundation.Rect b = e.TransformToVisual(RootGrid).TransformBounds(new Windows.Foundation.Rect(0, 0, e.ActualWidth, e.ActualHeight));
            if (b.Right > limit + 0.5)
            {
                return $"{name} ends at {b.Right:0.#} DIP, past {limit:0.#} (window {RootGrid.ActualWidth:0.#}, caption buttons {inset:0.#}, step {ToolbarStep})";
            }
        }

        foreach ((FrameworkElement e, string name) in new (FrameworkElement, string)[]
        {
            (SidePanelToggle, "the settings-panel button"), (StartButton, "the Start button"), (SourcePicker, "the source picker"),
            (FrequencyBox, "the frequency box"), (ModePicker, "the mode picker"),
        })
        {
            if (e.Visibility != Visibility.Visible || e.ActualWidth <= 0)
            {
                return $"{name} is not shown (step {ToolbarStep})";
            }
        }

        bool more = ToolbarOverflow.Visibility == Visibility.Visible && ToolbarOverflow.ActualWidth > 0;
        if (TierToggle.Visibility != Visibility.Visible && !(more && OverflowAdvanced.Visibility == Visibility.Visible && OverflowSimple.Visibility == Visibility.Visible))
        {
            return $"the Simple|Advanced choice is neither on the toolbar nor in the More menu (step {ToolbarStep})";
        }

        if (PaletteButton.Visibility != Visibility.Visible && !(more && OverflowSearch.Visibility == Visibility.Visible))
        {
            return $"search is neither on the toolbar nor in the More menu (step {ToolbarStep})";
        }

        if (PresetPicker.Visibility != Visibility.Visible && !(more && OverflowPresets.Visibility == Visibility.Visible))
        {
            return $"the preset choice is neither on the toolbar nor in the More menu (step {ToolbarStep})";
        }

        if (Main.Gain.IsAvailable && GainPanel.Visibility != Visibility.Visible && !(more && OverflowGainAuto.Visibility == Visibility.Visible))
        {
            return $"the gain control is neither on the toolbar nor in the More menu (step {ToolbarStep})";
        }

        if (Main.Squelch.IsAvailable && SquelchPanel.Visibility != Visibility.Visible && !(more && OverflowSquelchOn.Visibility == Visibility.Visible))
        {
            return $"the squelch control is neither on the toolbar nor in the More menu (step {ToolbarStep})";
        }

        return null;
    }

    /// <summary>
    /// Toolbar help (plan P3): each control's tooltip is its help-pack <c>short</c> (plus its shortcut), and F1 while
    /// focus is in the toolbar opens that control's help. The mode picker uses the <c>Radio/mode</c> descriptor (R20).
    /// </summary>
    private void SetUpToolbarHelp()
    {
        HelpPack pack = Composition.HelpPack;
        string Short(string id) => pack.Toolbar(id).Short;
        ToolTipService.SetToolTip(StartButton, Localization.S.Fill(HelpKeys.ToolbarStartTip, ("tip", Short(ToolbarHelpIds.Start))));
        ToolTipService.SetToolTip(SourcePicker, Short(ToolbarHelpIds.Source));
        ToolTipService.SetToolTip(FrequencyBox, Localization.S.Fill(HelpKeys.ToolbarFrequencyTip, ("tip", Short(ToolbarHelpIds.Frequency))));
        ToolTipService.SetToolTip(TierToggle, Short(ToolbarHelpIds.Tier));
        ToolTipService.SetToolTip(OverflowSimple, Short(ToolbarHelpIds.Tier));
        ToolTipService.SetToolTip(OverflowAdvanced, Short(ToolbarHelpIds.Tier));
        ToolTipService.SetToolTip(PaletteButton, Localization.S.Fill(HelpKeys.ToolbarSearchTip, ("tip", Short(ToolbarHelpIds.Search))));
        ToolTipService.SetToolTip(OverflowSearch, Short(ToolbarHelpIds.Search));
        ToolTipService.SetToolTip(PresetPicker, Short(ToolbarHelpIds.Preset)); // R22: the picker exists from Task 14
        ToolTipService.SetToolTip(OverflowPresets, Short(ToolbarHelpIds.Preset));
        PresetPicker.PlaceholderText = pack.Text(HelpKeys.PresetPlaceholder);

        var modeTip = new ToolTip { Content = Localization.S.Text(HelpKeys.ToolbarMode) };
        modeTip.Opened += (_, _) =>
        {
            if (!UiLifetime.IsClosed && Main.Mode is { } mode)
            {
                modeTip.Content = new TextBlock { Text = TooltipText.Build(mode.Descriptor, mode.EngineValue, pack), TextWrapping = TextWrapping.Wrap, MaxWidth = 320 };
            }
        };
        ToolTipService.SetToolTip(ModePicker, modeTip);

        TitleBar.AddHandler(UIElement.KeyDownEvent, new KeyEventHandler(OnToolbarKeyDown), handledEventsToo: true);
        Composition.HelpPresenter.FocusModePicker = () =>
        {
            if (!UiLifetime.IsClosed)
            {
                ModePicker.Focus(FocusState.Programmatic);
            }
        };
    }

    /// <summary>The toolbar controls with help, and their help id (null: the mode picker, which uses its descriptor).</summary>
    private IEnumerable<(FrameworkElement Element, string? HelpId)> ToolbarHelpTargets() =>
    [
        (StartButton, ToolbarHelpIds.Start), (SourcePicker, ToolbarHelpIds.Source), (FrequencyBox, ToolbarHelpIds.Frequency),
        (ModePicker, null), (PresetPicker, ToolbarHelpIds.Preset), (TierToggle, ToolbarHelpIds.Tier), (PaletteButton, ToolbarHelpIds.Search),
    ];

    /// <summary>F1 while focus is inside a toolbar control opens that control's help.</summary>
    private void OnToolbarKeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (e.Key != Windows.System.VirtualKey.F1 || UiLifetime.IsClosed || ShellServices.HelpPresenter is not { } help)
        {
            return;
        }

        for (var d = e.OriginalSource as DependencyObject; d is not null && !ReferenceEquals(d, TitleBar); d = VisualTreeHelper.GetParent(d))
        {
            foreach ((FrameworkElement element, string? id) in ToolbarHelpTargets())
            {
                if (!ReferenceEquals(d, element))
                {
                    continue;
                }

                e.Handled = true;
                if (id is not null)
                {
                    help.ShowToolbar(id, element);
                }
                else if (Main.Mode is { } mode)
                {
                    help.Show(mode, element);
                }

                return;
            }
        }
    }

    /// <summary>The toolbar controls that take clicks (the brand is not one: it drags the window, P12).</summary>
    private IEnumerable<FrameworkElement> InteractiveToolbarParts() =>
        ToolbarParts().Select(p => p.Element).Where(e => !ReferenceEquals(e, Brand));

    /// <summary>
    /// For the self-test: null when every shown interactive toolbar control lies inside a click-through rect and no rect
    /// reaches into the caption buttons' column (or, while the palette is open, one rect covers the row up to the caption
    /// buttons); otherwise what is wrong.
    /// </summary>
    public string? TitleBarProblem()
    {
        titleBarRegions.Update();
        if (RootGrid.XamlRoot is not { } root)
        {
            return "no XAML root";
        }

        double scale = root.RasterizationScale > 0 ? root.RasterizationScale : 1;
        IReadOnlyList<Windows.Graphics.RectInt32> rects = titleBarRegions.LastPassthrough;
        string Describe() => string.Join(" ", rects.Select(r => $"[{r.X},{r.Y} {r.Width}x{r.Height}]"));
        double captionLeft = (RootGrid.ActualWidth - CaptionColumn.ActualWidth) * scale; // the caption buttons' column is the row's last
        foreach (Windows.Graphics.RectInt32 r in rects)
        {
            if (r.X + r.Width > captionLeft + 1)
            {
                return $"a click-through rect ends at {r.X + r.Width} px, inside the caption buttons (from {captionLeft:0} px): {Describe()}";
            }
        }

        if (Composition.Palette.IsOpen)
        {
            double rowPx = TitleBar.ActualHeight * scale;
            return rects.Count == 1 && rects[0].X <= 1 && rects[0].Y <= 1 && rects[0].Height >= rowPx - 1 && rects[0].X + rects[0].Width >= captionLeft - 2
                ? null
                : $"with the palette open the row is not one click-through rect: {Describe()} (row {rowPx:0} px high, caption buttons from {captionLeft:0} px)";
        }

        foreach ((FrameworkElement e, string name) in ToolbarParts())
        {
            if (ReferenceEquals(e, Brand) || e.Visibility != Visibility.Visible || e.ActualWidth <= 0)
            {
                continue;
            }

            Windows.Foundation.Rect b = e.TransformToVisual(RootGrid).TransformBounds(new Windows.Foundation.Rect(0, 0, e.ActualWidth, e.ActualHeight));
            double left = b.X * scale, top = b.Y * scale, right = b.Right * scale, bottom = b.Bottom * scale;
            if (!rects.Any(r => r.X <= left + 1 && r.Y <= top + 1 && r.X + r.Width >= right - 1 && r.Y + r.Height >= bottom - 1))
            {
                return $"{name} ({left:0},{top:0}-{right:0},{bottom:0} px) is not inside a click-through rect: {Describe()}";
            }
        }

        return null;
    }

    /// <summary>
    /// Hooks up the preset picker once startup has built it: the toolbar list, the "More" menu's submenu, and the result
    /// of a pick. The list follows <see cref="PresetPickerViewModel.Current"/> one way; it sends a pick only once it has
    /// loaded and shown the current preset (armed), and never for its own programmatic selection.
    /// </summary>
    private void AttachPresets()
    {
        if (presets is not null || Composition.PresetPicker is not { } vm)
        {
            return;
        }

        presets = vm;
        vm.PropertyChanged += OnPresetsChanged;
        vm.Applied += OnPresetApplied;

        syncingPreset = true;
        try
        {
            PresetPicker.ItemsSource = vm.Items;
        }
        finally
        {
            syncingPreset = false;
        }

        SyncPreset();
        OverflowPresets.Items.Clear();
        foreach (PresetItem item in vm.Items)
        {
            var mi = new RadioMenuFlyoutItem { Text = item.Label, GroupName = "Preset", Tag = item };
            AutomationProperties.SetAutomationId(mi, AutomationIds.OverflowPreset(item.Id));
            if (item.Description.Length > 0)
            {
                ToolTipService.SetToolTip(mi, item.Description);
            }

            mi.Click += OnOverflowPreset;
            OverflowPresets.Items.Add(mi);
        }

        if (PresetPicker.IsLoaded)
        {
            ArmPresetPicker();
        }
        else
        {
            PresetPicker.Loaded += (_, _) => ArmPresetPicker();
        }
    }

    /// <summary>Arms the list a dispatcher turn after it loaded and showed the current preset, so its own settling events are not taken for a pick.</summary>
    private void ArmPresetPicker()
    {
        SyncPreset();
        DispatcherQueue.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low, () =>
        {
            if (!UiLifetime.IsClosed && presets is not null)
            {
                SyncPreset();
                presetArmed = true;
            }
        });
    }

    private void OnPresetsChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (!UiLifetime.IsClosed && e.PropertyName is nameof(PresetPickerViewModel.Current) or nameof(PresetPickerViewModel.Showing) or nameof(PresetPickerViewModel.IsApplying))
        {
            SyncPreset();
        }
    }

    /// <summary>
    /// What the list shows: the current preset, or nothing (its placeholder, "What are you listening to?") while no preset
    /// has ever been chosen and the radio is therefore simply set up by hand. Null before the presets exist.
    /// </summary>
    public PresetItem? PresetShown =>
        presets is not { } vm ? null : vm.Showing.IsCustom && Composition.Store.Current.LastPreset is null ? null : vm.Showing;

    /// <summary>Shows the current preset in the list (sends nothing).</summary>
    private void SyncPreset()
    {
        if (presets is null)
        {
            return;
        }

        syncingPreset = true;
        try
        {
            PresetItem? shown = PresetShown;
            if (!ReferenceEquals(PresetPicker.SelectedItem, shown))
            {
                PresetPicker.SelectedItem = shown;
            }
        }
        finally
        {
            syncingPreset = false;
        }
    }

    /// <summary>The user picked in the list: only a loaded, armed list's own change is sent.</summary>
    private void OnPresetSelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (syncingPreset || !presetArmed || !PresetPicker.IsLoaded || presets is not { } vm
            || PresetPicker.SelectedItem is not PresetItem item)
        {
            return;
        }

        if (ReferenceEquals(item, vm.Showing))
        {
            // Picking Custom while the placeholder shows changes nothing: the list goes back to the placeholder (after
            // this selection change has finished; the list doesn't take a new selection from inside its own event).
            if (!ReferenceEquals(item, PresetShown))
            {
                DispatcherQueue.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Normal, () =>
                {
                    if (!UiLifetime.IsClosed)
                    {
                        SyncPreset();
                    }
                });
            }

            return;
        }

        _ = ChoosePresetAsync(item);
    }

    /// <summary>Each item's tooltip is its description (set once the list's items exist).</summary>
    private void OnPresetDropDownOpened(object? sender, object e)
    {
        DispatcherQueue.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low, () =>
        {
            if (UiLifetime.IsClosed || presets is not { } vm)
            {
                return;
            }

            foreach (PresetItem item in vm.Items)
            {
                if (item.Description.Length > 0 && PresetPicker.ContainerFromItem(item) is ComboBoxItem c)
                {
                    ToolTipService.SetToolTip(c, item.Description);
                }
            }
        });
    }

    private void OnOverflowPreset(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement { Tag: PresetItem item })
        {
            _ = ChoosePresetAsync(item);
        }
    }

    /// <summary>The "More" menu's submenu marks the current preset.</summary>
    private void SyncOverflowPresets()
    {
        PresetItem? current = PresetShown;
        foreach (MenuFlyoutItemBase i in OverflowPresets.Items)
        {
            if (i is RadioMenuFlyoutItem r)
            {
                r.IsChecked = ReferenceEquals(r.Tag, current);
            }
        }
    }

    /// <summary>
    /// A user's pick (the list, the "More" menu or the palette); afterwards the list shows the current preset again
    /// (Custom changes nothing). A pick while another is still being applied waits and is applied next (the latest wins).
    /// </summary>
    private async Task ChoosePresetAsync(PresetItem item)
    {
        if (presets is not { } vm || UiLifetime.IsClosed || closing)
        {
            return;
        }

        try
        {
            if (vm.ChooseCommand.CanExecute(item)) // a pick while another applies is queued (owner bug, beta.5)
            {
                await vm.ChooseCommand.ExecuteAsync(item).ConfigureAwait(true);
            }
        }
#pragma warning disable CA1031 // A failed apply is reported by the result; this only guards the UI.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            Composition.Log.Warn("preset failed: " + ex.Message);
        }

        if (!UiLifetime.IsClosed)
        {
            SyncPreset();
        }
    }

    private const string PresetInfoId = "preset-info";

    /// <summary>A pick's result: a 6 s status message, or for an information-only preset a notification with its text.</summary>
    private void OnPresetApplied(PresetResult r)
    {
        if (UiLifetime.IsClosed)
        {
            return;
        }

        Composition.Log.Info($"preset: {r.Outcome}: {r.Message}");
        if (r.Outcome == PresetOutcome.InfoOnly)
        {
            string title = presets?.Items.FirstOrDefault(i => i.Description == r.Message)?.Label ?? Composition.HelpPack.Text(HelpKeys.PresetPlaceholder);
            Main.Notifications.Show(new ShellNotification(PresetInfoId, NotificationSeverity.Informational, title, r.Message, []));
            return;
        }

        StatusPriority priority = r.Outcome == PresetOutcome.Applied ? StatusPriority.Info : StatusPriority.Warning;
        Main.Status.PostMessage(r.Message, priority, TimeSpan.FromSeconds(6));
        if (r.Outcome is PresetOutcome.Applied or PresetOutcome.AppliedNotTuned)
        {
            Main.Decoders.ShowOffer(r.OfferDecoder); // a clear "Turn on the ...?" with a button, not only the card's offer
        }
    }

    /// <summary>The palette's "What are you listening to?": opens the list, or the "More" menu when the list is in it.</summary>
    private Task OpenPresetPickerAsync()
    {
        // After the palette has closed and given the focus back, which would close a list opened at once.
        DispatcherQueue.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low, () =>
        {
            if (UiLifetime.IsClosed || closing || presets is null)
            {
                return;
            }

            if (PresetPicker.Visibility == Visibility.Visible)
            {
                PresetPicker.Focus(FocusState.Programmatic);
                PresetPicker.IsDropDownOpen = true;
            }
            else if (ToolbarOverflow.Visibility == Visibility.Visible)
            {
                OverflowMenu.ShowAt(ToolbarOverflow);
            }
        });
        return Task.CompletedTask;
    }

    private void ApplySidePanel()
    {
        AppSettings s = Composition.Store.Current;
        bool open = s.SidePanelOpen;
        SidePanelColumn.Width = new GridLength(open ? s.SidePanelWidth : 0);
        ThumbColumn.Width = new GridLength(open ? 6 : 0);
        SidePanel.Visibility = open ? Visibility.Visible : Visibility.Collapsed;
        SidePanelThumb.Visibility = open ? Visibility.Visible : Visibility.Collapsed;
        UpdateSatellitesVisible();
    }

    private void ToggleSidePanel()
    {
        Composition.Store.Update(a => a.SidePanelOpen = !a.SidePanelOpen);
        ApplySidePanel();
    }

    private void OpenSidePanel()
    {
        if (!Composition.Store.Current.SidePanelOpen)
        {
            ToggleSidePanel();
        }
    }

    private void OnSidePanelToggle(object sender, RoutedEventArgs e) => ToggleSidePanel();

    private void OnThumbPressed(object sender, PointerRoutedEventArgs e)
    {
        if (SidePanelThumb.CapturePointer(e.Pointer))
        {
            resizing = true;
            resizeStartX = e.GetCurrentPoint(Body).Position.X;
            resizeStartWidth = SidePanelColumn.ActualWidth;
            e.Handled = true;
        }
    }

    private void OnThumbMoved(object sender, PointerRoutedEventArgs e)
    {
        if (!resizing)
        {
            return;
        }

        double x = e.GetCurrentPoint(Body).Position.X;
        double width = Math.Clamp(resizeStartWidth + (x - resizeStartX), AppSettings.MinSidePanelWidth, AppSettings.MaxSidePanelWidth);
        SidePanelColumn.Width = new GridLength(width);
        e.Handled = true;
    }

    private void OnThumbReleased(object sender, PointerRoutedEventArgs e)
    {
        SidePanelThumb.ReleasePointerCapture(e.Pointer);
        EndResize();
        e.Handled = true;
    }

    private void OnThumbCaptureLost(object sender, PointerRoutedEventArgs e) => EndResize();

    /// <summary>The width is saved when the drag ends.</summary>
    private void EndResize()
    {
        if (!resizing)
        {
            return;
        }

        resizing = false;
        double width = SidePanelColumn.Width.Value;
        Composition.Store.Update(a => a.SidePanelWidth = width);
    }

    /// <summary>
    /// Opens the SDR++ import dialog: afresh, or showing <paramref name="report"/> (the notification's "Show details").
    /// Only once the engine has started (the import needs it) and when no other dialog is open.
    /// </summary>
    public async Task ShowImportAsync(ImportReport? report)
    {
        if (!Composition.IsReady)
        {
            Main.Status.PostMessage("The SDR++ import can be used once ZeeSDR has finished starting.", StatusPriority.Info, TimeSpan.FromSeconds(8));
            return;
        }

        // Checked before the dialog is built: building it resets the shared view-model and subscribes to it.
        if (!CanShowDialog)
        {
            return;
        }

        var dialog = new ImportDialog(Composition.Import, report, () => Composition.Waterfall.IsAttached);
        dialog.Imported += OnImported;
        try
        {
            await ShowDialogAsync(dialog).ConfigureAwait(true);
        }
        finally
        {
            dialog.Imported -= OnImported;
            dialog.Detach();
        }
    }

    /// <summary>Opens the About dialog.</summary>
    public async Task ShowAboutAsync()
    {
        if (CanShowDialog)
        {
            await ShowDialogAsync(new AboutDialog(Composition)).ConfigureAwait(true);
        }
    }

    /// <summary>The About dialog, for the self-test's <c>dialog-gate</c> step: shown through the gate and returned so the step can close it.</summary>
    internal AboutDialog? ShowAboutForTest()
    {
        if (!CanShowDialog)
        {
            return null;
        }

        var about = new AboutDialog(Composition);
        _ = ShowDialogAsync(about);
        return about;
    }

    /// <summary>True when a dialog may open now: none is open (<see cref="DialogGate"/>), the window isn't closing, and it has a XAML root.</summary>
    private bool CanShowDialog => !DialogGate.IsOpen && !closing && !UiLifetime.IsClosed && RootGrid.XamlRoot is not null;

    /// <summary>The import-result notification: Success, or Warning when something was skipped; "Show details" reopens the report.</summary>
    private void OnImported(ImportReport r)
    {
        string title = ImportDialog.ResultTitle(r);
        Composition.Log.Info($"import: {title}; skipped {r.Skipped}");
        string message = r.Skipped > 0
            ? Localization.S.Fill(HelpKeys.ImportSkippedNotice, ("skipped", ImportDialog.Plural(r.Skipped, "item")))
            : Localization.S.Text(HelpKeys.ImportAllReady);
        Main.Notifications.Show(new ShellNotification(ImportResultId, r.Skipped > 0 ? NotificationSeverity.Warning : NotificationSeverity.Success,
            title, message, [new NotificationAction(Localization.S.Text(HelpKeys.ImportShowDetails), () => ShowImportAsync(r))]));
    }

    private const string ImportResultId = "import-result";

    /// <summary>A removed bookmark can be put back: "Removed &lt;name&gt;" with Undo (there is no confirmation to click through).</summary>
    private void OnBookmarkRemoved(ZeeSDR.Shell.Waterfall.Bookmark b)
    {
        Main.Notifications.Show(new ShellNotification(BookmarkRemovedId, NotificationSeverity.Informational, "Removed " + b.Name,
            "The bookmark is gone. Choose Undo to put it back.", [new NotificationAction("Undo", () =>
            {
                Composition.Bookmarks.Add(b);
                Main.Notifications.Dismiss(BookmarkRemovedId);
                return Task.CompletedTask;
            })]));
    }

    private const string BookmarkRemovedId = "bookmark-removed";

    /// <summary>
    /// Shows one dialog at a time through <see cref="DialogGate"/> (WinUI allows only one per window), in the window's
    /// theme. Returns its result, or null when it did not show.
    /// </summary>
    public async Task<ContentDialogResult?> ShowDialogAsync(ContentDialog dialog)
    {
        ArgumentNullException.ThrowIfNull(dialog);
        if (!CanShowDialog)
        {
            return null;
        }

        XamlRoot root = RootGrid.XamlRoot;
        var focusedBefore = FocusManager.GetFocusedElement(root) as Control;
        try
        {
            Composition.Palette.Close();
            Composition.HelpPresenter.Close();
            Onboarding.Close(); // one thing in front at a time: an open tip (already seen) goes
            dialog.XamlRoot = root;
            dialog.RequestedTheme = RootGrid.ActualTheme;
            ContentDialogResult? result = await DialogGate.ShowAsync(dialog).ConfigureAwait(true);
            RestoreFocusAfterDialog(root, focusedBefore);
            return result;
        }
#pragma warning disable CA1031 // A dialog that can't open must not take the window down.
        catch (Exception ex)
#pragma warning restore CA1031
        {
            Composition.Log.Warn("dialog failed: " + ex.Message);
            return null;
        }
    }

    /// <summary>
    /// After a dialog has closed the focus can be left on one of its own buttons, which are no longer in the window, so
    /// the keyboard goes nowhere.
    /// Put it back on what had it before the dialog (when that is still in the window), else on the Start button.
    /// </summary>
    private void RestoreFocusAfterDialog(XamlRoot root, Control? before)
    {
        if (UiLifetime.IsClosed || closing || DialogGate.IsOpen)
        {
            return;
        }

        if (FocusManager.GetFocusedElement(root) is DependencyObject now && IsInWindow(now))
        {
            return; // the dialog gave it back itself
        }

        if (before is { IsLoaded: true } && IsInWindow(before) && before.Focus(FocusState.Programmatic))
        {
            return;
        }

        if (wizard is null && !(StartButton.IsEnabled && StartButton.Focus(FocusState.Programmatic)))
        {
            SidePanelToggle.Focus(FocusState.Programmatic);
        }
    }

    /// <summary>True when <paramref name="d"/> lies in the window's content (not in a closed dialog's detached tree).</summary>
    private bool IsInWindow(DependencyObject d)
    {
        for (DependencyObject? p = d; p is not null; p = VisualTreeHelper.GetParent(p))
        {
            if (ReferenceEquals(p, RootGrid))
            {
                return true;
            }
        }

        return false;
    }

    /// <summary>The first-run wizard while it shows, else null.</summary>
    public FirstRunWizard? Wizard => wizard;

    private FirstRunWizard? wizard;

    /// <summary>Shows the wizard at startup once the window has loaded.</summary>
    private void ShowWizardWhenLoaded()
    {
        if (RootGrid.IsLoaded)
        {
            ShowWizard();
            return;
        }

        void OnLoaded(object s, RoutedEventArgs e)
        {
            RootGrid.Loaded -= OnLoaded;
            ShowWizard();
        }

        RootGrid.Loaded += OnLoaded;
    }

    /// <summary>
    /// Opens the first-run wizard over the window (at startup on a first run, or "Run the setup again"). The tips wait
    /// while it shows and come on when it closes; nothing else is changed until its Finish. Returns it, or null when it
    /// can't open now (one already shows, the window is closing, startup hasn't succeeded).
    /// </summary>
    public FirstRunWizard? ShowWizard()
    {
        if (wizard is not null || closing || UiLifetime.IsClosed)
        {
            return wizard;
        }

        if (DialogGate.IsOpen)
        {
            // Never under a modal dialog: it shows once the dialog has closed.
            if (!wizardWaitsForDialog)
            {
                wizardWaitsForDialog = true;
                Composition.Log.Info("wizard: waits for the open dialog");
                DialogGate.Closed += ShowWizardAfterDialog;
            }

            return null;
        }

        if (Composition.CreateWizard() is not { } vm)
        {
            return null;
        }

        tipsOnBeforeWizard = Composition.Tips.Enabled;
        Composition.Tips.Enabled = false;
        Onboarding.Close();
        Composition.Palette.Close();
        Composition.HelpPresenter.Close();
        var view = new FirstRunWizard(vm, Composition.HelpPack, ConfirmSkipAsync);
        wizard = view;
        vm.Closed += () => CloseWizard(view);
        WizardHost.Children.Add(view);
        WizardHost.Visibility = Visibility.Visible;
        Composition.Log.Info("wizard: shown");
        return view;
    }

    private bool wizardWaitsForDialog;
    private bool tipsOnBeforeWizard;

    /// <summary>The wizard asked for while a dialog was open: shown a dispatcher turn after the dialog closed.</summary>
    private void ShowWizardAfterDialog()
    {
        DialogGate.Closed -= ShowWizardAfterDialog;
        DispatcherQueue.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low, () =>
        {
            wizardWaitsForDialog = false;
            if (!UiLifetime.IsClosed && !closing)
            {
                ShowWizard(); // waits again if another dialog opened meanwhile
            }
        });
    }

    /// <summary>The wizard finished or was skipped: it goes, and the tips may show (Finish asks for the tune tip next).</summary>
    private void CloseWizard(FirstRunWizard view)
    {
        if (!ReferenceEquals(wizard, view))
        {
            return;
        }

        wizard = null;
        view.ViewModel.Dispose();
        // --skip-onboarding keeps the tips off after the wizard too, unless they were on when it opened (the self-test
        // turns them on to see the tune tip that Finish asks for).
        Composition.Tips.Enabled = !cl.SkipOnboarding || tipsOnBeforeWizard;
        Composition.Log.Info("wizard: closed");
        if (!UiLifetime.IsClosed)
        {
            WizardHost.Children.Remove(view);
            WizardHost.Visibility = Visibility.Collapsed;

            // The focus was inside the wizard, which has gone: put it somewhere useful (the Start button) rather than
            // leave it nowhere.
            DispatcherQueue.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low, () =>
            {
                if (!UiLifetime.IsClosed && !closing && wizard is null && !DialogGate.IsOpen)
                {
                    if (!(StartButton.IsEnabled && StartButton.Focus(FocusState.Programmatic)))
                    {
                        SidePanelToggle.Focus(FocusState.Programmatic);
                    }
                }
            });
        }
    }

    /// <summary>"Skip the setup? …" with Yes and No, through <see cref="DialogGate"/>.</summary>
    private async Task<bool> ConfirmSkipAsync()
    {
        var ask = new ContentDialog
        {
            Content = new TextBlock { Text = Composition.HelpPack.Text(HelpKeys.WizardSkipConfirm), TextWrapping = TextWrapping.Wrap },
            PrimaryButtonText = Localization.S.Text(HelpKeys.CommonYes),
            CloseButtonText = Localization.S.Text(HelpKeys.CommonNo),
            DefaultButton = ContentDialogButton.Close,
        };
        AutomationProperties.SetName(ask, Localization.S.Text(HelpKeys.WizardSkipTitle));
        return await ShowDialogAsync(ask).ConfigureAwait(true) == ContentDialogResult.Primary;
    }

    /// <summary>Opens the driver dialog (the start-failure offer, the palette), only through <see cref="DialogGate"/>.</summary>
    public async Task ShowDriverDialogAsync()
    {
        if (CanShowDialog)
        {
            await ShowDialogAsync(new DriverDialog(Composition.DriverSetup, Composition.HelpPack, s => Composition.Log.Warn(s))).ConfigureAwait(true);
        }
    }

    /// <summary>The driver dialog, for the self-test's <c>driver-dialog</c> step: shown through the gate and returned so the step can close it.</summary>
    internal DriverDialog? ShowDriverDialogForTest()
    {
        if (!CanShowDialog)
        {
            return null;
        }

        var dialog = new DriverDialog(Composition.DriverSetup, Composition.HelpPack, s => Composition.Log.Warn(s));
        _ = ShowDialogAsync(dialog);
        return dialog;
    }

    /// <summary>The palette opens only when no dialog or wizard is open (keyboard accelerators can still fire under one).</summary>
    private void OpenPalette()
    {
        if (!DialogGate.IsOpen && wizard is null)
        {
            Composition.Palette.Open();
        }
    }

    private void OnPaletteButton(object sender, RoutedEventArgs e) => OpenPalette();

    private void OnPaletteAccelerator(KeyboardAccelerator sender, KeyboardAcceleratorInvokedEventArgs args)
    {
        args.Handled = true;
        OpenPalette();
    }

    /// <summary>F6 and Shift+F6: the next or previous region of the window (the toolbar, settings, waterfall, decoder output, status bar). A dialog, the palette and the wizard keep the keyboard.</summary>
    private void OnRegionAccelerator(KeyboardAccelerator sender, KeyboardAcceleratorInvokedEventArgs args)
    {
        args.Handled = true;
        if (wizard is null && !DialogGate.IsOpen && Palette.Visibility != Visibility.Visible && !UiLifetime.IsClosed && !closing)
        {
            regionNavigator.Move(back: sender.Modifiers.HasFlag(Windows.System.VirtualKeyModifiers.Shift));
        }
    }

    private void OnFocusFrequencyAccelerator(KeyboardAccelerator sender, KeyboardAcceleratorInvokedEventArgs args)
    {
        args.Handled = true;
        if (wizard is null) // the wizard keeps the keyboard focus while it shows
        {
            FrequencyBox.FocusAndSelectAll();
        }
    }

    private void OnStartStopAccelerator(KeyboardAccelerator sender, KeyboardAcceleratorInvokedEventArgs args)
    {
        args.Handled = true;
        if (radioReady && wizard is null && !DialogGate.IsOpen && Main.StartStopCommand.CanExecute(null))
        {
            Main.StartStopCommand.Execute(null);
        }
    }

    private void OnRecordAccelerator(KeyboardAccelerator sender, KeyboardAcceleratorInvokedEventArgs args)
    {
        args.Handled = true;
        if (wizard is null && !DialogGate.IsOpen) // a dialog keeps the keyboard
        {
            ToggleRecording();
        }
    }

    private void OnSidePanelAccelerator(KeyboardAccelerator sender, KeyboardAcceleratorInvokedEventArgs args)
    {
        args.Handled = true;
        if (wizard is null)
        {
            ToggleSidePanel();
        }
    }

    private void OnSnapshotAccelerator(KeyboardAccelerator sender, KeyboardAcceleratorInvokedEventArgs args)
    {
        args.Handled = true;
        if (wizard is null)
        {
            _ = Composition.SnapshotAsync();
        }
    }

    [DllImport("user32.dll")]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool SetForegroundWindow(nint hwnd);
}

/// <summary>The side panel's 6 DIP resize grip: shows the left-right resize cursor.</summary>
public sealed partial class ResizeThumb : Grid
{
    public ResizeThumb()
    {
        ProtectedCursor = InputSystemCursor.Create(InputSystemCursorShape.SizeWestEast);
    }
}
