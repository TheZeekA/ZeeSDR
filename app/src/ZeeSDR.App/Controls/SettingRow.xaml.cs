// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Automation.Peers;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Windows.System;
using ZeeSDR.App.Services;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.ViewModels;
using DispatcherQueuePriority = Microsoft.UI.Dispatching.DispatcherQueuePriority;
using DispatcherQueueTimer = Microsoft.UI.Dispatching.DispatcherQueueTimer;

namespace ZeeSDR.App.Controls;

/// <summary>
/// One setting row of the side panel. It follows its <see cref="Setting"/>: label, help, error, shown state, pin and
/// control. The control template is chosen by <see cref="SettingTemplateSelector"/> and chosen again whenever the
/// setting's kind changes (for example an enum whose options shrink from many to a few turns from a list into
/// segments). After every value change it re-syncs the control with the view-model at the next dispatcher turn, so a
/// value the view-model changed back within the same change (int rounding, a refused value) is what the control shows.
/// UI thread only.
/// </summary>
public sealed partial class SettingRow : UserControl
{
    public static readonly DependencyProperty SettingProperty = DependencyProperty.Register(
        nameof(Setting), typeof(SettingViewModel), typeof(SettingRow), new PropertyMetadata(null, (d, _) => ((SettingRow)d).Attach()));

    /// <summary>How long the reveal flash lasts.</summary>
    public static readonly TimeSpan FlashTime = TimeSpan.FromMilliseconds(600);

    /// <summary>On a row's control: the row's <see cref="armToken"/> once the control may report the user's edits.</summary>
    private static readonly DependencyProperty ArmedForProperty = DependencyProperty.RegisterAttached(
        "ArmedFor", typeof(object), typeof(SettingRow), new PropertyMetadata(null));

    private static SettingTemplateSelector? selector;

    /// <summary>Replaced whenever the row's control is replaced, so a control armed for an earlier setting or template stays unarmed.</summary>
    private object armToken = new();

    private SettingViewModel? attached;
    private bool subscribed;
    private ControlKind? templateKind;
    private bool advanced;
    private bool resyncPending;
    private bool resyncForce;
    private bool updatingPin;
    private DispatcherQueueTimer? flashTimer;
    private Button? helpButton;
    private readonly ToolTip rowTip = new();

    public SettingRow()
    {
        InitializeComponent();
        rowTip.Opened += OnRowToolTipOpened;
        ToolTipService.SetToolTip(RootGrid, rowTip);
        AddHandler(KeyDownEvent, new KeyEventHandler(OnKeyDown), handledEventsToo: true); // F1, even if the control took the key
        Loaded += (_, _) => Subscribe();
        Unloaded += OnUnloaded;
    }

    /// <summary>True while a row writes view-model values into its control (the handlers must not send them back).</summary>
    internal static bool Syncing { get; private set; }

    public SettingViewModel? Setting
    {
        get => (SettingViewModel?)GetValue(SettingProperty);
        set => SetValue(SettingProperty, value);
    }

    /// <summary>True in Advanced: the pin shows for settings that can be pinned.</summary>
    public bool IsAdvanced
    {
        get => advanced;
        set
        {
            if (advanced != value)
            {
                advanced = value;
                UpdatePin();
            }
        }
    }

    /// <summary>The kind whose template the row shows (null without a setting).</summary>
    public ControlKind? TemplateKind => templateKind;

    /// <summary>The kind named by the realised template's root (its <c>Tag</c>), or null while it is not realised.</summary>
    public string? RealisedKind =>
        VisualTreeHelper.GetChildrenCount(ControlHost) > 0 && VisualTreeHelper.GetChild(ControlHost, 0) is FrameworkElement { Tag: string tag }
            ? tag
            : null;

    private static SettingTemplateSelector Selector =>
        selector ??= (SettingTemplateSelector)Application.Current.Resources["SettingTemplateSelector"];

    /// <summary>The row that contains <paramref name="d"/>, or null.</summary>
    public static SettingRow? Of(DependencyObject? d)
    {
        while (d is not null)
        {
            if (d is SettingRow row)
            {
                return row;
            }

            d = VisualTreeHelper.GetParent(d);
        }

        return null;
    }

