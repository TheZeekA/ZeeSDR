// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Engine;

namespace ZeeSDR.Shell.Waterfall;

/// <summary>
/// The <see cref="IWaterfall"/> the view-models hold (P23). The real renderer exists only once its
/// <c>SwapChainPanel</c> is loaded, so until <see cref="Attach"/> this proxy remembers the latest display settings,
/// bookmarks and band plan, and every palette (persisted ones from <see cref="AddPersistedPalette"/> and every accepted
/// <see cref="ImportPalette"/>). <see cref="Attach"/> replays them: palettes in order first, then display, bookmarks
/// and band plan; after that every call is forwarded. While detached, <see cref="PaletteNames"/> is the 7 built-ins
/// followed by the stored palettes' names, <see cref="SnapshotAsync"/> returns <see cref="EngineStatus.Unavailable"/>
/// and <see cref="ResetView"/> does nothing. UI thread only.
/// </summary>
public sealed class DeferredWaterfall : IWaterfall
{
    /// <summary>The renderer's built-in palettes, in index order (<c>zsr_palette_names</c>).</summary>
    public static readonly IReadOnlyList<string> BuiltInPalettes = ["Aurora", "Ember", "Ocean", "Viridis", "Turbo", "Grayscale", "Cividis"];

    /// <summary>The renderer's palette cap: at most 32 imported palettes of at most 4 MiB each.</summary>
    private const int MaxPalettes = 32;
    private const int MaxPaletteBytes = 4 * 1024 * 1024;

    private readonly List<(string Json, string Name)> palettes = [];
    private IWaterfall? real;
    private DisplaySettings? display;
    private string? displayPalette; // the name behind display.Palette when it was applied
    private IReadOnlyList<WaterfallBookmark>? bookmarks;
    private string? bandPlan;
    private bool bandPlanSet;
    private readonly Dictionary<string, string> vfoLabels = new(StringComparer.Ordinal);
    private bool? wheelZoom;
    private double? wheelStep;
    private bool? animateViews;

    public bool IsAttached => real is not null;

    /// <summary>
    /// Raised by <see cref="Attach"/> once per remembered palette the renderer refused (its JSON), after it was forgotten.
    /// The app marks the palette's file bad so it is not loaded again. A handler that throws is ignored.
    /// </summary>
    public event Action<string>? PaletteRefused;

    public IReadOnlyList<string> PaletteNames =>
        real?.PaletteNames ?? [.. BuiltInPalettes, .. palettes.Select(p => p.Name)];

    /// <summary>Starts forwarding to <paramref name="target"/> after replaying the remembered state into it.</summary>
    public void Attach(IWaterfall target)
    {
        ArgumentNullException.ThrowIfNull(target);
        real = null;

        // A palette the renderer refuses (bad stops, a damaged file in the palettes folder) is forgotten, so the
        // names listed afterwards are the renderer's own and later palettes' indices shift down with it.
        var refused = new List<string>();
        palettes.RemoveAll(p =>
        {
            if (target.ImportPalette(p.Json) >= 0)
            {
                return false;
            }

            refused.Add(p.Json);
            return true;
        });

        if (display is not null)
        {
            // The display's palette index was computed against the names in force when it was applied. Follow the
            // name to its index here; a palette that is gone falls back to the first, so the renderer never gets an
            // index it doesn't have (which would make it refuse every display setting at once).
            IReadOnlyList<string> names = target.PaletteNames;
            int index = displayPalette is null
                ? (display.Palette >= 0 && display.Palette < names.Count ? display.Palette : -1) // applied before its palette was known
                : IndexOf(names, displayPalette);
            display = display with { Palette = index < 0 ? 0 : index };
            target.ApplyDisplay(display);
        }

        if (bookmarks is not null)
        {
            target.SetBookmarks(bookmarks);
        }

        if (bandPlanSet)
        {
            target.SetBandPlan(bandPlan);
        }

        foreach (KeyValuePair<string, string> kv in vfoLabels)
        {
            target.SetVfoLabel(kv.Key, kv.Value);
        }

        if (animateViews is { } animate)
        {
            target.SetAnimateViews(animate);
        }

        if (wheelZoom is { } zoom)
        {
            target.SetWheelZoom(zoom);
        }

        if (wheelStep is { } step)
        {
            target.SetWheelStep(step);
        }

        real = target;

        foreach (string json in refused)
        {
            foreach (Action<string> h in PaletteRefused?.GetInvocationList().Cast<Action<string>>() ?? [])
            {
                try
                {
                    h(json);
                }
#pragma warning disable CA1031 // A failing handler must not break the attach (the renderer is already in use).
                catch (Exception)
#pragma warning restore CA1031
                {
                }
            }
        }
    }

