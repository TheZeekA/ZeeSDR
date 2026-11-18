// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.ViewModels;

/// <summary>One choice of a Choice or Segmented setting: the value sent to the owner, its label and its help text.</summary>
public sealed record OptionViewModel(string Value, string Label, string Help)
{
    /// <summary>The label: what a list shows and a screen reader reads for an item without a template.</summary>
    public override string ToString() => Label;
}
