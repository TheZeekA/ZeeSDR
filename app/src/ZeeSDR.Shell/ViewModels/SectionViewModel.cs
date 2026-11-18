// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>One collapsible section of the settings panel (Radio, Source, …, or one per unknown owner).</summary>
public sealed class SectionViewModel : ObservableObject
{
    private bool isShown;
    private bool isExpanded = true;

    public SectionViewModel(string id, string title, string glyph)
    {
        Id = id ?? throw new ArgumentNullException(nameof(id));
        Title = title ?? throw new ArgumentNullException(nameof(title));
        Glyph = glyph ?? throw new ArgumentNullException(nameof(glyph));
    }

    /// <summary>The section id (<see cref="SectionIds"/>).</summary>
    public string Id { get; }

    public string Title { get; }

    /// <summary>A Segoe Fluent Icons code point.</summary>
    public string Glyph { get; }

    public ObservableCollection<SettingGroupViewModel> Groups { get; } = [];

    /// <summary>True while at least one of its settings is shown (the Bookmarks section is always shown).</summary>
    public bool IsShown
    {
        get => isShown;
        set => SetProperty(ref isShown, value);
    }

    public bool IsExpanded
    {
        get => isExpanded;
        set => SetProperty(ref isExpanded, value);
    }

    /// <summary>The glyph of a section id: radio <c></c>, source <c></c>, audio <c></c>, display <c></c>, bookmarks <c></c>, general <c></c>, owner sections <c></c>.</summary>
    public static string GlyphOf(string sectionId) => sectionId switch
    {
        SectionIds.Radio => "",
        SectionIds.Source => "",
        SectionIds.Audio => "",
        SectionIds.Display => "",
        SectionIds.Bookmarks => "",
        SectionIds.General => "",
        _ => "",
    };
}
