// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using Microsoft.UI;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Windows.System;
using ZeeSDR.Shell.Help;
using Windows.UI;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Text;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Controls;

/// <summary>
/// The setting control templates (merged into the application's resources) and their helpers: the x:Bind functions and
/// the handlers that send the user's changes to the <see cref="SettingViewModel"/>. UI thread only.
/// </summary>
public sealed partial class SettingTemplates : ResourceDictionary
{
    /// <summary>The longest path a File row shows in full while not editing.</summary>
    public const int PathDisplayLength = 44;

    /// <summary>A Frequency row's Up/Down step when its descriptor has none (1 kHz).</summary>
    public const double DefaultFrequencyStep = 1000;

    /// <summary>Room left beside a fitted path (px): the caret and rounding.</summary>
    private const double PathFitSlack = 4;

    /// <summary>Measures path text for <see cref="FitPath"/> (UI thread only).</summary>
    private static TextBlock? measurer;

    public SettingTemplates()
    {
        InitializeComponent();
    }

    /// <summary>A Number box's placeholder: its range (<c>1–1000000000</c>), or nothing without one.</summary>
    public static string RangeText(double min, double max) =>
        double.IsFinite(min) && double.IsFinite(max) && min < max
            ? min.ToString("0.#########", CultureInfo.InvariantCulture).Replace('.', UiFormat.DecimalSeparator) + "–" + max.ToString("0.#########", CultureInfo.InvariantCulture).Replace('.', UiFormat.DecimalSeparator)
            : "";

    /// <summary>Visible when <paramref name="text"/> is empty (or, with <paramref name="whenText"/>, when it is not).</summary>
    public static Visibility WhenEmpty(string? text, bool whenText) =>
        string.IsNullOrEmpty(text) != whenText ? Visibility.Visible : Visibility.Collapsed;

    /// <summary>
    /// Segments side by side, two to a row at most (three or four labels do not fit the 320 DIP panel in one row), and one to a
    /// row at large text.
    /// </summary>
    public static int Columns(IReadOnlyList<OptionViewModel>? options) =>
        Services.TextScale.IsLarge ? 1 : Math.Clamp(options?.Count ?? 1, 1, 2);

    /// <summary>A Frequency row's Up/Down step: the descriptor's step, else 1 kHz.</summary>
    public static double FrequencyStep(SettingDescriptor? d) => d is { Step: > 0 } ? d.Step : DefaultFrequencyStep;

    public static string BrowseName(string? label) =>
        label is null ? Localization.S.Text(HelpKeys.SettingsBrowseForFile) : Localization.S.Fill(HelpKeys.SettingsBrowseFor, ("label", label));

    public static object? NullIfEmpty(string? text) => string.IsNullOrEmpty(text) ? null : text;

    /// <summary>A long path with its middle replaced by "…", keeping the drive and the file name (before the box has a width).</summary>
    public static string TrimMiddle(string? path) => PathText.TrimMiddle(path, PathDisplayLength);

    /// <summary>
    /// The path a File box shows while it is not being edited: trimmed in the middle just enough to fit the box's text
    /// area, so it is never also clipped at the end. The full path is the box's tooltip and what an edit starts from.
    /// </summary>
    public static string FitPath(TextBox box, string? path)
    {
        ArgumentNullException.ThrowIfNull(box);
        double available = PathArea(box);
        return available > 0
            ? PathText.Fit(path, available, s => TextWidth(box, s))
            : TrimMiddle(path); // not laid out yet: its SizeChanged fits it
    }

    /// <summary>The width a File box has for its text (px), less a little room for the caret.</summary>
    internal static double PathArea(TextBox box) =>
        box.ActualWidth - box.Padding.Left - box.Padding.Right - box.BorderThickness.Left - box.BorderThickness.Right - PathFitSlack;

    /// <summary>How wide <paramref name="text"/> is in <paramref name="box"/>'s font (px).</summary>
    internal static double TextWidth(TextBox box, string text)
    {
        measurer ??= new TextBlock();
        measurer.FontFamily = box.FontFamily;
        measurer.FontSize = box.FontSize;
        measurer.FontWeight = box.FontWeight;
        measurer.FontStyle = box.FontStyle;
        measurer.FontStretch = box.FontStretch;
        measurer.Text = text;
        measurer.Measure(new Windows.Foundation.Size(double.PositiveInfinity, double.PositiveInfinity));
        return measurer.DesiredSize.Width;
    }

    /// <summary>A colour swatch for <c>#RRGGBB</c> or <c>#RRGGBBAA</c> (transparent when unreadable).</summary>
    public static Brush Swatch(string? hex) => new SolidColorBrush(ParseColor(hex) ?? Colors.Transparent);

