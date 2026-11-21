// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Automation.Peers;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Windows.Foundation;
using Windows.System;
using ZeeSDR.App.Services;
using ZeeSDR.Shell.Text;
using DispatcherQueueTimer = Microsoft.UI.Dispatching.DispatcherQueueTimer;

namespace ZeeSDR.App.Controls;

/// <summary>
/// A frequency box (P20), used in the toolbar (<see cref="IsToolbar"/>) and by Frequency settings. UI thread only.
/// </summary>
/// <remarks>
/// <list type="bullet">
/// <item>It shows <see cref="Value"/> as <see cref="FrequencyText.Toolbar"/> (toolbar) or <see cref="FrequencyText.Short"/>.
/// While the user's text differs from that, a new <see cref="Value"/> does not overwrite it.</item>
/// <item>While typing, a preview says what the text means (<c>→ 7.074 GHz</c>): a bare number below 10 000 is MHz, so
/// "7074" is 7.074 GHz; 10 000 or more is Hz.</item>
/// <item>Enter parses the text (<see cref="FrequencyText.TryParse"/>) and raises <see cref="Committed"/>. Text it can't
/// read gets a red border and <see cref="ParseMessage"/>, and nothing is committed. Escape (or leaving the box) puts
/// the value back.</item>
/// <item>Up/Down step by the digit at the caret in the toolbar (the SDR++ habit), otherwise by <see cref="Step"/>; the
/// mouse wheel over a toolbar digit does the same. Each step commits.</item>
/// </list>
/// </remarks>
public sealed partial class FrequencyBox : UserControl
{
    /// <summary>The message for text that is not a frequency.</summary>
    public const string ParseMessage = "Type a frequency like 100.3 or 7074k";

    /// <summary>How long a message stays under the toolbar box.</summary>
    public static readonly TimeSpan MessageTime = TimeSpan.FromSeconds(4);

    /// <summary>How long after a commit the display ignores <see cref="Value"/> echoes (P21's edit window).</summary>
    public static readonly TimeSpan EditWindow = Shell.ViewModels.SettingViewModel.EditWindow;

    /// <summary>The longest the display waits for an unanswered request before showing <see cref="Value"/> again.</summary>
    public static readonly TimeSpan MaxPending = TimeSpan.FromSeconds(5);

    public static readonly DependencyProperty ValueProperty = DependencyProperty.Register(
        nameof(Value), typeof(double), typeof(FrequencyBox), new PropertyMetadata(0.0, (d, _) => ((FrequencyBox)d).OnValueChanged()));

    public static readonly DependencyProperty MinimumProperty = DependencyProperty.Register(
        nameof(Minimum), typeof(double), typeof(FrequencyBox), new PropertyMetadata(0.0));

    public static readonly DependencyProperty MaximumProperty = DependencyProperty.Register(
        nameof(Maximum), typeof(double), typeof(FrequencyBox), new PropertyMetadata(FrequencyText.MaxHz));

    public static readonly DependencyProperty StepProperty = DependencyProperty.Register(
        nameof(Step), typeof(double), typeof(FrequencyBox), new PropertyMetadata(SettingTemplates.DefaultFrequencyStep));

    private bool isToolbar;
    private bool settingText;
    private string shown = "";
    private string handled = "";
    private DispatcherQueueTimer? hintTimer;
    private DispatcherQueueTimer? pendingTimer;
    private double? pendingHz;
    private DateTime pendingSince;
    private int inFlight;

    public FrequencyBox()
    {
        InitializeComponent();
        Box.TextChanged += OnTextChanged;
        Box.PreviewKeyDown += OnPreviewKeyDown;
        Box.LostFocus += OnLostFocus;
        Box.AddHandler(PointerWheelChangedEvent, new PointerEventHandler(OnWheel), handledEventsToo: true);
        ShowValue(keepCaret: false);
    }

    /// <summary>The user committed a frequency (Hz): Enter on readable text, or a step.</summary>
    public event Windows.Foundation.TypedEventHandler<FrequencyBox, double>? Committed;

    /// <summary>The frequency shown, in Hz.</summary>
    public double Value
    {
        get => (double)GetValue(ValueProperty);
        set => SetValue(ValueProperty, value);
    }

    /// <summary>The lowest frequency a step goes to (Hz).</summary>
    public double Minimum
    {
        get => (double)GetValue(MinimumProperty);
        set => SetValue(MinimumProperty, value);
    }

    /// <summary>The highest frequency a step goes to (Hz); no limit (1 THz) when not above <see cref="Minimum"/>.</summary>
    public double Maximum
    {
        get => (double)GetValue(MaximumProperty);
        set => SetValue(MaximumProperty, value);
    }

