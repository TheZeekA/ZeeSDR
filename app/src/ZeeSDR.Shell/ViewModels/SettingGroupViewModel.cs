// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.ObjectModel;
using System.Collections.Specialized;
using CommunityToolkit.Mvvm.ComponentModel;
using ZeeSDR.Shell.Help;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>
/// A group of settings inside a section, named by <see cref="Title"/> and headed by <see cref="Header"/>. An empty title
/// means no header (a group named like its section, for example "Radio" in Radio).
/// </summary>
public sealed class SettingGroupViewModel : ObservableObject
{
    private bool isShown;
    private string header;

    public SettingGroupViewModel(string title)
    {
        Title = title ?? throw new ArgumentNullException(nameof(title));
        header = title;
        Settings.CollectionChanged += OnSettingsChanged;
    }

    /// <summary>The group's name (it identifies the group within its section).</summary>
    public string Title { get; }

    /// <summary>
    /// The heading shown above the group: <see cref="Title"/>, or nothing when the group is named like its first setting
    /// (a "Squelch" group led by a toggle labelled "Squelch" would say it twice).
    /// </summary>
    public string Header
    {
        get => HelpResolver.Display(header, HelpPack.Current);
        private set => SetProperty(ref header, value);
    }

    public ObservableCollection<SettingViewModel> Settings { get; } = [];

    /// <summary>True while at least one of its settings is shown.</summary>
    public bool IsShown
    {
        get => isShown;
        set => SetProperty(ref isShown, value);
    }

    private void OnSettingsChanged(object? sender, NotifyCollectionChangedEventArgs e) =>
        Header = Settings.Count > 0 && string.Equals(Settings[0].Label, Title, StringComparison.OrdinalIgnoreCase) ? "" : Title;
}
