// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Onboarding;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>Where a setting's changes go: the engine, or the shell itself for <c>app.*</c> owners. Called on the UI thread.</summary>
public interface ISettingBackend
{
    // The shared contract names this member Set (CA1716: a VB keyword); the shell is C# only.
#pragma warning disable CA1716
    /// <summary>Sends <paramref name="json"/> (a JSON value) to the setting. <paramref name="done"/> runs on the UI thread, possibly before this returns.</summary>
    void Set(SettingId id, string json, Action<EngineResult> done);
#pragma warning restore CA1716

    /// <summary>Runs an action setting.</summary>
    Task<EngineResult> InvokeAsync(SettingId id);
}

/// <summary>Picks a file or folder for the user. Null when the user cancels.</summary>
public interface IFilePicker
{
    /// <summary>Picks a file. <paramref name="extensions"/> filters it (for example <c>.wav</c>); empty means any file.</summary>
    Task<string?> PickFileAsync(IReadOnlyList<string> extensions);

    Task<string?> PickFolderAsync();
}

/// <summary>Sends engine settings through the worker, coalesced per setting (<see cref="IEngineClient.SetValueCoalesced"/>).</summary>
public sealed class EngineSettingBackend : ISettingBackend
{
    private readonly IEngineClient engine;

    public EngineSettingBackend(IEngineClient e)
    {
        engine = e ?? throw new ArgumentNullException(nameof(e));
    }

    public void Set(SettingId id, string json, Action<EngineResult> done) => engine.SetValueCoalesced(id.Owner, id.Key, json, done);

    public Task<EngineResult> InvokeAsync(SettingId id) => engine.InvokeActionAsync(id.Owner, id.Key);
}

/// <summary>
/// Passes every change on to another backend and first tells <c>sent</c> which setting it was. The self-test uses it
/// to prove that showing the settings sends nothing the user did not edit.
/// </summary>
public sealed class ObservedSettingBackend : ISettingBackend
{
    private readonly ISettingBackend inner;
    private readonly Action<SettingId> sent;

    public ObservedSettingBackend(ISettingBackend inner, Action<SettingId> sent)
    {
        this.inner = inner ?? throw new ArgumentNullException(nameof(inner));
        this.sent = sent ?? throw new ArgumentNullException(nameof(sent));
    }

    public void Set(SettingId id, string json, Action<EngineResult> done)
    {
        sent(id);
        inner.Set(id, json, done);
    }

    public Task<EngineResult> InvokeAsync(SettingId id) => inner.InvokeAsync(id);
}

/// <summary>
/// Sends each <c>app.*</c> owner to its own backend. The settings panel has one backend for every <c>app.*</c> owner,
/// so the composition gives it this router (inside the <see cref="ObservedSettingBackend"/>, R27). An owner that is not
/// registered fails with <see cref="EngineStatus.NotFound"/>. UI thread only.
/// </summary>
public sealed class AppBackendRouter : ISettingBackend
{
    private readonly Dictionary<string, ISettingBackend> backends = new(StringComparer.Ordinal);

    /// <summary>Sends <paramref name="owner"/>'s changes to <paramref name="backend"/> (replacing an earlier registration).</summary>
    public void Register(string owner, ISettingBackend backend)
    {
        ArgumentNullException.ThrowIfNull(owner);
        backends[owner] = backend ?? throw new ArgumentNullException(nameof(backend));
    }

    public void Set(SettingId id, string json, Action<EngineResult> done)
    {
        ArgumentNullException.ThrowIfNull(done);
        if (backends.TryGetValue(id.Owner, out ISettingBackend? b))
        {
            b.Set(id, json, done);
        }
        else
        {
            done(NotFound(id));
        }
    }

    public Task<EngineResult> InvokeAsync(SettingId id) =>
        backends.TryGetValue(id.Owner, out ISettingBackend? b) ? b.InvokeAsync(id) : Task.FromResult(NotFound(id));

    private static EngineResult NotFound(SettingId id) => new(EngineStatus.NotFound, $"'{id}' not found");
}

/// <summary>
/// The <c>app.help</c> settings (R19): <c>coaching</c> is stored in <see cref="AppSettings.Coaching"/> and mirrored in
/// the catalog, as <see cref="AppDisplayBackend"/> does; <c>resetTips</c> clears the seen tips and muted coaching rules
/// and says so in the status bar. UI thread only.
/// </summary>
public sealed class AppHelpBackend : ISettingBackend
{
    /// <summary>How long the "Tips will show again." message stays.</summary>
    public static readonly TimeSpan ResetMessageTime = TimeSpan.FromSeconds(4);

