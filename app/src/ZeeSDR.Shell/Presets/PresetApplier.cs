// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using System.Text.Json;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Palette;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Text;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Presets;

/// <summary>
/// Applies a preset to the selected radio (P6), in this order:
/// <list type="number">
/// <item>mode, then a wait (at most 2 s) until the catalog shows the new mode, so visibility has caught up (R17);</item>
/// <item>bandwidth, if visible for that mode;</item>
/// <item>step (<c>snapInterval</c>);</item>
/// <item>de-emphasis, if visible;</item>
/// <item>tune, only when the current frequency is outside the preset's ranges, so a station you're on survives;</item>
/// <item>band plan: the default <c>General</c> becomes the region's plan; any other choice, <c>None</c> included, is kept.</item>
/// </list>
/// Each setting is awaited; a failure stops the apply and nothing after it is sent. It never touches a source's settings.
/// UI thread only.
/// </summary>
public sealed class PresetApplier
{
    /// <summary>How long the apply waits for the new mode to reach the catalog.</summary>
    public static readonly TimeSpan ModeWait = TimeSpan.FromSeconds(2);

    /// <summary>How long the apply waits for a pending source switch.</summary>
    public static readonly TimeSpan SwitchWait = TimeSpan.FromSeconds(10);

    private const string DefaultBandPlan = "General";

    private readonly IEngineClient engine;
    private readonly MainViewModel main;
    private readonly SettingsCatalog catalog;
    private readonly ISettingBackend display;
    private readonly BandPlanCatalog bands;
    private readonly TimeProvider time;

    /// <param name="display">The unwrapped <c>AppDisplayBackend</c>, not the observed one (R27).</param>
    /// <param name="region">The two-letter region code (<c>RegionInfo.CurrentRegion.TwoLetterISORegionName</c>).</param>
    public PresetApplier(IEngineClient engine, MainViewModel main, SettingsCatalog catalog, ISettingBackend display, BandPlanCatalog bands,
        string region, TimeProvider time)
    {
        this.engine = engine ?? throw new ArgumentNullException(nameof(engine));
        this.main = main ?? throw new ArgumentNullException(nameof(main));
        this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
        this.display = display ?? throw new ArgumentNullException(nameof(display));
        this.bands = bands ?? throw new ArgumentNullException(nameof(bands));
        Region = (region ?? "").ToUpperInvariant();
        this.time = time ?? throw new ArgumentNullException(nameof(time));
    }

    /// <summary>The region whose regional values are used.</summary>
    public string Region { get; }

    /// <summary>How many applies sent settings (Applied or AppliedNotTuned).</summary>
    public int AppliedCount { get; private set; }

    public async Task<PresetResult> ApplyAsync(Preset p)
    {
        ArgumentNullException.ThrowIfNull(p);
        if (p.InfoOnly)
        {
            return new PresetResult(PresetOutcome.InfoOnly, p.Description);
        }

        if (main.IsSourceSwitching)
        {
            bool done = await WaitForMainAsync(() => !main.IsSourceSwitching, SwitchWait).ConfigureAwait(true);
            if (!done)
            {
                return Failed("The radio is still switching sources. Try again in a moment.");
            }
        }

        string? radio = main.SelectedVfo?.Name ?? main.Sync.RadioInstances.Order(StringComparer.Ordinal).FirstOrDefault();
        if (radio is null)
        {
            return Failed("There is no radio to set up.");
        }

        if (p.Mode is { } mode)
        {
            EngineResult r = await engine.SetValueAsync(radio, "mode", MainViewModel.JsonString(mode)).ConfigureAwait(true);
            if (!r.Ok)
            {
                return Failed(r);
            }

            // Visibility arrives with the value change, so once the catalog shows the mode, visibility is current too.
            await WaitForCatalogAsync(() => ModeIs(radio, mode), ModeWait).ConfigureAwait(true);
        }

        if (p.BandwidthHz is { } bw && IsVisible(radio, "bandwidth"))
        {
            EngineResult r = await engine.SetValueAsync(radio, "bandwidth", MainViewModel.JsonNumber(bw)).ConfigureAwait(true);
            if (!r.Ok)
            {
                return Failed(r);
            }
        }

        if (p.StepHz is { } step && IsVisible(radio, "snapInterval"))
        {
            EngineResult r = await engine.SetValueAsync(radio, "snapInterval", MainViewModel.JsonNumber(step.For(Region))).ConfigureAwait(true);
            if (!r.Ok)
            {
                return Failed(r);
            }
        }

        if (p.Deemphasis is { } de && IsVisible(radio, "deemphasis"))
        {
            EngineResult r = await engine.SetValueAsync(radio, "deemphasis", MainViewModel.JsonString(de.For(Region))).ConfigureAwait(true);
            if (!r.Ok)
            {
                return Failed(r);
            }
        }

        var result = new PresetResult(PresetOutcome.Applied, $"Set up for {p.Label}.");
        if (p.TuneHz is { } tune && !p.Covers(main.TunedHz, Region))
        {
            double hz = tune.For(Region);
            EngineResult r = await main.TuneAsync(hz).ConfigureAwait(true);
            if (!r.Ok)
            {
                string where = FrequencyText.Short(hz);
                result = r.Status == EngineStatus.Rejected && main.CenterLocked
                    ? new PresetResult(PresetOutcome.AppliedNotTuned,
                        $"Set up for {p.Label}. This recording can't be tuned to {where}; the other settings were applied.")
                    : new PresetResult(PresetOutcome.AppliedNotTuned,
                        $"Set up for {p.Label}, but it couldn't be tuned to {where}: {(string.IsNullOrEmpty(r.Message) ? "the radio refused" : r.Message)}");
            }
        }

        ApplyBandPlan();
        AppliedCount++;
        return result;
    }

