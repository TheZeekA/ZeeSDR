// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media.Animation;
using ZeeSDR.App.Services;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Presets;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Views;

/// <summary>
/// Shows a <see cref="FirstRunWizardViewModel"/> as a full-window overlay (plan P7). Nothing it shows sends anything:
/// only Finish (the view-model) applies. UI thread only; view-model changes after the window closed are ignored.
/// </summary>
public sealed partial class FirstRunWizard : UserControl
{
    /// <summary>The card keeps this much of the window free (above and below together).</summary>
    private const double WindowMargin = 48;

    private static readonly TimeSpan FadeTime = TimeSpan.FromMilliseconds(150);

    private readonly FirstRunWizardViewModel vm;
    private readonly HelpPack help;
    private readonly Func<Task<bool>> confirmSkip;
    private bool syncingChoice;
    private bool asking;

    /// <param name="vm">The wizard's view-model.</param>
    /// <param name="help">The shell copy.</param>
    /// <param name="confirmSkip">Asks "Skip the setup?"; true for Yes.</param>
    public FirstRunWizard(FirstRunWizardViewModel vm, HelpPack help, Func<Task<bool>> confirmSkip)
    {
        this.vm = vm ?? throw new ArgumentNullException(nameof(vm));
        this.help = help ?? throw new ArgumentNullException(nameof(help));
        this.confirmSkip = confirmSkip ?? throw new ArgumentNullException(nameof(confirmSkip));
        InitializeComponent();

        WelcomeText.Text = help.Text(HelpKeys.WizardWelcomeText);
        NetworkLink.Content = help.Text(HelpKeys.WizardRadioNetwork);
        NetworkLink.Command = vm.UseNetworkCommand;
        BackButton.Command = vm.BackCommand;
        NextButton.Command = vm.NextCommand;
        FinishButton.Command = vm.FinishCommand;
        if (vm.Driver is DriverSetupViewModel driver)
        {
            DriverPage.ViewModel = driver;
        }

        DriverPage.NotNowRequested += () =>
        {
            if (vm.NextCommand.CanExecute(null))
            {
                vm.NextCommand.Execute(null);
            }
        };

        syncingChoice = true;
        try
        {
            Choices.ItemsSource = vm.Choices;
            Choices.SelectedItem = vm.Chosen;
        }
        finally
        {
            syncingChoice = false;
        }

        vm.PropertyChanged += OnChanged;
        SizeChanged += (_, _) => FitCard();
        Loaded += (_, _) =>
        {
            FitCard();
            ShowPage(animate: false);
        };
        Unloaded += (_, _) =>
        {
            vm.PropertyChanged -= OnChanged;
            focusTimer?.Stop();
        };
        AddHandler(KeyDownEvent, new KeyEventHandler(OnKey), handledEventsToo: true); // the presets list marks Enter handled
        AddHandler(PointerPressedEvent, new PointerEventHandler((_, _) => StopFocusRetry()), handledEventsToo: true);
        Sync();
    }

    /// <summary>The wizard's view-model.</summary>
    public FirstRunWizardViewModel ViewModel => vm;

    private void FitCard()
    {
        if (ActualHeight > 0)
        {
            Card.MaxHeight = Math.Max(160, ActualHeight - WindowMargin);
        }
    }

    private void OnChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (UiLifetime.IsClosed)
        {
            return;
        }

        if (e.PropertyName == nameof(FirstRunWizardViewModel.Step))
        {
            ShowPage(animate: true);
            return;
        }

