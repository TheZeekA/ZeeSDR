// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;
using ZeeSDR.Shell.Palette;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>The command palette's state: the query, the results, the selected row and whether it is open. UI thread only.</summary>
public sealed class PaletteViewModel : ObservableObject
{
    private readonly PaletteProvider provider;
    private string query = "";
    private int selectedIndex = -1;
    private bool isOpen;

    public PaletteViewModel(PaletteProvider p)
    {
        provider = p ?? throw new ArgumentNullException(nameof(p));
    }

    /// <summary>What the user typed. Setting it searches at once.</summary>
    public string Query
    {
        get => query;
        set
        {
            if (SetProperty(ref query, value ?? ""))
            {
                Refresh();
            }
        }
    }

    public ObservableCollection<PaletteItem> Results { get; } = [];

    /// <summary>The highlighted row, or -1 when there are no results.</summary>
    public int SelectedIndex
    {
        get => selectedIndex;
        set => SetProperty(ref selectedIndex, Results.Count == 0 ? -1 : Math.Clamp(value, 0, Results.Count - 1));
    }

    public bool IsOpen
    {
        get => isOpen;
        private set => SetProperty(ref isOpen, value);
    }

    /// <summary>Opens the palette with an empty query (the actions and the recent choices).</summary>
    public void Open()
    {
        SetProperty(ref query, "", nameof(Query));
        Refresh();
        IsOpen = true;
    }

    public void Close()
    {
        IsOpen = false;
        Results.Clear();
        SetProperty(ref selectedIndex, -1, nameof(SelectedIndex));
    }

    /// <summary>Moves the highlight by <paramref name="delta"/>, wrapping at both ends.</summary>
    public void MoveSelection(int delta)
    {
        int n = Results.Count;
        if (n == 0)
        {
            SelectedIndex = -1;
            return;
        }

        int next = (((selectedIndex + delta) % n) + n) % n;
        SetProperty(ref selectedIndex, next, nameof(SelectedIndex));
    }

    /// <summary>Closes the palette, then runs the highlighted item, so the palette never covers a revealed control.</summary>
    public async Task ExecuteSelectedAsync()
    {
        if (!isOpen)
        {
            return; // already chosen: a second Enter or click does nothing
        }

        PaletteItem? item = selectedIndex >= 0 && selectedIndex < Results.Count ? Results[selectedIndex] : null;
        Close();
        if (item is null)
        {
            return;
        }

        provider.Remember(item);
#pragma warning disable CA1031 // A failing command must not take the app down; it is logged.
        try
        {
            await item.Execute().ConfigureAwait(true);
        }
        catch (Exception e)
        {
            provider.Log?.Invoke($"palette: '{item.Title}' failed: {e.GetType().Name}: {e.Message}");
        }
#pragma warning restore CA1031
    }

    private void Refresh()
    {
        Results.Clear();
        foreach (PaletteItem i in provider.Search(query))
        {
            Results.Add(i);
        }

        SetProperty(ref selectedIndex, Results.Count > 0 ? 0 : -1, nameof(SelectedIndex));
    }
}
