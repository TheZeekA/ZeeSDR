// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.ObjectModel;
using System.Text.Json;
using CommunityToolkit.Mvvm.Input;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Text;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>
/// The bookmark list in the side panel: the bookmarks of the shown lists, tune to one, add the current frequency,
/// remove one. The store saves every change; <see cref="MainViewModel"/> pushes the shown ones to the waterfall. UI thread only.
/// </summary>
public sealed class BookmarksViewModel : IDisposable
{
    private const string DefaultList = "General";

    private readonly BookmarkStore store;
    private readonly MainViewModel? owner;

    /// <param name="store">The bookmarks.</param>
    /// <param name="owner">The main view-model that tunes; null (tests, design time): the commands do nothing.</param>
    public BookmarksViewModel(BookmarkStore store, MainViewModel? owner)
    {
        this.store = store ?? throw new ArgumentNullException(nameof(store));
        this.owner = owner;
        TuneCommand = new AsyncRelayCommand<Bookmark>(TuneAsync);
        AddCurrentCommand = new RelayCommand(AddCurrent);
        RemoveCommand = new RelayCommand<Bookmark>(Remove);
        Refresh();
        store.Changed += Refresh;
    }

    /// <summary>The bookmarks of the shown lists, in list order.</summary>
    public ObservableCollection<Bookmark> Items { get; } = [];

    /// <summary>
    /// Every bookmark, in list order, including the lists hidden on the waterfall: the side panel's Bookmarks section shows
    /// these, so a bookmark never becomes unreachable (at most <see cref="BookmarkStore.MaxShown"/>).
    /// </summary>
    public ObservableCollection<Bookmark> All { get; } = [];

    /// <summary>Tunes to the bookmark, then sets its mode and bandwidth (when it has them) on the selected VFO's radio.</summary>
    public IAsyncRelayCommand<Bookmark> TuneCommand { get; }

    /// <summary>Bookmarks the tuned frequency, named after it and the mode (<c>100.3 MHz WFM</c>).</summary>
    public IRelayCommand AddCurrentCommand { get; }

    public IRelayCommand<Bookmark> RemoveCommand { get; }

    public void Dispose() => store.Changed -= Refresh;

    private async Task TuneAsync(Bookmark? b)
    {
        if (b is null || owner is null)
        {
            return;
        }

        EngineResult r = await owner.TuneAsync(b.FrequencyHz).ConfigureAwait(true);
        if (!r.Ok)
        {
            owner.Status.PostMessage($"ZeeSDR couldn't tune to {b.Name}: {owner.TuneFailureText(r)}", StatusPriority.Warning, TimeSpan.FromSeconds(8));
            return;
        }

        // The mode first: switching it resets the bandwidth to the mode's default.
        if (b.Mode is { Length: > 0 } m)
        {
            Report(b, await owner.SetVfoSettingAsync("mode", MainViewModel.JsonString(m)).ConfigureAwait(true));
        }

        if (b.BandwidthHz is { } bw && double.IsFinite(bw) && bw > 0)
        {
            Report(b, await owner.SetVfoSettingAsync("bandwidth", MainViewModel.JsonNumber(bw)).ConfigureAwait(true));
        }
    }

    private void Report(Bookmark b, EngineResult r)
    {
        if (!r.Ok)
        {
            owner?.Status.PostMessage($"ZeeSDR couldn't fully apply {b.Name}: {r.Message}", StatusPriority.Info, TimeSpan.FromSeconds(8));
        }
    }

    private void AddCurrent()
    {
        if (owner is null)
        {
            return;
        }

        double hz = owner.TunedHz;
        JsonElement modeValue = owner.Mode?.EngineValue ?? default;
        string? mode = modeValue.ValueKind == JsonValueKind.String ? modeValue.GetString() : null;
        string name = FrequencyText.Short(hz) + (string.IsNullOrEmpty(mode) ? "" : " " + mode);
        double? bw = owner.SelectedVfo?.BandwidthHz is { } b && b > 0 ? b : null;
        store.Add(new Bookmark(name, hz, bw, mode, DefaultList));
    }

    private void Remove(Bookmark? b)
    {
        if (b is not null)
        {
            store.Remove(b);
        }
    }

    private void Refresh()
    {
        Sync(Items, store.Shown);
        Sync(All, [.. store.Lists.SelectMany(l => l.Bookmarks).Take(BookmarkStore.MaxShown)]);
    }

    private static void Sync(ObservableCollection<Bookmark> target, IReadOnlyList<Bookmark> now)
    {
        if (target.SequenceEqual(now))
        {
            return;
        }

        target.Clear();
        foreach (Bookmark b in now)
        {
            target.Add(b);
        }
    }
}