    private static readonly SettingId CoachingId = new(AppHelpSchema.Owner, AppHelpSchema.CoachingKey);
    private static readonly SettingId ResetTipsId = new(AppHelpSchema.Owner, AppHelpSchema.ResetTipsKey);

    private readonly AppSettingsStore store;
    private readonly SettingsCatalog catalog;
    private readonly TipScheduler tips;
    private readonly StatusBarViewModel status;
    private readonly HelpPack help;

    public AppHelpBackend(AppSettingsStore store, SettingsCatalog catalog, TipScheduler tips, StatusBarViewModel status, HelpPack help)
    {
        this.store = store ?? throw new ArgumentNullException(nameof(store));
        this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
        this.tips = tips ?? throw new ArgumentNullException(nameof(tips));
        this.status = status ?? throw new ArgumentNullException(nameof(status));
        this.help = help ?? throw new ArgumentNullException(nameof(help));
    }

    public void Set(SettingId id, string json, Action<EngineResult> done)
    {
        ArgumentNullException.ThrowIfNull(json);
        ArgumentNullException.ThrowIfNull(done);
        done(SetCore(id, json));
    }

    public Task<EngineResult> InvokeAsync(SettingId id)
    {
        if (id != ResetTipsId)
        {
            return Task.FromResult(new EngineResult(EngineStatus.NotFound, $"'{id}' is not an action"));
        }

        tips.ResetSeen();
        status.PostMessage(help.Text(HelpKeys.TipsReset), StatusPriority.Info, ResetMessageTime);
        return Task.FromResult(EngineResult.Success);
    }

    private EngineResult SetCore(SettingId id, string json)
    {
        if (id != CoachingId)
        {
            return new EngineResult(EngineStatus.NotFound, $"'{id}' not found");
        }

        JsonElement v;
        try
        {
            using JsonDocument doc = JsonDocument.Parse(json, new JsonDocumentOptions { MaxDepth = SchemaParser.MaxDepth });
            v = doc.RootElement.Clone();
        }
        catch (JsonException)
        {
            return new EngineResult(EngineStatus.TypeMismatch, "value is not valid JSON");
        }

        if (v.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
        {
            return new EngineResult(EngineStatus.TypeMismatch, "expected a boolean");
        }

        bool on = v.GetBoolean();
        store.Update(a => a.Coaching = on);
        catalog.SetValue(id, v);
        return EngineResult.Success;
    }
}

/// <summary>
/// The <c>app.display</c> settings: writes <see cref="AppSettings.Display"/>, then brings the catalog's values and
/// visibility up to date (<c>minDb</c>/<c>maxDb</c> show only while <c>autoLevels</c> is off), then calls
/// <c>applyToWaterfall</c>. Checks the value like the engine would: wrong type, unknown choice or out of range is refused
/// and nothing changes. UI thread only.
/// </summary>
public sealed class AppDisplayBackend : ISettingBackend
{
    private readonly AppSettingsStore store;
    private readonly SettingsCatalog catalog;
    private readonly Action applyToWaterfall;

    public AppDisplayBackend(AppSettingsStore store, SettingsCatalog catalog, Action applyToWaterfall)
    {
        this.store = store ?? throw new ArgumentNullException(nameof(store));
        this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
        this.applyToWaterfall = applyToWaterfall ?? throw new ArgumentNullException(nameof(applyToWaterfall));
    }

    public void Set(SettingId id, string json, Action<EngineResult> done)
    {
        ArgumentNullException.ThrowIfNull(json);
        ArgumentNullException.ThrowIfNull(done);
        done(SetCore(id, json));
    }

    public Task<EngineResult> InvokeAsync(SettingId id) =>
        Task.FromResult(new EngineResult(EngineStatus.NotFound, $"'{id}' is not an action"));

    /// <summary>Recomputes the <c>app.display</c> values and visibility in the catalog from <see cref="AppSettings.Display"/>.</summary>
    public void Refresh()
    {
        (IReadOnlyList<SettingDescriptor> built, IReadOnlyDictionary<string, JsonElement> values) =
            AppDisplaySchema.Build([], [], store.Current.Display);
        foreach (KeyValuePair<string, JsonElement> kv in values)
        {
            var id = new SettingId(AppDisplaySchema.Owner, kv.Key);
            JsonElement now = catalog.ValueOf(id);
            if (now.ValueKind != JsonValueKind.Undefined && !(now.ValueKind == kv.Value.ValueKind && JsonElement.DeepEquals(now, kv.Value)))
            {
                catalog.SetValue(id, kv.Value);
            }
        }

        var flips = new Dictionary<string, bool>(StringComparer.Ordinal);
        foreach (SettingDescriptor d in built)
        {
            if (catalog.TryGet(d.Id, out SettingDescriptor current) && current.Visible != d.Visible)
            {
                flips[d.Id.Key] = d.Visible;
            }
        }

        if (flips.Count > 0)
        {
            catalog.SetVisibility(AppDisplaySchema.Owner, flips);
        }
    }