    /// <summary>The Up/Down step outside the toolbar (Hz).</summary>
    public double Step
    {
        get => (double)GetValue(StepProperty);
        set => SetValue(StepProperty, value);
    }

    /// <summary>The toolbar's box: the long form, right-aligned and larger, with its messages floating below.</summary>
    public bool IsToolbar
    {
        get => isToolbar;
        set
        {
            isToolbar = value;
            Box.TextAlignment = value ? TextAlignment.Right : TextAlignment.Left;
            Box.FontSize = value ? 20 : 14;
            HideHint();
            ShowValue(keepCaret: false);
        }
    }

    /// <summary>The text box's UI Automation id (the box itself is what tests and screen readers use).</summary>
    public string BoxAutomationId
    {
        get => AutomationProperties.GetAutomationId(Box);
        set => AutomationProperties.SetAutomationId(Box, value ?? "");
    }

    /// <summary>The text box's accessible name.</summary>
    public string BoxName
    {
        get => AutomationProperties.GetName(Box);
        set => AutomationProperties.SetName(Box, value ?? "");
    }

    /// <summary>The text box's accessible help text.</summary>
    public string BoxHelpText
    {
        get => AutomationProperties.GetHelpText(Box);
        set => AutomationProperties.SetHelpText(Box, value ?? "");
    }

    /// <summary>The text the box shows now (for tests and the window).</summary>
    public string Text => Box.Text;

    /// <summary>The preview or message shown under the box now ("" when none).</summary>
    public string HintText => isToolbar ? (HintPopup.IsOpen ? PopupHint.Text : "") : InlineHint.Text;

    /// <summary>Self-test hook: the user typed <paramref name="text"/>.</summary>
    internal void TypeForTest(string text) => Box.Text = text;

    /// <summary>Self-test hook: one Up/Down step (or wheel notch) of <paramref name="place"/> Hz.</summary>
    internal void StepForTest(int direction, double place) => StepBy(direction, place);

    /// <summary>Self-test hook: the pending edit's timer (if running) is due after <paramref name="due"/> instead.</summary>
    internal void ExpirePendingForTest(TimeSpan due)
    {
        if (pendingHz is not null && pendingTimer is { } t)
        {
            t.Stop();
            t.Interval = due;
            t.Start();
        }
    }

    /// <summary>Self-test hook: where the box measures its characters (for the wheel's digit hit test).</summary>
    internal string DescribeGeometry()
    {
        string text = Box.Text;
        if (text.Length == 0)
        {
            return "empty";
        }

        Rect first = Box.GetRectFromCharacterIndex(0, false);
        Rect last = Box.GetRectFromCharacterIndex(text.Length - 1, true);
        return FormattableString.Invariant(
            $"box {Box.ActualWidth:0.#} wide, padding {Box.Padding.Left:0.#}, border {Box.BorderThickness.Left:0.#}, char0 x {first.X:0.#}, last right {last.X:0.#}");
    }

    /// <summary>Focuses the box and selects its text (Ctrl+L).</summary>
    public void FocusAndSelectAll()
    {
        Box.Focus(FocusState.Keyboard);
        Box.SelectAll();
    }

    /// <summary>Shows <see cref="Value"/> again, dropping the user's text and any message.</summary>
    public void Revert()
    {
        EndPending();
        ShowValue(keepCaret: false);
        ClearInvalid();
        HideHint();
    }

    /// <summary>Shows a message about the last commit below the box (for <see cref="MessageTime"/> in the toolbar).</summary>
    public void ShowMessage(string text)
    {
        ArgumentNullException.ThrowIfNull(text);
        ShowHint(text, error: true);
    }

    /// <summary>
    /// True while the box holds the user's text rather than its own. Read from the text itself, not from TextChanged,
    /// which WinUI raises later: a key pressed right after a change must already see it.
    /// </summary>
    private bool Dirty => Box.Text != shown;

    private string Format(double hz) => isToolbar ? FrequencyText.Toolbar(hz, UiFormat.Culture) : FrequencyText.Short(hz, UiFormat.Culture);

    private void OnValueChanged()
    {
        // While a commit is pending, echoes (often of an earlier step) don't move the display (P21).
        if (pendingHz is null && !Dirty)
        {
            ShowValue(keepCaret: true);
        }
    }

    /// <summary>
    /// The box committed <paramref name="hz"/>: steps continue from it, and <see cref="Value"/> changes are held back
    /// until <see cref="EditWindow"/> has passed with no request in flight (<see cref="RequestStarted"/>).
    /// </summary>
    private void BeginPending(double hz)
    {
        pendingHz = hz;
        pendingSince = DateTime.UtcNow;
        pendingTimer ??= CreatePendingTimer();
        pendingTimer.Stop();
        pendingTimer.Interval = EditWindow;
        pendingTimer.Start();
    }