    /// <summary>
    /// Shows the view-model's value in the control at the next dispatcher turn (once, however often it is asked).
    /// <paramref name="force"/> also overwrites a text box that has focus (after the user committed it).
    /// </summary>
    public void ScheduleResync(bool force)
    {
        resyncForce |= force;
        if (resyncPending)
        {
            return;
        }

        resyncPending = true;
        if (!DispatcherQueue.TryEnqueue(DispatcherQueuePriority.Low, Resync))
        {
            resyncPending = false;
        }
    }

    /// <summary>Moves keyboard focus to the row's control.</summary>
    public bool FocusControl()
    {
        Control? c = FindControl<Control>(ControlHost, x => x.IsTabStop && x.IsEnabled && x.Visibility == Visibility.Visible);
        return c?.Focus(FocusState.Programmatic) ?? false;
    }

    /// <summary>Highlights the row in Signal cyan at 20 % for <see cref="FlashTime"/> (a revealed setting).</summary>
    public void Flash()
    {
        // The brand cyan, or the system Highlight in high contrast (5a P8).
        Windows.UI.Color cyan = Services.ContrastWatcher.SystemHighContrast
            ? Services.ContrastWatcher.ToColor(Services.ContrastWatcher.SystemColors().Highlight)
            : (Windows.UI.Color)Application.Current.Resources["ZsCyan"];
        RootGrid.Background = new SolidColorBrush(Windows.UI.Color.FromArgb(0x33, cyan.R, cyan.G, cyan.B));
        flashTimer ??= DispatcherQueue.CreateTimer();
        flashTimer.Stop();
        flashTimer.Interval = FlashTime;
        flashTimer.IsRepeating = false;
        flashTimer.Tick -= OnFlashEnded;
        flashTimer.Tick += OnFlashEnded;
        flashTimer.Start();
    }

    /// <summary>The first element of type <typeparamref name="T"/> under <paramref name="root"/> that matches.</summary>
    internal static T? FindControl<T>(DependencyObject root, Func<T, bool>? match = null)
        where T : DependencyObject
    {
        int n = VisualTreeHelper.GetChildrenCount(root);
        for (int i = 0; i < n; i++)
        {
            DependencyObject child = VisualTreeHelper.GetChild(root, i);
            if (child is T t && (match is null || match(t)))
            {
                return t;
            }

            if (FindControl(child, match) is { } found)
            {
                return found;
            }
        }

        return null;
    }

