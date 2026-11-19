// SPDX-License-Identifier: GPL-3.0-or-later
using CommunityToolkit.Mvvm.ComponentModel;
using ZeeSDR.Shell.Bookmarks;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>
/// The Add/Edit bookmark dialog. Typed text is checked as it changes (<see cref="Error"/>, <see cref="CanSave"/>);
/// <see cref="Save"/> builds the bookmark and hands it to the commit callback (the store), which may still refuse it as
/// a duplicate. A list name nobody has yet creates that list. UI thread only.
/// </summary>
public sealed partial class BookmarkEditorViewModel : ObservableObject
{
    private readonly Func<Bookmark?, Bookmark, bool>? commit;
    private readonly HelpPack help;
    private readonly string defaultList;

    private string name;
    private string frequencyText;
    private string mode;
    private string bandwidthText;
    private string list;
    private string notes;
    private string? error;
    private bool refused;

    /// <param name="existing">The bookmark being edited; null for a new one.</param>
    /// <param name="listNames">The lists to pick from.</param>
    /// <param name="defaultList">The list used when none is typed.</param>
    /// <param name="commit">Applies (existing, saved) to the store; false when it refused (a duplicate). Null: just validate.</param>
    /// <param name="help">The shell copy; the embedded pack when null.</param>
    public BookmarkEditorViewModel(Bookmark? existing, IReadOnlyList<string> listNames, string defaultList,
        Func<Bookmark?, Bookmark, bool>? commit = null, HelpPack? help = null)
    {
        ArgumentNullException.ThrowIfNull(listNames);
        Existing = existing;
        ListNames = listNames;
        this.defaultList = string.IsNullOrWhiteSpace(defaultList) ? "General" : defaultList;
        this.commit = commit;
        this.help = help ?? HelpPack.Embedded;
        name = existing?.Name ?? "";
        frequencyText = existing is null ? "" : Text.FrequencyText.Short(existing.FrequencyHz);
        mode = existing?.Mode ?? "";
        bandwidthText = existing?.BandwidthHz is { } bw ? Text.FrequencyText.Short(bw) : "";
        list = existing?.List ?? this.defaultList;
        notes = existing?.Notes ?? "";
        Validate();
    }

    /// <summary>The bookmark being edited, or null when adding.</summary>
    public Bookmark? Existing { get; }

    public IReadOnlyList<string> ListNames { get; }

    /// <summary>The mode choices: <c>""</c> keeps the radio's mode, then the eight modes.</summary>
    public IReadOnlyList<string> ModeChoices { get; } = ["", "WFM", "NFM", "AM", "DSB", "USB", "LSB", "CW", "RAW"];

    public string Name
    {
        get => name;
        set => Set(ref name, value);
    }

    public string FrequencyText
    {
        get => frequencyText;
        set => Set(ref frequencyText, value);
    }

    public string Mode
    {
        get => mode;
        set => Set(ref mode, value);
    }

    public string BandwidthText
    {
        get => bandwidthText;
        set => Set(ref bandwidthText, value);
    }

    public string List
    {
        get => list;
        set => Set(ref list, value);
    }

    public string Notes
    {
        get => notes;
        set => Set(ref notes, value);
    }

    /// <summary>The first problem with what is typed, in one plain sentence, or null.</summary>
    public string? Error
    {
        get => error;
        private set => SetProperty(ref error, value);
    }

    public bool CanSave => Build() is not null;

    /// <summary>Builds the bookmark and commits it. Null (with <see cref="Error"/> set) when invalid or refused.</summary>
    public Bookmark? Save()
    {
        Bookmark? b = Build();
        if (b is null)
        {
            Validate();
            return null;
        }

        if (commit is not null && !commit(Existing, b))
        {
            refused = true;
            Validate();
            return null;
        }

        return b;
    }

    private void Set(ref string field, string? value, [System.Runtime.CompilerServices.CallerMemberName] string? prop = null)
    {
        if (SetProperty(ref field, value ?? "", prop))
        {
            refused = false;
            Validate();
            OnPropertyChanged(nameof(CanSave));
        }
    }

    private void Validate() => Error = Problem();

    private string? Problem()
    {
        if (string.IsNullOrWhiteSpace(name))
        {
            return help.Text(HelpKeys.BookmarksEditNameEmpty);
        }

        if (!Text.FrequencyText.TryParse(frequencyText.Trim(), out double hz) || hz <= 0)
        {
            return help.Text(HelpKeys.BookmarksEditBadFrequency);
        }

        if (bandwidthText.Trim().Length > 0 && !(Text.FrequencyText.TryParseHz(bandwidthText.Trim(), out double bw) && bw > 0))
        {
            return help.Text(HelpKeys.BookmarksEditBadBandwidth);
        }

        return refused ? help.Text(HelpKeys.BookmarksEditDuplicate) : null;
    }

    private Bookmark? Build()
    {
        if (string.IsNullOrWhiteSpace(name) || !Text.FrequencyText.TryParse(frequencyText.Trim(), out double hz) || hz <= 0)
        {
            return null;
        }

        double? bw = null;
        if (bandwidthText.Trim().Length > 0)
        {
            if (!Text.FrequencyText.TryParseHz(bandwidthText.Trim(), out double b) || b <= 0)
            {
                return null;
            }

            bw = b;
        }

        string target = string.IsNullOrWhiteSpace(list) ? defaultList : list.Trim();
        string? n = string.IsNullOrWhiteSpace(notes) ? null : notes.Trim();
        return new Bookmark(name.Trim(), hz, bw, RadioModes.Normalize(mode), target, n);
    }
}