        RadioFinding before = shownFinding;
        Sync();
        if (e.PropertyName == nameof(FirstRunWizardViewModel.Finding) && before == RadioFinding.Looking && vm.Finding != RadioFinding.Looking
            && vm.Step == WizardStep.Radio && (FocusManager.GetFocusedElement(XamlRoot) is not DependencyObject f || !IsInside(f, DriverPage)))
        {
            // The radio check finished: Next (now enabled) takes the focus, so Enter goes on. (While it looked, Next was
            // disabled and the focus moved off it.) The driver page's own buttons keep the focus.
            DispatcherQueue.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low, () =>
            {
                if (!UiLifetime.IsClosed && IsLoaded && vm.Step == WizardStep.Radio && NextButton.IsEnabled)
                {
                    NextButton.Focus(FocusState.Keyboard);
                }
            });
        }
    }

    private static bool IsInside(DependencyObject d, DependencyObject container)
    {
        for (DependencyObject? p = d; p is not null; p = Microsoft.UI.Xaml.Media.VisualTreeHelper.GetParent(p))
        {
            if (ReferenceEquals(p, container))
            {
                return true;
            }
        }

        return false;
    }

    private RadioFinding shownFinding = RadioFinding.Looking;

    /// <summary>Texts, the radio page's parts and the buttons for the current step.</summary>
    private void Sync()
    {
        WizardStep step = vm.Step;
        shownFinding = vm.Finding;
        PageTitle.Text = help.Text(step switch
        {
            WizardStep.Welcome => HelpKeys.WizardWelcomeTitle,
            WizardStep.Radio => HelpKeys.WizardRadioTitle,
            WizardStep.Listen => HelpKeys.WizardListenTitle,
            _ => HelpKeys.WizardReadyTitle,
        });
        FindingText.Text = vm.FindingText;
        bool looking = vm.Finding == RadioFinding.Looking;
        LookingRing.IsActive = looking && step == WizardStep.Radio;
        LookingRing.Visibility = looking ? Visibility.Visible : Visibility.Collapsed;
        DriverPage.Visibility = vm.Finding == RadioFinding.NeedsDriver ? Visibility.Visible : Visibility.Collapsed;
        SummaryText.Text = vm.Summary;
        NextButton.Content = vm.NextText;
        FinishButton.Content = vm.FinishText;
        bool ready = step == WizardStep.Ready;
        NextButton.Visibility = ready ? Visibility.Collapsed : Visibility.Visible;
        FinishButton.Visibility = ready ? Visibility.Visible : Visibility.Collapsed;
        BackButton.Visibility = step == WizardStep.Welcome ? Visibility.Collapsed : Visibility.Visible;

        if (!ReferenceEquals(Choices.SelectedItem, vm.Chosen))
        {
            syncingChoice = true;
            try
            {
                Choices.SelectedItem = vm.Chosen;
            }
            finally
            {
                syncingChoice = false;
            }
        }
    }

    /// <summary>Shows the current step's page (a 150 ms fade unless animations are off) and focuses its first control.</summary>
    private void ShowPage(bool animate)
    {
        Sync();
        WizardStep step = vm.Step;
        WelcomePage.Visibility = step == WizardStep.Welcome ? Visibility.Visible : Visibility.Collapsed;
        RadioPage.Visibility = step == WizardStep.Radio ? Visibility.Visible : Visibility.Collapsed;
        Choices.Visibility = step == WizardStep.Listen ? Visibility.Visible : Visibility.Collapsed;
        ReadyPage.Visibility = step == WizardStep.Ready ? Visibility.Visible : Visibility.Collapsed;
        Body.ChangeView(null, 0, null, disableAnimation: true);

        if (animate && new Windows.UI.ViewManagement.UISettings().AnimationsEnabled)
        {
            var fade = new DoubleAnimation { From = 0, To = 1, Duration = new Duration(FadeTime) };
            Storyboard.SetTarget(fade, Body);
            Storyboard.SetTargetProperty(fade, nameof(Opacity));
            var sb = new Storyboard();
            sb.Children.Add(fade);
            sb.Begin();
        }
        else
        {
            Body.Opacity = 1;
        }

        focusTries = 0;
        focusStep = step;
        focusFrom = XamlRoot is null ? null : FocusManager.GetFocusedElement(XamlRoot) as DependencyObject;
        focusFirstPending = true;
        DispatcherQueue.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low, FocusFirst);
    }

    private const int MaxFocusTries = 20;
    private int focusTries;
    private WizardStep focusStep;
    private DependencyObject? focusFrom; // what had the focus when the page was shown
    private bool focusFirstPending; // the page's first focus is queued: the key or click that showed the page doesn't stop it

    /// <summary>
    /// Focuses the shown page's first control. A page that has just become visible may not be laid out yet, and then the
    /// focus doesn't take (the presets list on a busy PC: the focus stayed on Next, so the arrow keys did nothing). It is
    /// checked and tried again on later frames, up to <see cref="MaxFocusTries"/> times, while the page is the same and
    /// the user hasn't acted: the retries stop at the first key or click, or once the focus has moved somewhere else
    /// (M8: the wizard never pulls the focus back from where the user put it).
    /// </summary>
    private void FocusFirst()
    {
        focusFirstPending = false;
        if (UiLifetime.IsClosed || !IsLoaded || vm.Step != focusStep || focusTries >= MaxFocusTries)
        {
            return;
        }

        if (focusTries > 0 && FocusManager.GetFocusedElement(XamlRoot) is DependencyObject now && !ReferenceEquals(now, focusFrom))
        {
            return; // the focus moved since the page was shown (into the target, or where the user put it)
        }

        Control target = vm.Step switch
        {
            WizardStep.Welcome => NextButton,
            // While the radio check runs Next is disabled: the rtl_tcp link (the other way on), not Back, so a stray Enter
            // never leaves the page.
            WizardStep.Radio => NextButton.IsEnabled ? NextButton
                : NetworkLink is { Visibility: Visibility.Visible, IsEnabled: true } ? NetworkLink : BackButton,
            WizardStep.Listen => Choices,
            _ => FinishButton,
        };
        target.Focus(FocusState.Keyboard);
        if (FocusManager.GetFocusedElement(XamlRoot) is DependencyObject f && IsInside(f, target))
        {
            return;
        }

        if (++focusTries < MaxFocusTries)
        {
            focusTimer ??= CreateFocusTimer();
            focusTimer.Start();
        }
    }

    private Microsoft.UI.Dispatching.DispatcherQueueTimer? focusTimer;

    private void StopFocusRetry()
    {
        if (focusFirstPending)
        {
            return;
        }

        focusTries = MaxFocusTries;
        focusTimer?.Stop();
    }

    private Microsoft.UI.Dispatching.DispatcherQueueTimer CreateFocusTimer()
    {
        Microsoft.UI.Dispatching.DispatcherQueueTimer t = DispatcherQueue.CreateTimer();
        t.Interval = TimeSpan.FromMilliseconds(50); // the next frames: the page gets laid out meanwhile
        t.IsRepeating = false;
        t.Tick += (_, _) => FocusFirst();
        return t;
    }

    private void OnChoiceChanged(object sender, SelectionChangedEventArgs e)
    {
        if (!syncingChoice && Choices.SelectedItem is PresetItem item && !ReferenceEquals(item, vm.Chosen))
        {
            vm.Chosen = item;
        }
    }

    /// <summary>Each choice's accessible name is its label (screen readers, UI tests).</summary>