    private static PresetResult Failed(string message) => new(PresetOutcome.Failed, message);

    private static PresetResult Failed(EngineResult r) =>
        Failed(string.IsNullOrEmpty(r.Message) ? "The radio refused a setting of this preset." : r.Message);

    private bool ModeIs(string radio, string mode)
    {
        JsonElement v = catalog.ValueOf(new SettingId(radio, "mode"));
        return v.ValueKind == JsonValueKind.String && string.Equals(v.GetString(), mode, StringComparison.Ordinal);
    }

    private bool IsVisible(string radio, string key) => catalog.TryGet(new SettingId(radio, key), out SettingDescriptor d) && d.Visible && !d.ReadOnly;

    /// <summary>The default General plan becomes the region's plan; a user's own choice is never overridden. Cosmetic: a refusal is ignored.</summary>
    private void ApplyBandPlan()
    {
        var id = new SettingId(AppDisplaySchema.Owner, "bandPlan");
        JsonElement now = catalog.ValueOf(id);
        if (now.ValueKind != JsonValueKind.String || !string.Equals(now.GetString(), DefaultBandPlan, StringComparison.Ordinal))
        {
            return;
        }

        if (RegionBandPlan.Pick(Region, bands.Names) is { } plan)
        {
            display.Set(id, MainViewModel.JsonString(plan), _ => { });
        }
    }

    private Task<bool> WaitForMainAsync(Func<bool> condition, TimeSpan timeout)
    {
        PropertyChangedEventHandler? handler = null;
        return WaitAsync(condition, check =>
        {
            handler = (_, _) => check();
            main.PropertyChanged += handler;
        }, () => main.PropertyChanged -= handler, timeout);
    }

    private Task<bool> WaitForCatalogAsync(Func<bool> condition, TimeSpan timeout)
    {
        Action<SettingsCatalogChange>? handler = null;
        return WaitAsync(condition, check =>
        {
            handler = _ => check();
            catalog.Changed += handler;
        }, () => catalog.Changed -= handler, timeout);
    }

    /// <summary>
    /// Waits until <paramref name="condition"/> holds, re-checking it on each change event, at most <paramref name="timeout"/>
    /// on the time provider. True when it held.
    /// </summary>
    private async Task<bool> WaitAsync(Func<bool> condition, Action<Action> subscribe, Action unsubscribe, TimeSpan timeout)
    {
        if (condition())
        {
            return true;
        }

        var tcs = new TaskCompletionSource<bool>(TaskCreationOptions.RunContinuationsAsynchronously);
        subscribe(() =>
        {
            if (condition())
            {
                tcs.TrySetResult(true);
            }
        });
        try
        {
            using ITimer timer = time.CreateTimer(_ => tcs.TrySetResult(false), null, timeout, Timeout.InfiniteTimeSpan);
            return await tcs.Task.ConfigureAwait(true);
        }
        finally
        {
            unsubscribe();
        }
    }
}