    private DispatcherQueueTimer CreatePendingTimer()
    {
        DispatcherQueueTimer t = DispatcherQueue.CreateTimer();
        t.IsRepeating = false;
        t.Tick += (s, _) =>
        {
            s.Stop();
            if (UiLifetime.IsClosed)
            {
                return; // the window is closing: its XAML may already be gone
            }

            if (inFlight > 0 && DateTime.UtcNow - pendingSince < MaxPending)
            {
                s.Interval = EditWindow; // the tune hasn't answered yet: keep holding (bounded)
                s.Start();
                return;
            }

            EndPending();
            if (!Dirty)
            {
                ShowValue(keepCaret: true); // the engine's value, whatever it settled on
            }
        };
        return t;
    }

    private void EndPending()
    {
        pendingHz = null;
        pendingTimer?.Stop();
    }

    /// <summary>The owner started sending a committed value (the toolbar's tune); held echoes wait for it.</summary>
    public void RequestStarted() => inFlight++;

    /// <summary>The send started by <see cref="RequestStarted"/> finished.</summary>
    public void RequestEnded() => inFlight = Math.Max(0, inFlight - 1);

    private void ShowValue(bool keepCaret) => SetText(Format(Value), keepCaret);

    /// <summary>Shows <paramref name="text"/> as the box's own text (not the user's), keeping the caret's distance from the end.</summary>
    private void SetText(string text, bool keepCaret)
    {
        int fromEnd = Box.Text.Length - Box.SelectionStart;
        settingText = true;
        try
        {
            if (Box.Text != text)
            {
                Box.Text = text;
                if (keepCaret && Box.FocusState != FocusState.Unfocused)
                {
                    Box.SelectionStart = Math.Clamp(text.Length - fromEnd, 0, text.Length);
                }
            }
        }
        finally
        {
            settingText = false;
        }

        shown = text;
        handled = text;
    }

    private void OnTextChanged(object sender, TextChangedEventArgs e)
    {
        // TextChanged comes later than the change: ignore text already dealt with (set by the box, or committed).
        if (settingText || Box.Text == handled)
        {
            return;
        }

        handled = Box.Text;
        ClearInvalid();
        if (Dirty && FrequencyText.TryParse(Box.Text, out double hz))
        {
            ShowHint("→ " + FrequencyText.Short(hz, UiFormat.Culture), error: false);
        }
        else
        {
            HideHint();
        }
    }

    private void OnPreviewKeyDown(object sender, KeyRoutedEventArgs e)
    {
        switch (e.Key)
        {
            case VirtualKey.Enter:
                e.Handled = true;
                Commit();
                break;
            case VirtualKey.Escape:
                e.Handled = true;
                Revert();
                break;
            case VirtualKey.Up:
            case VirtualKey.Down:
                if (!Dirty)
                {
                    e.Handled = true;
                    StepBy(e.Key == VirtualKey.Up ? 1 : -1, isToolbar ? DigitPlaceAtCaret() : null);
                }

                break;
        }
    }

    private void OnLostFocus(object sender, RoutedEventArgs e)
    {
        if (!Dirty)
        {
            return;
        }

        // A setting row commits readable text on leaving, like the other setting boxes. The toolbar drops it: a
        // half-typed frequency there must never tune the radio by accident.
        if (!isToolbar && FrequencyText.TryParse(Box.Text, out _))
        {
            Commit();
        }
        else
        {
            Revert();
        }
    }

    private void Commit()
    {
        handled = Box.Text;
        if (!Dirty)
        {
            HideHint();
            return;
        }

        if (!FrequencyText.TryParse(Box.Text, out double hz))
        {
            Box.BorderBrush = (Brush)Application.Current.Resources["SystemFillColorCriticalBrush"];
            ShowHint(ParseMessage, error: true);
            return;
        }

        // Shown before the event: a handler that refuses it at once puts the old value back through Value.
        SetText(Format(hz), keepCaret: false);
        HideHint();
        BeginPending(hz);
        Committed?.Invoke(this, hz);
    }