    private void OnFlashEnded(DispatcherQueueTimer sender, object args)
    {
        sender.Stop();
        if (UiLifetime.IsClosed)
        {
            return; // the window is closing: its XAML may already be gone
        }

        RootGrid.Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent);
    }

    private void Attach()
    {
        SettingViewModel? vm = Setting;
        if (ReferenceEquals(vm, attached))
        {
            return;
        }

        Unsubscribe();
        attached = vm;
        templateKind = null;
        armToken = new object();
        if (vm is null)
        {
            // Recycled by the panel: show nothing until it gets a setting again.
            ControlHost.Content = null;
            ControlHost.ContentTemplate = null;
            Visibility = Visibility.Collapsed;
            return;
        }

        AutomationProperties.SetAutomationId(this, AutomationIds.Setting(vm.Id.Owner, vm.Id.Key));
        Subscribe();
    }

    /// <summary>Follows the setting again and catches up with what changed while it did not.</summary>
    private void Subscribe()
    {
        if (attached is not { } vm || subscribed)
        {
            return;
        }

        vm.PropertyChanged += OnSettingChanged;
        subscribed = true;
        ApplyTemplateForKind();
        UpdateLabel();
        UpdateError();
        UpdatePin();
        UpdateShown();
        ScheduleResync(force: true);
    }

    private void Unsubscribe()
    {
        if (attached is not null && subscribed)
        {
            attached.PropertyChanged -= OnSettingChanged;
        }

        subscribed = false;
    }

    /// <summary>
    /// A row taken out of the tree (its section's container discarded) stops following its setting, so the long-lived
    /// view-model doesn't keep it and its controls alive. WinUI may raise Unloaded late, after a re-parented row has
    /// already loaded again, so a row that is loaded stays subscribed.
    /// </summary>
    private void OnUnloaded(object sender, RoutedEventArgs e)
    {
        if (!IsLoaded)
        {
            Unsubscribe();
        }
    }

    private void OnSettingChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (!ReferenceEquals(sender, attached))
        {
            return;
        }

        switch (e.PropertyName)
        {
            case nameof(SettingViewModel.Kind):
                ApplyTemplateForKind();
                ScheduleResync(force: true);
                break;
            case nameof(SettingViewModel.Label):
            case nameof(SettingViewModel.Help):
                UpdateLabel();
                break;
            case nameof(SettingViewModel.Error):
                UpdateError();
                break;
            case nameof(SettingViewModel.IsShown):
                UpdateShown();
                break;
            case nameof(SettingViewModel.IsPinned):
            case nameof(SettingViewModel.CanPin):
                UpdatePin();
                break;
            case nameof(SettingViewModel.BoolValue):
            case nameof(SettingViewModel.NumberValue):
            case nameof(SettingViewModel.TextValue):
            case nameof(SettingViewModel.SelectedOption):
            case nameof(SettingViewModel.FrequencyHz):
            case nameof(SettingViewModel.Options):
            case nameof(SettingViewModel.Minimum):
            case nameof(SettingViewModel.Maximum):
                ScheduleResync(force: false);
                break;
        }
    }

    /// <summary>
    /// Chooses the control template for the current kind. A <see cref="DataTemplateSelector"/> is not consulted again on
    /// a property change, so the row asks it itself and re-creates the control.
    /// </summary>
    private void ApplyTemplateForKind()
    {
        if (attached is not { } vm || templateKind == vm.Kind)
        {
            return;
        }

        templateKind = vm.Kind;
        armToken = new object(); // the new control takes edits only once it has loaded and shows the value
        ControlHost.Content = null;
        ControlHost.ContentTemplate = Selector.Select(vm.Kind);
        ControlHost.Content = vm;
        PlaceParts(vm.Kind);
    }

    /// <summary>The label above the control for wide controls (and for every control at large text); left of it for compact ones.</summary>
    private void PlaceParts(ControlKind kind)
    {
        bool above = Services.TextScale.IsLarge || kind is ControlKind.Slider or ControlKind.Percent or ControlKind.Choice or ControlKind.Text
            or ControlKind.File or ControlKind.Folder or ControlKind.Frequency or ControlKind.Segmented or ControlKind.Readout;
        if (above)
        {
            Grid.SetRow(ControlHost, 1);
            Grid.SetColumn(ControlHost, 0);
            Grid.SetColumnSpan(ControlHost, 3);
            Grid.SetColumnSpan(LabelPanel, 2);
            ControlHost.HorizontalAlignment = HorizontalAlignment.Stretch;
        }
        else
        {
            Grid.SetRow(ControlHost, 0);
            Grid.SetColumn(ControlHost, 1);
            Grid.SetColumnSpan(ControlHost, 1);
            Grid.SetColumnSpan(LabelPanel, 1);
            ControlHost.HorizontalAlignment = HorizontalAlignment.Right;
        }
    }

    private void UpdateLabel()
    {
        if (attached is not { } vm)
        {
            return;
        }

        LabelText.Text = vm.Label;
        string shortHelp = HelpResolver.Resolve(vm.Descriptor, ShellServices.HelpPack).Short;
        AutomationProperties.SetName(this, vm.Label);
        AutomationProperties.SetHelpText(this, shortHelp);
        UpdateHelpButton(vm, shortHelp);
        rowTip.Content = vm.Label; // replaced by the full text when it opens
        string pinName = Localization.S.Fill(vm.IsPinned ? HelpKeys.SettingsUnpinName : HelpKeys.SettingsPinName, ("label", vm.Label));
        AutomationProperties.SetName(PinButton, pinName);
        ToolTipService.SetToolTip(PinButton, Localization.S.Text(vm.IsPinned ? HelpKeys.SettingsUnpinTip : HelpKeys.SettingsPinTip));
    }

    /// <summary>The ⓘ button in <c>HelpSlot</c>: shown when the setting has short help (plan P3).</summary>
    private void UpdateHelpButton(SettingViewModel vm, string shortHelp)
    {
        if (shortHelp.Length == 0)
        {
            HelpSlot.Content = null;
            return;
        }

        if (helpButton is null)
        {
            helpButton = new Button
            {
                Width = 24,
                Height = 24,
                Padding = new Thickness(0),
                MinWidth = 0,
                MinHeight = 0,
                Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent),
                BorderThickness = new Thickness(0),
                VerticalAlignment = VerticalAlignment.Center,
                Content = new FontIcon { Glyph = "", FontSize = 13 },
            };
            AutomationProperties.SetAutomationId(helpButton, AutomationIds.SettingHelp);
            helpButton.Click += OnHelpClick;
        }

        AutomationProperties.SetName(helpButton, Localization.S.Fill(HelpKeys.SettingsHelpFor, ("label", vm.Label)));
        ToolTipService.SetToolTip(helpButton, Localization.S.Fill(HelpKeys.SettingsHelpForTip, ("label", vm.Label)));
        HelpSlot.Content = helpButton;
    }

    private void OnHelpClick(object sender, RoutedEventArgs e)
    {
        if (!UiLifetime.IsClosed && attached is { } vm && ShellServices.HelpPresenter is { } help)
        {
            help.Show(vm, this); // beside the row, so the card never covers the row's own control
        }
    }

    /// <summary>
    /// The row's hover text (plan P3): label, short help, then "Now: value — meaning". Built when the tooltip opens, so
    /// the value is current.
    /// </summary>
    public string? BuildTooltipText() =>
        attached is { } vm ? TooltipText.Build(vm.Descriptor, vm.EngineValue, ShellServices.HelpPack) : null;

    private void OnRowToolTipOpened(object sender, RoutedEventArgs e)
    {
        if (UiLifetime.IsClosed || sender is not ToolTip tip)
        {
            return;
        }

        string? text = BuildTooltipText();
        if (text is null)
        {
            tip.IsOpen = false;
            return;
        }

        tip.Content = new TextBlock { Text = text, TextWrapping = TextWrapping.Wrap, MaxWidth = 320 };
    }

    private void UpdateError()
    {
        string? error = attached?.Error;
        ErrorText.Text = error ?? "";
        ErrorText.Visibility = string.IsNullOrEmpty(error) ? Visibility.Collapsed : Visibility.Visible;
        if (!string.IsNullOrEmpty(error))
        {
            // Screen readers announce the owner's message (a live region).
            AutomationPeer? peer = FrameworkElementAutomationPeer.FromElement(ErrorText) ?? FrameworkElementAutomationPeer.CreatePeerForElement(ErrorText);
            peer?.RaiseAutomationEvent(AutomationEvents.LiveRegionChanged);
        }
    }

    private void UpdateShown() =>
        Visibility = attached is { IsShown: true } ? Visibility.Visible : Visibility.Collapsed;

    /// <summary>The pin shows for a pinnable setting in Advanced, and always for a pinned one (so it can be unpinned).</summary>
    private void UpdatePin()
    {
        if (attached is not { } vm)
        {
            PinButton.Visibility = Visibility.Collapsed;
            return;
        }

        PinButton.Visibility = (vm.CanPin && advanced) || vm.IsPinned ? Visibility.Visible : Visibility.Collapsed;

        // In Advanced the pin column keeps its width on every row, so the controls line up.
        PinColumn.Width = advanced ? new GridLength(32) : GridLength.Auto;
        updatingPin = true;
        try
        {
            PinButton.IsChecked = vm.IsPinned;
        }
        finally
        {
            updatingPin = false;
        }

        UpdateLabel();
    }

    /// <summary>A click or UIA Toggle on the pin asks the view-model; the button then shows what the panel decided.</summary>
    private void OnPinChecked(object sender, RoutedEventArgs e)
    {
        if (updatingPin || attached is not { } vm)
        {
            return;
        }

        if (PinButton.IsChecked != vm.IsPinned)
        {
            vm.TogglePinCommand.Execute(null);
        }

        UpdatePin();
    }

    private void OnKeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (e.Key == VirtualKey.F1 && !UiLifetime.IsClosed && attached is { } vm && ShellServices.HelpPresenter is { } help)
        {
            e.Handled = true;
            help.Show(vm, this);
        }
    }

    /// <summary>Writes the view-model's current value into the control where they differ.</summary>
    private void Resync()
    {
        resyncPending = false;
        bool force = resyncForce;
        resyncForce = false;
        if (UiLifetime.IsClosed || attached is not { } vm || templateKind is not { } kind)
        {
            return;
        }

        FrameworkElement? control = InputControl(kind);
        Syncing = true;
        try
        {
            switch (control)
            {
                case ToggleSwitch t when t.IsOn != vm.BoolValue:
                    t.IsOn = vm.BoolValue;
                    break;
                case NumberBox n when !n.Value.Equals(vm.NumberValue):
                    n.Value = vm.NumberValue;
                    break;
                case Slider s when !s.Value.Equals(vm.NumberValue) && vm.NumberValue >= s.Minimum && vm.NumberValue <= s.Maximum:
                    s.Value = vm.NumberValue;
                    break;
                case ComboBox c when !ReferenceEquals(c.SelectedItem, vm.SelectedOption):
                    c.SelectedItem = vm.SelectedOption;
                    break;
                case RadioButtons r:
                    int index = vm.SelectedOption is { } o ? IndexOf(vm.Options, o) : -1;
                    if (r.SelectedIndex != index)
                    {
                        r.SelectedIndex = index;
                    }

                    break;
                case FrequencyBox f when !f.Value.Equals(vm.FrequencyHz):
                    f.Value = vm.FrequencyHz;
                    break;
                case TextBox box:
                    bool editing = box.FocusState != FocusState.Unfocused;
                    if (force || !editing)
                    {
                        string text = kind == ControlKind.File && !editing ? SettingTemplates.FitPath(box, vm.TextValue) : vm.TextValue;
                        if (box.Text != text)
                        {
                            box.Text = text;
                        }
                    }

                    break;
            }
        }
        finally
        {
            Syncing = false;
        }

        // From now on the control's own value events may be the user's edits (see AcceptsInput). Until it has loaded,
        // its bindings may still be settling; its Loaded event asks for another resync (SettingTemplates.OnControlLoaded).
        if (control is { IsLoaded: true })
        {
            control.SetValue(ArmedForProperty, armToken);
        }
    }

    /// <summary>The control of a <paramref name="kind"/> template that takes the user's edits, or null (none, or not realised yet).</summary>
    private FrameworkElement? InputControl(ControlKind kind) => kind switch
    {
        ControlKind.Toggle => FindControl<ToggleSwitch>(ControlHost),
        ControlKind.Number => FindControl<NumberBox>(ControlHost),
        ControlKind.Slider or ControlKind.Percent => FindControl<Slider>(ControlHost),
        ControlKind.Choice => FindControl<ComboBox>(ControlHost),
        ControlKind.Segmented => FindControl<RadioButtons>(ControlHost),
        ControlKind.Frequency => FindControl<FrequencyBox>(ControlHost),
        ControlKind.Text or ControlKind.File or ControlKind.Folder => FindControl<TextBox>(ControlHost),
        _ => null,
    };

    /// <summary>
    /// True when <paramref name="sender"/>, a row's control, may be reporting the user's edit: it has loaded, its row
    /// has written the setting's value into it since it was created (<see cref="Resync"/>), and no row is writing a
    /// value into a control now. A control that is being created or re-templated moves its own value as its bindings
    /// arrive (a slider whose minimum is above 0 clamps its initial 0 up to it); those events must never reach the owner.
    /// </summary>
    internal static bool AcceptsInput(object sender) =>
        !Syncing
        && sender is FrameworkElement { IsLoaded: true } fe
        && Of(fe) is { attached: { } vm } row
        && ReferenceEquals(fe.DataContext, vm)
        && ReferenceEquals(fe.GetValue(ArmedForProperty), row.armToken);

    private static int IndexOf(IReadOnlyList<OptionViewModel> options, OptionViewModel o)
    {
        for (int i = 0; i < options.Count; i++)
        {
            if (ReferenceEquals(options[i], o))
            {
                return i;
            }
        }

        return -1;
    }
}
