// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using System.Globalization;
using System.Text.Json;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Palette;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Text;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Presets;

/// <summary>
/// Applies a preset to the selected radio (P6), in this order:
/// <list type="number">
/// <item>mode, then a wait (at most 2 s) until the catalog shows the new mode, so visibility has caught up (R17); when it
/// never does, the mode-dependent bandwidth, de-emphasis and RDS are left alone, logged, and the result says so;</item>
/// <item>bandwidth, if visible for that mode;</item>
/// <item>step (<c>snapInterval</c>);</item>
/// <item>de-emphasis, if visible;</item>
/// <item>RDS decoding (<c>rds</c>), if visible (the radio shows it in WFM only);</item>
/// <item>tune, only when the current frequency is outside the preset's ranges, so a station you're on survives;</item>
/// <item>band plan: the default <c>General</c> becomes the region's plan; any other choice, <c>None</c> included, is kept.</item>
/// </list>
/// Each setting is awaited; a failure stops the apply, nothing after it is sent, and the message says what had already
/// changed. It never touches a source's settings.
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

    /// <summary>Receives a line for anything worth logging (a mode that never showed up).</summary>
    public Action<string>? Log { get; set; }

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
                return Failed(ShellText.Get(HelpKeys.PresetMsgStillSwitching));
            }
        }

        string? radio = main.SelectedVfo?.Name ?? main.Sync.RadioInstances.Order(StringComparer.Ordinal).FirstOrDefault();
        if (radio is null)
        {
            return Failed(ShellText.Get(HelpKeys.PresetMsgNoRadio));
        }

        Log?.Invoke($"presets: {p.Id}: applying; {State(radio)}");
        // What has been changed so far, for a failure part-way through ("Changed the mode to AM, but couldn't set …").
        var applied = new List<string>();

        // The settings whose visibility depends on the mode, left alone when the new mode never showed up (R17).
        var skipped = new List<string>();
        string? bandwidthRefused = null; // the radio's reason: a refused bandwidth is left as before, the rest still applies
        bool modeConfirmed = true;
        if (p.Mode is not null)
        {
            await ResetLeftoversAsync(p, radio, final: false).ConfigureAwait(true); // while the old mode shows the settings only it has (RDS)
        }

        if (EffectiveMode(p) is { } mode)
        {
            EngineResult r = await engine.SetValueAsync(radio, "mode", MainViewModel.JsonString(mode)).ConfigureAwait(true);
            if (!r.Ok)
            {
                return Failed(r);
            }

            applied.Add(ShellText.Fill(HelpKeys.PresetDoneMode, ("mode", mode)));

            // Visibility arrives with the value change, so once the catalog shows the mode, visibility is current too.
            modeConfirmed = await WaitForCatalogAsync(() => ModeIs(radio, mode), ModeWait).ConfigureAwait(true);
            if (!modeConfirmed)
            {
                Log?.Invoke($"presets: {p.Id}: the radio didn't show the mode {mode} within {ModeWait.TotalSeconds.ToString("0", CultureInfo.InvariantCulture)} s;" +
                    "the settings that depend on the mode were left alone");
            }
        }

        if (p.BandwidthHz is { } bw)
        {
            if (!modeConfirmed)
            {
                skipped.Add("bandwidth");
            }
            else if (IsVisible(radio, "bandwidth"))
            {
                EngineResult r = await engine.SetValueAsync(radio, "bandwidth", MainViewModel.JsonNumber(bw)).ConfigureAwait(true);
                if (r.Ok)
                {
                    applied.Add(ShellText.Get(HelpKeys.PresetDoneBandwidth));
                }
                else
                {
                    // Owner bug (0.2.0-beta.2): Airport beacons asked AM for 25 kHz (AM allows 15) and the whole preset
                    // stopped: no tune, no decoder offer. The bandwidth is a refinement; the rest still applies.
                    bandwidthRefused = string.IsNullOrEmpty(r.Message) ? ShellText.Get(HelpKeys.PresetRadioRefused) : r.Message;
                    Log?.Invoke($"presets: {p.Id}: the bandwidth {bw} was refused: {bandwidthRefused}");
                }
            }
        }

        if (p.StepHz is { } step && IsVisible(radio, "snapInterval"))
        {
            EngineResult r = await engine.SetValueAsync(radio, "snapInterval", MainViewModel.JsonNumber(step.For(Region))).ConfigureAwait(true);
            if (!r.Ok)
            {
                return FailedAfter(applied, ShellText.Get(HelpKeys.PresetWhatStep), r);
            }

            applied.Add(ShellText.Get(HelpKeys.PresetDoneStep));
        }

        if (p.Deemphasis is { } de)
        {
            if (!modeConfirmed)
            {
                skipped.Add(ShellText.Get(HelpKeys.PresetSkipDeemphasis));
            }
            else if (IsVisible(radio, "deemphasis"))
            {
                EngineResult r = await engine.SetValueAsync(radio, "deemphasis", MainViewModel.JsonString(de.For(Region))).ConfigureAwait(true);
                if (!r.Ok)
                {
                    return FailedAfter(applied, ShellText.Get(HelpKeys.PresetWhatDeemphasis), r);
                }

                applied.Add(ShellText.Get(HelpKeys.PresetDoneDeemphasis));
            }
        }

        if (p.Rds is { } rds)
        {
            if (!modeConfirmed)
            {
                skipped.Add(ShellText.Get(HelpKeys.PresetSkipRds));
            }
            else if (IsVisible(radio, "rds"))
            {
                EngineResult r = await engine.SetValueAsync(radio, "rds", rds ? "true" : "false").ConfigureAwait(true);
                if (!r.Ok)
                {
                    return FailedAfter(applied, ShellText.Get(HelpKeys.PresetWhatRds), r);
                }

                applied.Add(ShellText.Get(rds ? HelpKeys.PresetDoneRdsOn : HelpKeys.PresetDoneRdsOff));
            }
        }

        // Owner request (0.2.0-beta.7): a preset leaves nothing of the last one behind; what it doesn't set goes back to neutral
        // (once more now the new mode shows its own settings). Left alone when the mode never showed up.
        if (p.Mode is not null && modeConfirmed)
        {
            await ResetLeftoversAsync(p, radio, final: true).ConfigureAwait(true);
        }

        string skipNote = skipped.Count == 0
            ? ""
            : " " + ShellText.Fill(skipped.Count == 1 ? HelpKeys.PresetSkipNoteOne : HelpKeys.PresetSkipNoteMany, ("things", Join(skipped)));
        if (bandwidthRefused is not null)
        {
            skipNote += " " + ShellText.Fill(HelpKeys.PresetBandwidthLeft, ("reason", bandwidthRefused));
        }

        var result = new PresetResult(PresetOutcome.Applied, ShellText.Fill(HelpKeys.PresetSetUpFor, ("label", p.Label)) + skipNote) { OfferDecoder = p.Decoder };
        if (p.TuneHz is { } tune && !p.Covers(main.TunedHz, Region))
        {
            double hz = tune.For(Region);
            EngineResult r = await main.TuneAsync(hz).ConfigureAwait(true);
            if (!r.Ok)
            {
                string where = FrequencyText.Short(hz, UiFormat.Culture);
                result = r.Status == EngineStatus.Rejected && main.CenterLocked
                    ? new PresetResult(PresetOutcome.AppliedNotTuned,
                        ShellText.Fill(HelpKeys.PresetNotTunedRecording, ("label", p.Label), ("where", where)) + skipNote)
                    : new PresetResult(PresetOutcome.AppliedNotTuned,
                        ShellText.Fill(HelpKeys.PresetNotTuned, ("label", p.Label), ("where", where), ("reason", string.IsNullOrEmpty(r.Message) ? ShellText.Get(HelpKeys.PresetRadioRefusedShort) : r.Message)) + skipNote);
            }
        }

        Log?.Invoke($"presets: {p.Id}: applied ({result.Outcome}); {State(radio)}");
        ApplyBandPlan();
        AppliedCount++;
        return result with { OfferDecoder = p.Decoder }; // offered, never turned on (P10)
    }

    /// <summary>
    /// The mode to set. A single-sideband preset picks its sideband by the band convention (LSB below 10 MHz, USB from 10 MHz up)
    /// at the frequency the radio will be on after the apply: where it is now when that is inside the preset, else the tune target.
    /// </summary>
    /// <summary>What a preset doesn't set goes back to neutral: squelch (off unless the preset says on), noise blanker, high-pass, RDS, and an NFM de-emphasis. Refinements: a refusal is logged only.</summary>
    private async Task ResetLeftoversAsync(Preset p, string radio, bool final)
    {
        await ResetAsync(p, radio, "squelchEnabled", p.Squelch ?? false).ConfigureAwait(true);
        await ResetAsync(p, radio, "noiseBlankerEnabled", false).ConfigureAwait(true);
        await ResetAsync(p, radio, "highPass", false).ConfigureAwait(true);

        // "Reduce hiss & static": the preset's level in the new mode (off when it names none); the old mode is put back to off.
        await ResetChoiceAsync(p, radio, "noiseReduction", final ? p.NoiseReduction ?? "off" : "off").ConfigureAwait(true);
        if (p.Rds is null)
        {
            await ResetAsync(p, radio, "rds", false).ConfigureAwait(true);
        }

        if (p.Deemphasis is null && p.Mode == "NFM" && IsVisible(radio, "deemphasis") && StringValueIsNot(radio, "deemphasis", "none"))
        {
            EngineResult d = await engine.SetValueAsync(radio, "deemphasis", MainViewModel.JsonString("none")).ConfigureAwait(true);
            Log?.Invoke(d.Ok ? $"presets: {p.Id}: de-emphasis reset to none" : $"presets: {p.Id}: couldn't reset the de-emphasis: {d.Message}");
        }
    }

    /// <summary>One log line of the radio's state, so a report of "no stations after a preset" shows what the radio was left at.</summary>
    private string State(string radio) => string.Create(CultureInfo.InvariantCulture,
        $"radio={radio} mode={catalog.ValueOf(new SettingId(radio, "mode"))} bandwidth={catalog.ValueOf(new SettingId(radio, "bandwidth"))} " +
        $"squelch={catalog.ValueOf(new SettingId(radio, "squelchEnabled"))} nr={catalog.ValueOf(new SettingId(radio, "noiseReduction"))} " +
        $"tuned={main.TunedHz:0} centre={main.CentreHz:0} switching={main.IsSourceSwitching}");

    private string? EffectiveMode(Preset p)
    {
        if (p.Mode is not ("USB" or "LSB"))
        {
            return p.Mode;
        }

        double hz = p.Covers(main.TunedHz, Region) || p.TuneHz is null ? main.TunedHz : p.TuneHz.For(Region);
        return hz < 10_000_000 ? "LSB" : "USB";
    }

    private bool StringValueIsNot(string radio, string key, string value)
    {
        JsonElement v = catalog.ValueOf(new SettingId(radio, key));
        return !(v.ValueKind == JsonValueKind.String && string.Equals(v.GetString(), value, StringComparison.Ordinal));
    }

    /// <summary>Sets a boolean radio setting to <paramref name="target"/> when it is visible and not already there. A refusal is logged, never fatal.</summary>
    private async Task ResetAsync(Preset p, string radio, string key, bool target)
    {
        if (!IsVisible(radio, key))
        {
            return;
        }

        JsonElement v = catalog.ValueOf(new SettingId(radio, key));
        if (v.ValueKind is JsonValueKind.True or JsonValueKind.False && v.GetBoolean() == target)
        {
            return;
        }

        EngineResult r = await engine.SetValueAsync(radio, key, target ? "true" : "false").ConfigureAwait(true);
        if (!r.Ok)
        {
            Log?.Invoke($"presets: {p.Id}: couldn't set {key}: {r.Message}");
        }
    }

    /// <summary>Sets a choice setting to <paramref name="target"/> when it is visible and not already there. A refusal is logged, never fatal.</summary>
    private async Task ResetChoiceAsync(Preset p, string radio, string key, string target)
    {
        if (!IsVisible(radio, key) || !StringValueIsNot(radio, key, target))
        {
            return;
        }

        EngineResult r = await engine.SetValueAsync(radio, key, MainViewModel.JsonString(target)).ConfigureAwait(true);
        if (!r.Ok)
        {
            Log?.Invoke($"presets: {p.Id}: couldn't set {key}: {r.Message}");
        }
    }

    private static PresetResult Failed(string message) => new(PresetOutcome.Failed, message);

    private static PresetResult Failed(EngineResult r) =>
        Failed(string.IsNullOrEmpty(r.Message) ? ShellText.Get(HelpKeys.PresetSettingRefused) : r.Message);

    /// <summary>A failure after some settings already changed: says what was applied, then what failed and why.</summary>
    private static PresetResult FailedAfter(List<string> done, string what, EngineResult r)
    {
        string why = string.IsNullOrEmpty(r.Message) ? ShellText.Get(HelpKeys.PresetRadioRefused) : r.Message;
        if (done.Count == 0)
        {
            return Failed(ShellText.Fill(HelpKeys.PresetCantSet, ("what", what), ("why", why)));
        }

        string applied = Join(done);
        return Failed(ShellText.Fill(HelpKeys.PresetDoneButCantSet, ("done", $"{char.ToUpperInvariant(applied[0])}{applied[1..]}"), ("what", what), ("why", why)));
    }

    /// <summary>"a", "a and b", "a, b and c".</summary>
    private static string Join(List<string> parts) =>
        parts.Count == 1 ? parts[0] : ShellText.Fill(HelpKeys.JoinAnd, ("list", string.Join(", ", parts.Take(parts.Count - 1))), ("last", parts[^1]));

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
