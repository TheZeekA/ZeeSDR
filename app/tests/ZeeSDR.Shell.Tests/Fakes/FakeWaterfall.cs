// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.Tests.Fakes;

/// <summary>
/// An <see cref="IWaterfall"/> that records every call. <see cref="PaletteNames"/> starts as the 7 built-ins; an
/// imported palette with a <c>"name"</c> is appended (and gets the next index), anything else is refused with -1.
/// </summary>
internal sealed class FakeWaterfall : IWaterfall
{
    public static readonly string[] BuiltIns = ["Aurora", "Ember", "Ocean", "Viridis", "Turbo", "Grayscale", "Cividis"];

    private readonly List<string> names = [.. BuiltIns];

    /// <summary>Every call, in order: <c>ApplyDisplay</c>, <c>SetBookmarks(n)</c>, <c>SetBandPlan(json|null)</c>, <c>ImportPalette(json)</c>, <c>SnapshotAsync(path)</c>, <c>ResetView</c>.</summary>
    public List<string> Calls { get; } = [];

    /// <summary>Palette names this renderer refuses to import (a palette with bad stops, for example).</summary>
    public HashSet<string> Refuse { get; } = new(StringComparer.Ordinal);

    public List<DisplaySettings> Displays { get; } = [];

    public List<IReadOnlyList<WaterfallBookmark>> BookmarkSets { get; } = [];

    public List<string?> BandPlans { get; } = [];

    public IReadOnlyList<string> PaletteNames => names.ToArray();

    public void ApplyDisplay(DisplaySettings s)
    {
        Calls.Add("ApplyDisplay");
        Displays.Add(s);
    }

    public void SetBookmarks(IReadOnlyList<WaterfallBookmark> shown)
    {
        Calls.Add($"SetBookmarks({shown.Count})");
        BookmarkSets.Add(shown.ToArray());
    }

    public void SetBandPlan(string? bandPlanJson)
    {
        Calls.Add($"SetBandPlan({bandPlanJson ?? "null"})");
        BandPlans.Add(bandPlanJson);
    }

    public int ImportPalette(string json)
    {
        Calls.Add($"ImportPalette({json})");
        try
        {
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.ValueKind == JsonValueKind.Object && doc.RootElement.TryGetProperty("name", out JsonElement n) &&
                n.ValueKind == JsonValueKind.String && !Refuse.Contains(n.GetString()!))
            {
                names.Add(n.GetString()!);
                return names.Count - 1;
            }
        }
        catch (JsonException)
        {
        }

        return -1;
    }

    public Task<EngineResult> SnapshotAsync(string pngPath)
    {
        Calls.Add($"SnapshotAsync({pngPath})");
        return Task.FromResult(EngineResult.Success);
    }

    public void ResetView()
    {
        Calls.Add("ResetView");
        ResetViewAnimated.Add(AnimateViews);
    }

    /// <summary>Whether each <c>ResetView</c> would glide (the state of <see cref="AnimateViews"/> at the time).</summary>
    public List<bool> ResetViewAnimated { get; } = [];

    public bool AnimateViews { get; private set; } = true;

    public void SetAnimateViews(bool animate)
    {
        Calls.Add($"SetAnimateViews({animate})");
        AnimateViews = animate;
    }

    public bool WheelZoom { get; private set; }

    public double WheelStep { get; private set; }

    public void SetWheelStep(double stepHz)
    {
        Calls.Add($"SetWheelStep({stepHz})");
        WheelStep = stepHz;
    }

    public void SetWheelZoom(bool zoom)
    {
        Calls.Add($"SetWheelZoom({zoom})");
        WheelZoom = zoom;
    }

    public Dictionary<string, string> VfoLabels { get; } = new(StringComparer.Ordinal);

    public void SetVfoLabel(string vfo, string? label)
    {
        Calls.Add($"SetVfoLabel({vfo}, {label ?? "null"})");
        if (label is null)
        {
            VfoLabels.Remove(vfo);
        }
        else
        {
            VfoLabels[vfo] = label;
        }
    }
}
