// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>
/// A group of settings inside a section, headed by <see cref="Title"/>. An empty title means no header (a group named
/// like its section, for example "Radio" in Radio).
/// </summary>
public sealed class SettingGroupViewModel : ObservableObject
{
    private bool isShown;

    public SettingGroupViewModel(string title)
    {
        Title = title ?? throw new ArgumentNullException(nameof(title));
    }

    public string Title { get; }

    public ObservableCollection<SettingViewModel> Settings { get; } = [];

    /// <summary>True while at least one of its settings is shown.</summary>
    public bool IsShown
    {
        get => isShown;
        set => SetProperty(ref isShown, value);
    }
}