    /// <summary>Reads <c>#RRGGBB</c> or <c>#RRGGBBAA</c>; null otherwise.</summary>
    public static Color? ParseColor(string? hex)
    {
        if (hex is null || hex.Length is not (7 or 9) || hex[0] != '#'
            || !uint.TryParse(hex.AsSpan(1), NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out uint v))
        {
            return null;
        }

        return hex.Length == 7
            ? Color.FromArgb(0xFF, (byte)(v >> 16), (byte)(v >> 8), (byte)v)
            : Color.FromArgb((byte)v, (byte)(v >> 24), (byte)(v >> 16), (byte)(v >> 8));
    }

    /// <summary>Writes <c>#RRGGBB</c>, or <c>#RRGGBBAA</c> with <paramref name="alpha"/>.</summary>
    public static string FormatColor(Color c, bool alpha) =>
        alpha
            ? string.Create(CultureInfo.InvariantCulture, $"#{c.R:X2}{c.G:X2}{c.B:X2}{c.A:X2}")
            : string.Create(CultureInfo.InvariantCulture, $"#{c.R:X2}{c.G:X2}{c.B:X2}");

    private static SettingViewModel? Vm(object sender) => (sender as FrameworkElement)?.DataContext as SettingViewModel;

    /// <summary>
    /// Sends a change and has the row show the view-model's value afterwards (it may have snapped back). Only a control
    /// that may be reporting the user's edit sends (<see cref="SettingRow.AcceptsInput"/>): a control being created or
    /// re-templated, or one its row is writing into, never does.
    /// </summary>
    private static void Push(object sender, Action<SettingViewModel> change)
    {
        if (!SettingRow.AcceptsInput(sender) || Vm(sender) is not { } vm)
        {
            return;
        }

        change(vm);
        SettingRow.Of(sender as DependencyObject)?.ScheduleResync(force: false);
    }

    // XAML hooks these handlers up on this dictionary instance, so they stay instance methods.
#pragma warning disable CA1822

    /// <summary>
    /// A row's control has loaded: its row writes the setting's value into it, which also lets it send the user's edits.
    /// A number box of a setting measured in Hz reads as a frequency (<see cref="HzNumberFormatter"/>).
    /// </summary>
    private void OnControlLoaded(object sender, RoutedEventArgs e)
    {
        if (sender is NumberBox box && Vm(sender) is { } vm && box.NumberFormatter is not IReadBackFormatter)
        {
            // Hz boxes read as frequencies; every other number box shows and reads the user's decimal separator (5a P7).
            box.NumberFormatter = ValueText.IsHz(vm.Descriptor)
                ? HzNumberFormatter.Instance
                : new CultureNumberFormatter(vm.Descriptor.Type == SettingType.Int ? 0 : ValueText.Decimals(vm.Descriptor));
        }

        SettingRow.Of(sender as DependencyObject)?.ScheduleResync(force: false);
    }

    private void OnToggled(object sender, RoutedEventArgs e) =>
        Push(sender, vm =>
        {
            bool on = ((ToggleSwitch)sender).IsOn;
            if (vm.BoolValue != on)
            {
                vm.BoolValue = on;
            }
        });

    private void OnNumberChanged(NumberBox sender, NumberBoxValueChangedEventArgs args) =>
        Push(sender, vm =>
        {
            double v = sender.Value;

            // The box re-reads its own text when it loses focus. A Hz box shows 3 decimals of the unit, so a value like
            // 1 000 500 Hz reads back as 1 001 000 although the user typed nothing (P21). Only the text tells the two
            // apart: the unchanged display text is a read-back, while a typed "1001000" (other text, same number) is a
            // real edit and is sent.
            if (sender.NumberFormatter is IReadBackFormatter formatter && ReadBackGuard.IsReadBack(formatter, sender.Text, vm.NumberValue, v))
            {
                return;
            }

            if (!vm.NumberValue.Equals(v))
            {
                vm.NumberValue = v; // NaN (a cleared box) makes the view-model show the owner's value again
            }
        });

    private void OnSliderChanged(object sender, RangeBaseValueChangedEventArgs e) =>
        Push(sender, vm =>
        {
            var slider = (Slider)sender;

            // A slider being created never gets here (Push: it is not armed yet). Once armed, it can still move by itself,
            // not by the user, so nothing goes back to the owner (P21):
            // - it clamped the owner's value into its range (a narrowed range while focused, or a value set before its
            //   range was): the new value is exactly that clamp;
            // - unfocused, it snapped the owner's value onto its step grid (less than one step away).
            double v = vm.NumberValue;
            double clamped = Math.Clamp(v, slider.Minimum, Math.Max(slider.Minimum, slider.Maximum));
            if (clamped != v && e.NewValue == clamped)
            {
                return;
            }

            if (slider.FocusState == FocusState.Unfocused && Math.Abs(e.NewValue - v) < Math.Max(slider.StepFrequency, 1e-12))
            {
                return;
            }

            if (!vm.NumberValue.Equals(e.NewValue))
            {
                vm.NumberValue = e.NewValue;
            }
        });

    private void OnChoiceChanged(object sender, SelectionChangedEventArgs e) =>
        Push(sender, vm =>
        {
            if (((ComboBox)sender).SelectedItem is OptionViewModel o && !ReferenceEquals(o, vm.SelectedOption))
            {
                vm.SelectedOption = o;
            }
        });

