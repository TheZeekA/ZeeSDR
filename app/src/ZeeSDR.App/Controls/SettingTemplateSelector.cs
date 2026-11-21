// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Controls;

/// <summary>
/// Maps a <see cref="SettingViewModel"/>'s <see cref="SettingViewModel.Kind"/> to its control template (one per
/// <see cref="ControlKind"/>, in <c>SettingTemplates.xaml</c>). <see cref="ControlKind.Unsupported"/> maps to an empty
/// template. A selector is not asked again when the kind changes; <see cref="SettingRow"/> re-selects itself then.
/// UI thread only.
/// </summary>
public sealed partial class SettingTemplateSelector : DataTemplateSelector
{
    private static readonly Dictionary<ControlKind, int> Counts = [];

    /// <summary>How many times each kind's template was selected (for the self-test and debugging).</summary>
    public static IReadOnlyDictionary<ControlKind, int> LastSelections => Counts;

    public DataTemplate? Toggle { get; set; }

    public DataTemplate? Number { get; set; }

    public DataTemplate? Slider { get; set; }

    public DataTemplate? Percent { get; set; }

    public DataTemplate? Choice { get; set; }

    public DataTemplate? Segmented { get; set; }

    public DataTemplate? Frequency { get; set; }

    public DataTemplate? Text { get; set; }

    public DataTemplate? File { get; set; }

    public DataTemplate? Folder { get; set; }

    public DataTemplate? Action { get; set; }

    public DataTemplate? Color { get; set; }

    public DataTemplate? Readout { get; set; }

    public DataTemplate? Unsupported { get; set; }

    /// <summary>The template of <paramref name="kind"/> (the empty one for an unknown kind).</summary>
    public DataTemplate? Select(ControlKind kind)
    {
        Counts[kind] = Counts.GetValueOrDefault(kind) + 1;
        return kind switch
        {
            ControlKind.Toggle => Toggle,
            ControlKind.Number => Number,
            ControlKind.Slider => Slider,
            ControlKind.Percent => Percent,
            ControlKind.Choice => Choice,
            ControlKind.Segmented => Segmented,
            ControlKind.Frequency => Frequency,
            ControlKind.Text => Text,
            ControlKind.File => File,
            ControlKind.Folder => Folder,
            ControlKind.Action => Action,
            ControlKind.Color => Color,
            ControlKind.Readout => Readout,
            _ => Unsupported,
        };
    }

    protected override DataTemplate? SelectTemplateCore(object item) =>
        item is SettingViewModel vm ? Select(vm.Kind) : Unsupported;

    protected override DataTemplate? SelectTemplateCore(object item, DependencyObject container) => SelectTemplateCore(item);
}