    /// <summary>Steps the value by <paramref name="place"/> Hz (or <see cref="Step"/>) and commits it.</summary>
    private void StepBy(int direction, double? place)
    {
        // Quick steps (a held key, a fast wheel) add up on the value last committed, not on a Value still on its way.
        double from = pendingHz ?? Value;
        double step = place ?? Step;
        if (!(step > 0) || !double.IsFinite(from))
        {
            return;
        }

        double max = Maximum > Minimum ? Maximum : FrequencyText.MaxHz;
        double hz = Math.Clamp(from + (direction * step), Math.Max(0, Minimum), max);
        if (hz == from)
        {
            return;
        }

        SetText(Format(hz), keepCaret: true);
        ClearInvalid();
        HideHint();
        BeginPending(hz);
        Committed?.Invoke(this, hz);
    }

    /// <summary>The place value (Hz) of the toolbar digit at the caret: the digit after it, else the one before.</summary>
    private double? DigitPlaceAtCaret()
    {
        int i = Box.SelectionStart;
        return DigitPlace(i) ?? DigitPlace(i - 1);
    }

    /// <summary>
    /// The place value of the digit at <paramref name="index"/> in the toolbar form (<c>100.300 000 MHz</c>), whose last
    /// digit is 1 Hz: ten to the number of digits after it. Null when it is not a digit.
    /// </summary>
    private double? DigitPlace(int index)
    {
        string text = Box.Text;
        if (text != shown || index < 0 || index >= text.Length || !char.IsAsciiDigit(text[index]))
        {
            return null;
        }

        int after = 0;
        for (int j = index + 1; j < text.Length; j++)
        {
            if (char.IsAsciiDigit(text[j]))
            {
                after++;
            }
        }

        return Math.Pow(10, after);
    }

    /// <summary>The mouse wheel over a toolbar digit steps by that digit (expert speed).</summary>
    private void OnWheel(object sender, PointerRoutedEventArgs e)
    {
        if (!isToolbar || Dirty || !IsEnabled)
        {
            return;
        }

        Point p = e.GetCurrentPoint(Box).Position;
        int delta = e.GetCurrentPoint(Box).Properties.MouseWheelDelta;
        if (delta == 0 || DigitUnder(p.X) is not { } index || DigitPlace(index) is not { } place)
        {
            return;
        }

        e.Handled = true;
        StepBy(delta > 0 ? 1 : -1, place);
    }

    /// <summary>The digit nearest to <paramref name="x"/> (box coordinates), or null.</summary>
    private int? DigitUnder(double x)
    {
        string text = Box.Text;
        double offset = Box.Padding.Left + Box.BorderThickness.Left;
        int? best = null;
        double bestDistance = double.MaxValue;
        for (int i = 0; i < text.Length; i++)
        {
            if (!char.IsAsciiDigit(text[i]))
            {
                continue;
            }

            Rect r = Box.GetRectFromCharacterIndex(i, false);
            double centre = offset + r.X + (r.Width / 2);
            double d = Math.Abs(centre - x);
            if (d < bestDistance)
            {
                bestDistance = d;
                best = i;
            }
        }

        return best;
    }

    private void ClearInvalid() => Box.ClearValue(Control.BorderBrushProperty);

    private void ShowHint(string text, bool error)
    {
        Brush foreground = (Brush)Application.Current.Resources[error ? "SystemFillColorCriticalBrush" : "TextFillColorSecondaryBrush"];
        TextBlock target;
        if (isToolbar)
        {
            PopupHint.Text = text;
            PopupHint.Foreground = foreground;
            HintBorder.RequestedTheme = ActualTheme;
            HintPopup.VerticalOffset = Box.ActualHeight + 4;
            HintPopup.IsOpen = true;
            target = PopupHint;
        }
        else
        {
            InlineHint.Text = text;
            InlineHint.Foreground = foreground;
            InlineHint.Visibility = Visibility.Visible;
            target = InlineHint;
        }

        if (error)
        {
            (FrameworkElementAutomationPeer.FromElement(target) ?? FrameworkElementAutomationPeer.CreatePeerForElement(target))
                ?.RaiseAutomationEvent(AutomationEvents.LiveRegionChanged);
        }

        hintTimer?.Stop();
        if (error && isToolbar)
        {
            hintTimer ??= CreateHintTimer();
            hintTimer.Interval = MessageTime;
            hintTimer.Start();
        }
    }

    private DispatcherQueueTimer CreateHintTimer()
    {
        DispatcherQueueTimer t = DispatcherQueue.CreateTimer();
        t.IsRepeating = false;
        t.Tick += (s, _) =>
        {
            s.Stop();
            if (!UiLifetime.IsClosed)
            {
                HideHint();
            }
        };
        return t;
    }

    private void HideHint()
    {
        hintTimer?.Stop();
        HintPopup.IsOpen = false;
        PopupHint.Text = "";
        InlineHint.Text = "";
        InlineHint.Visibility = Visibility.Collapsed;
    }
}