    private void OnSegmentChanged(object sender, SelectionChangedEventArgs e) =>
        Push(sender, vm =>
        {
            int i = ((RadioButtons)sender).SelectedIndex;
            if (i >= 0 && i < vm.Options.Count && !ReferenceEquals(vm.Options[i], vm.SelectedOption))
            {
                vm.SelectedOption = vm.Options[i];
            }
        });

    private void OnFrequencyCommitted(FrequencyBox sender, double hz) =>
        Push(sender, vm => vm.FrequencyHz = hz);

    private void OnTextKeyDown(object sender, KeyRoutedEventArgs e)
    {
        var box = (TextBox)sender;
        if (e.Key == VirtualKey.Enter)
        {
            e.Handled = true;
            CommitText(box);
        }
        else if (e.Key == VirtualKey.Escape && Vm(sender) is { } vm)
        {
            e.Handled = true;
            box.Text = vm.TextValue;
            box.SelectAll();
        }
    }

    private void OnTextLostFocus(object sender, RoutedEventArgs e) => CommitText((TextBox)sender);

    /// <summary>A File row's path is fitted again to the box's new width while it is not being edited.</summary>
    private void OnFileSizeChanged(object sender, SizeChangedEventArgs e)
    {
        if (sender is TextBox { FocusState: FocusState.Unfocused } box && Vm(sender) is { } vm)
        {
            string text = FitPath(box, vm.TextValue);
            if (box.Text != text)
            {
                box.Text = text;
            }
        }
    }

    /// <summary>
    /// Whatever set the text of an unfocused File box (the template's one-time binding when a row is created or reused, a
    /// resync that measured a box not yet laid out at its final width), the path is fitted to the box as it is now, so a
    /// path trimmed for a wider box never stays clipped. Setting the fitted text raises this again, which then changes
    /// nothing.
    /// </summary>
    private void OnFileTextChanged(object sender, TextChangedEventArgs e)
    {
        if (sender is not TextBox { FocusState: FocusState.Unfocused } box)
        {
            return;
        }

        // Not now: the text may have been set while the panel is being laid out or its rows replaced, and measuring
        // (or setting the text) inside that fails. A low-priority turn later the layout has settled.
        box.DispatcherQueue?.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low, () =>
        {
            if (Services.UiLifetime.IsClosed || !box.IsLoaded || box.FocusState != FocusState.Unfocused || Vm(box) is not { } vm || PathArea(box) <= 0)
            {
                return;
            }

            string text = FitPath(box, vm.TextValue);
            if (box.Text != text)
            {
                box.Text = text;
            }
        });
    }

    /// <summary>A File row shows the whole path while it is being edited.</summary>
    private void OnFileGotFocus(object sender, RoutedEventArgs e)
    {
        if (Vm(sender) is { } vm && sender is TextBox box && box.Text != vm.TextValue)
        {
            box.Text = vm.TextValue;
            box.SelectAll();
        }
    }

#pragma warning restore CA1822

    private static void CommitText(TextBox box)
    {
        if (!SettingRow.AcceptsInput(box) || Vm(box) is not { } vm)
        {
            return;
        }

        if (box.Text != vm.TextValue)
        {
            vm.TextValue = box.Text;
        }

        SettingRow.Of(box)?.ScheduleResync(force: true);
    }

#pragma warning disable CA1822 // XAML hooks these handlers up on this dictionary instance.
    private void OnColorOpening(object? sender, object e)
    {
        if (sender is Flyout { Content: ColorPicker picker, Target: FrameworkElement { DataContext: SettingViewModel vm } })
        {
            string hex = vm.TextValue;
            picker.IsAlphaEnabled = hex.Length == 9;
            picker.Color = ParseColor(hex) ?? Colors.White;
            picker.Tag = FormatColor(picker.Color, picker.IsAlphaEnabled); // what the picker showed when it opened
        }
    }

    /// <summary>
    /// Sends the picked colour only when the user changed it while the flyout was open (P21): an owner value the picker
    /// can't show exactly (empty, <c>#RGB</c>) opens as white or rounded, and merely closing must not send that.
    /// </summary>
    private void OnColorClosed(object? sender, object e)
    {
        if (sender is Flyout { Content: ColorPicker picker, Target: FrameworkElement { DataContext: SettingViewModel vm } target })
        {
            string hex = FormatColor(picker.Color, picker.IsAlphaEnabled);
            bool changed = picker.Tag is not string opened || !string.Equals(hex, opened, StringComparison.OrdinalIgnoreCase);
            picker.Tag = null;
            if (changed && !string.Equals(hex, vm.TextValue, StringComparison.OrdinalIgnoreCase))
            {
                vm.TextValue = hex;
                SettingRow.Of(target)?.ScheduleResync(force: false);
            }
        }
    }
#pragma warning restore CA1822
}