    /// <summary>Stops forwarding (call before the real renderer is disposed). The remembered state is kept for the next attach.</summary>
    public void Detach() => real = null;

    /// <summary>Remembers a palette loaded from the palettes folder at startup; it is imported on every attach.</summary>
    public void AddPersistedPalette(string json)
    {
        if (NameOf(json) is not { } name || palettes.Count >= MaxPalettes)
        {
            return;
        }

        if (real is not null && real.ImportPalette(json) < 0)
        {
            return;
        }

        palettes.Add((json, name));
    }

    public void ApplyDisplay(DisplaySettings s)
    {
        ArgumentNullException.ThrowIfNull(s);
        IReadOnlyList<string> names = PaletteNames;
        display = s;
        displayPalette = s.Palette >= 0 && s.Palette < names.Count ? names[s.Palette] : null;
        real?.ApplyDisplay(s);
    }

    private static int IndexOf(IReadOnlyList<string> names, string name)
    {
        for (int i = 0; i < names.Count; i++)
        {
            if (string.Equals(names[i], name, StringComparison.Ordinal))
            {
                return i;
            }
        }

        return -1;
    }

    public void SetBookmarks(IReadOnlyList<WaterfallBookmark> shown)
    {
        ArgumentNullException.ThrowIfNull(shown);
        bookmarks = shown.ToArray();
        real?.SetBookmarks(bookmarks);
    }

    public void SetBandPlan(string? bandPlanJson)
    {
        bandPlan = bandPlanJson;
        bandPlanSet = true;
        real?.SetBandPlan(bandPlanJson);
    }

    /// <summary>Attached: the renderer's answer, remembered when accepted. Detached: the index it will have, or -1 for JSON without a name.</summary>
    public int ImportPalette(string json)
    {
        if (NameOf(json) is not { } name || palettes.Count >= MaxPalettes)
        {
            return -1;
        }

        if (real is not null)
        {
            int index = real.ImportPalette(json);
            if (index >= 0)
            {
                palettes.Add((json, name));
            }

            return index;
        }

        palettes.Add((json, name));
        return BuiltInPalettes.Count + palettes.Count - 1;
    }

    public Task<EngineResult> SnapshotAsync(string pngPath) =>
        real?.SnapshotAsync(pngPath) ?? Task.FromResult(new EngineResult(EngineStatus.Unavailable, "The waterfall isn't showing yet."));

    public void ResetView() => real?.ResetView();

    public void SetVfoLabel(string vfo, string? label)
    {
        ArgumentNullException.ThrowIfNull(vfo);
        if (label is null)
        {
            vfoLabels.Remove(vfo);
        }
        else
        {
            vfoLabels[vfo] = label;
        }

        real?.SetVfoLabel(vfo, label);
    }

    public void SetAnimateViews(bool animate)
    {
        animateViews = animate;
        real?.SetAnimateViews(animate);
    }

    public void SetWheelZoom(bool zoom)
    {
        wheelZoom = zoom;
        real?.SetWheelZoom(zoom);
    }

    public void SetWheelStep(double stepHz)
    {
        wheelStep = stepHz;
        real?.SetWheelStep(stepHz);
    }

    /// <summary>The palette's <c>"name"</c>, or null when the JSON is too large, malformed or has none.</summary>
    private static string? NameOf(string? json)
    {
        if (json is null || json.Length > MaxPaletteBytes)
        {
            return null;
        }

        try
        {
            using var doc = JsonDocument.Parse(json, new JsonDocumentOptions { MaxDepth = 64 });
            return doc.RootElement.ValueKind == JsonValueKind.Object && doc.RootElement.TryGetProperty("name", out JsonElement n) &&
                n.ValueKind == JsonValueKind.String && n.GetString() is { Length: > 0 } name ? name : null;
        }
        catch (JsonException)
        {
            return null;
        }
    }
}