    private EngineResult SetCore(SettingId id, string json)
    {
        if (id.Owner != AppDisplaySchema.Owner || !catalog.TryGet(id, out SettingDescriptor d))
        {
            return new EngineResult(EngineStatus.NotFound, $"'{id}' not found");
        }

        JsonElement v;
        try
        {
            using JsonDocument doc = JsonDocument.Parse(json, new JsonDocumentOptions { MaxDepth = SchemaParser.MaxDepth });
            v = doc.RootElement.Clone();
        }
        catch (JsonException)
        {
            return new EngineResult(EngineStatus.TypeMismatch, "value is not valid JSON");
        }

        DisplayPrefs p = store.Current.Display;
        EngineResult check = Check(d, v);
        if (!check.Ok)
        {
            return check;
        }

        DisplayPrefs next;
        switch (d.Type)
        {
            case SettingType.Bool:
                next = WithBool(p, id.Key, v.GetBoolean());
                break;
            case SettingType.Enum:
                next = WithString(p, id.Key, v.GetString()!);
                break;
            default:
                next = WithNumber(p, id.Key, v.GetDouble());
                break;
        }

        if (next.MinDb >= next.MaxDb)
        {
            return new EngineResult(EngineStatus.OutOfRange, "The lowest level must be below the highest level.");
        }

        store.Update(a => a.Display = next);
        Refresh();
        applyToWaterfall();
        return EngineResult.Success;
    }

    private static EngineResult Check(SettingDescriptor d, JsonElement v)
    {
        switch (d.Type)
        {
            case SettingType.Bool:
                return v.ValueKind is JsonValueKind.True or JsonValueKind.False
                    ? EngineResult.Success : new EngineResult(EngineStatus.TypeMismatch, "expected a boolean");
            case SettingType.Enum:
                if (v.ValueKind != JsonValueKind.String)
                {
                    return new EngineResult(EngineStatus.TypeMismatch, "expected a string");
                }

                string s = v.GetString()!;
                return d.Options.Any(o => o.Value == s) ? EngineResult.Success : new EngineResult(EngineStatus.OutOfRange, "not one of the options");
            case SettingType.Float:
                if (v.ValueKind != JsonValueKind.Number || !v.TryGetDouble(out double n) || !double.IsFinite(n))
                {
                    return new EngineResult(EngineStatus.TypeMismatch, "expected a number");
                }

                return d.Min < d.Max && (n < d.Min || n > d.Max)
                    ? new EngineResult(EngineStatus.OutOfRange, $"{n} is outside {d.Min}..{d.Max}") : EngineResult.Success;
            default:
                return new EngineResult(EngineStatus.Rejected, "not settable");
        }
    }

    private static DisplayPrefs WithBool(DisplayPrefs p, string key, bool b) => key switch
    {
        "autoLevels" => p with { AutoLevels = b },
        "glow" => p with { Glow = b },
        "fill" => p with { Fill = b },
        "peakHold" => p with { PeakHold = b },
        "persistence" => p with { Persistence = b },
        "bloom" => p with { Bloom = b },
        "timeTicks" => p with { TimeTicks = b },
        "vignette" => p with { Vignette = b },
        "bandStrip" => p with { BandStrip = b },
        "bookmarkChips" => p with { BookmarkChips = b },
        "crosshair" => p with { Crosshair = b },
        "stationNames" => p with { StationNames = b },
        _ => p,
    };

    private static DisplayPrefs WithString(DisplayPrefs p, string key, string s) => key switch
    {
        "palette" => p with { Palette = s },
        "bandPlan" => p with { BandPlan = s },
        "reduction" => p with { Reduction = s },
        "maxFps" => p with { MaxFps = s },
        "theme" => p with { Theme = s },
        "wheelMode" => p with { WheelMode = s },
        _ => p,
    };

    private static DisplayPrefs WithNumber(DisplayPrefs p, string key, double x) => key switch
    {
        "minDb" => p with { MinDb = x },
        "maxDb" => p with { MaxDb = x },
        "contrast" => p with { Contrast = x },
        "spectrumHeight" => p with { SpectrumHeight = x },
        "spectrumAveraging" => p with { SpectrumAveraging = x },
        "peakHoldDecay" => p with { PeakHoldDecay = x },
        _ => p,
    };
}
