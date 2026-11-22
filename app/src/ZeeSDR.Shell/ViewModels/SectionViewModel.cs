// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>One collapsible section of the settings panel (Radio, Source, …, or one per unknown owner).</summary>
public sealed class SectionViewModel : ObservableObject
{
    private bool isShown;
    private readonly string title;
    private bool isExpanded;

    public SectionViewModel(string id, string title, string glyph)
    {
        Id = id ?? throw new ArgumentNullException(nameof(id));
        this.title = title ?? throw new ArgumentNullException(nameof(title));
        Glyph = glyph ?? throw new ArgumentNullException(nameof(glyph));
    }

    /// <summary>The section id (<see cref="SectionIds"/>).</summary>
    public string Id { get; }

    /// <summary>The section's name as shown: English, or the pseudo-locale's version of it (5a P10).</summary>
    public string Title => HelpResolver.Display(title, HelpPack.Current);

    /// <summary>A Segoe Fluent Icons code point.</summary>
    public string Glyph { get; }

    public ObservableCollection<SettingGroupViewModel> Groups { get; } = [];

    /// <summary>True while at least one of its settings is shown (the Bookmarks section is always shown).</summary>
    public bool IsShown
    {
        get => isShown;
        set => SetProperty(ref isShown, value);
    }

    /// <summary>False at start (a header only); true once the user, or a feature acting for them, opens it. Never saved.</summary>
    public bool IsExpanded
    {
        get => isExpanded;
        set => SetProperty(ref isExpanded, value);
    }

    /// <summary>The glyph of a section id: radio <c>U+E704</c>, source <c>U+E88E</c>, audio <c>U+E767</c>, display <c>U+E7F4</c>, bookmarks <c>U+E8A4</c>, general <c>U+E713</c>, owner sections <c>U+E74C</c>.</summary>
    public static string GlyphOf(string sectionId) => sectionId switch
    {
        SectionIds.Radio => "\uE704",
        SectionIds.Source => "\uE88E",
        SectionIds.Audio => "\uE767",
        SectionIds.Display => "\uE7F4",
        SectionIds.Bookmarks => "\uE8A4",
        SectionIds.Recorder => "\uE7C8",
        SectionIds.Connections => "\uE968",
        SectionIds.Decoders => "\uE9D9",
        SectionIds.Satellites => "\uE774",
        SectionIds.Signals => "\uE774",
        SectionIds.General => "\uE713",
        _ => "\uE74C",
    };
}