#pragma warning disable CA1822 // A XAML event handler: the generated code wires it on the instance.
    private void OnChoiceContainer(ListViewBase sender, ContainerContentChangingEventArgs args)
#pragma warning restore CA1822
    {
        if (args.Item is PresetItem item)
        {
            Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(args.ItemContainer, item.Label);
        }
    }

    private void OnNetwork(object sender, RoutedEventArgs e)
    {
        // The command runs from the link's Command; the focus moves on to Next.
        DispatcherQueue.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low, () =>
        {
            if (!UiLifetime.IsClosed && IsLoaded)
            {
                NextButton.Focus(FocusState.Keyboard);
            }
        });
    }

    /// <summary>Enter = Next or Finish (a focused button handles its own Enter); Esc = Skip, after asking.</summary>
    private void OnKey(object sender, KeyRoutedEventArgs e)
    {
        StopFocusRetry(); // the user is using the keyboard: the focus stays where it is
        if (UiLifetime.IsClosed)
        {
            return;
        }

        if (e.Key == Windows.System.VirtualKey.Escape && !e.Handled)
        {
            e.Handled = true;
            _ = AskSkipAsync();
        }
        else if (e.Key == Windows.System.VirtualKey.Enter && e.OriginalSource is not ButtonBase) // a focused button or link handles its own Enter
        {
            e.Handled = true;
            if (vm.Step == WizardStep.Ready)
            {
                if (vm.FinishCommand.CanExecute(null))
                {
                    vm.FinishCommand.Execute(null);
                }
            }
            else if (vm.NextCommand.CanExecute(null))
            {
                vm.NextCommand.Execute(null);
            }
        }
    }

    private void OnSkip(object sender, RoutedEventArgs e) => _ = AskSkipAsync();

    /// <summary>"Skip the setup? You can run it again from the command palette (Ctrl+K)." Yes skips; No stays.</summary>
    private async Task AskSkipAsync()
    {
        if (asking || !vm.SkipCommand.CanExecute(null))
        {
            return;
        }

        asking = true;
        try
        {
            if (await confirmSkip().ConfigureAwait(true) && !UiLifetime.IsClosed && vm.SkipCommand.CanExecute(null))
            {
                await vm.SkipCommand.ExecuteAsync(null).ConfigureAwait(true);
            }
        }
        finally
        {
            asking = false;
        }
    }
}
