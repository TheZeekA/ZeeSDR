// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.ObjectModel;
using System.Globalization;
using CommunityToolkit.Mvvm.ComponentModel;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Storage;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>A list as the Bookmarks section shows it: name, shown on the waterfall, colour and how many bookmarks.</summary>
public sealed record BookmarkListItem(string Name, bool Shown, string? Color, int Count);

/// <summary>The "Manage lists" dialog: rename, delete (after a confirmation naming the count), colour and show/hide. UI thread only.</summary>
public sealed class BookmarkListsViewModel : ObservableObject, IDisposable
{
    private readonly BookmarkStore store;
    private readonly HelpPack help;
    private string? error;

    public BookmarkListsViewModel(BookmarkStore store, HelpPack? help = null)
    {
        this.store = store ?? throw new ArgumentNullException(nameof(store));
        this.help = help ?? HelpPack.Embedded;
        Refresh();
        store.Changed += Refresh;
    }

    /// <summary>The brand colours a list can take: Signal cyan, violet, magenta, amber, green, white.</summary>
    public static IReadOnlyList<string> Colors { get; } = ["#22D3EE", "#8B5CF6", "#F472B6", "#F59E0B", "#22C55E", "#FFFFFF"];

    public ObservableCollection<BookmarkListItem> Lists { get; } = [];

    /// <summary>Why the last rename was refused, or null.</summary>
    public string? Error
    {
        get => error;
        private set => SetProperty(ref error, value);
    }

    public bool Rename(string from, string to)
    {
        if (string.IsNullOrWhiteSpace(to))
        {
            Error = help.Text(HelpKeys.StationListsRenameEmpty);
            return false;
        }

        BookmarkList? other = store.GetList(to);
        if (other is not null && !string.Equals(other.Name, store.GetList(from)?.Name, StringComparison.Ordinal))
        {
            Error = help.Text(HelpKeys.StationListsRenameTaken).Replace("{list}", other.Name, StringComparison.Ordinal);
            return false;
        }

        Error = null;
        return store.RenameList(from, to);
    }

    /// <summary>The question asked before <see cref="Delete"/>: "Delete the list ‘X’ and its 12 bookmarks?".</summary>
    public string DeleteConfirmation(string name)
    {
        BookmarkList? l = store.GetList(name);
        return help.Text(HelpKeys.StationListsDeleteConfirm)
            .Replace("{list}", l?.Name ?? name, StringComparison.Ordinal)
            .Replace("{bookmarks}", Count(help, l?.Bookmarks.Count ?? 0), StringComparison.Ordinal);
    }

    public bool Delete(string name) => store.DeleteList(name);

    public bool SetColor(string name, string? color) => store.SetListColor(name, color);

    public bool SetShown(string name, bool shown) => store.SetListShown(name, shown);

    public void Dispose() => store.Changed -= Refresh;

    /// <summary>"1 bookmark" or "12 bookmarks" from the help pack.</summary>
    internal static string Count(HelpPack help, int n) => n == 1
        ? help.Text(HelpKeys.BookmarksCountOne)
        : help.Text(HelpKeys.BookmarksCountMany).Replace("{n}", n.ToString(CultureInfo.InvariantCulture), StringComparison.Ordinal);

    /// <summary>"1 list" or "3 lists" from the help pack.</summary>
    internal static string ListCount(HelpPack help, int n) => n == 1
        ? help.Text(HelpKeys.BookmarksListsOne)
        : help.Text(HelpKeys.BookmarksListsMany).Replace("{n}", n.ToString(CultureInfo.InvariantCulture), StringComparison.Ordinal);

    internal static IReadOnlyList<BookmarkListItem> Items(BookmarkStore store) =>
        [.. store.Lists.Select(l => new BookmarkListItem(l.Name, l.Shown, l.Color, l.Bookmarks.Count))];

    internal static void Sync<T>(ObservableCollection<T> target, IReadOnlyList<T> now)
    {
        if (target.SequenceEqual(now))
        {
            return;
        }

        target.Clear();
        foreach (T x in now)
        {
            target.Add(x);
        }
    }

    private void Refresh() => Sync(Lists, Items(store));
}
