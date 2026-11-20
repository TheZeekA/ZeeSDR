// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Settings;

/// <summary>
/// The shell-owned <c>app.signals</c> settings (Phase 5a P16): <c>snapClicks</c> and <c>showOnWaterfall</c>, both bool,
/// default on, advanced, in the Signals section.
/// </summary>
public static class AppSignalsSchema
{
    public const string Owner = "app.signals";
    public const string SnapClicksKey = "snapClicks";
    public const string ShowOnWaterfallKey = "showOnWaterfall";
    private const string Group = "Signals";

    private static readonly IReadOnlyList<string> None = [];

    public static (IReadOnlyList<SettingDescriptor> Settings, IReadOnlyDictionary<string, JsonElement> Values) Build(AppSettings current)
    {
        ArgumentNullException.ThrowIfNull(current);
        SettingDescriptor[] settings =
        [
            new(new SettingId(Owner, SnapClicksKey), Group, "Double-click snaps to a found signal", "", SettingType.Bool, "bool", 0, 0, 0, [],
                Bool(true), Tier.Advanced, "",
                new SettingHelp(
                    "A double-click near a found signal tunes to the middle of it.",
                    "When the signal finder has marked a signal, a double-click on the waterfall close to it lands on the signal's centre instead of exactly where you clicked. Close means within half the signal's width, and at least 1 kHz.",
                    "On: a double-click near a marked signal tunes to its centre. Off: a double-click tunes exactly where you click. Clicking a bookmark or a band label always tunes exactly there.",
                    "Leave it on to tune to signals without hunting for the middle. Turn it off when you want to tune to an exact spot beside a signal, such as the edge of a wide one."),
                None, true, false, None),
            new(new SettingId(Owner, ShowOnWaterfallKey), Group, "Mark found signals on the waterfall", "", SettingType.Bool, "bool", 0, 0, 0, [],
                Bool(true), Tier.Advanced, "",
                new SettingHelp(
                    "Shows a small pink label on the waterfall for each signal found.",
                    "While the signal finder is on, each signal it finds gets a label showing its frequency. Hover the label to see what kind of signal it probably is. Signals that have gone quiet fade for a few seconds before they disappear.",
                    "On: found signals are labelled on the waterfall. Off: the labels are hidden, but the Signals list in the side panel still fills as before.",
                    "Turn it off if the labels crowd the waterfall and you only want the list."),
                None, true, false, None),
        ];
        var values = new Dictionary<string, JsonElement>(StringComparer.Ordinal)
        {
            [SnapClicksKey] = Bool(current.SignalsSnapClicks),
            [ShowOnWaterfallKey] = Bool(current.SignalsShowOnWaterfall),
        };
        return (settings, values);
    }

    internal static JsonElement Bool(bool b)
    {
        using JsonDocument doc = JsonDocument.Parse(b ? "true" : "false");
        return doc.RootElement.Clone();
    }
}

/// <summary>The <c>app.signals</c> settings: writes <see cref="AppSettings"/> and the catalog's value, then tells the view-model. UI thread only.</summary>
public sealed class AppSignalsBackend : ISettingBackend
{
    private static readonly SettingId SnapId = new(AppSignalsSchema.Owner, AppSignalsSchema.SnapClicksKey);
    private static readonly SettingId ShowId = new(AppSignalsSchema.Owner, AppSignalsSchema.ShowOnWaterfallKey);

    private readonly AppSettingsStore store;
    private readonly SettingsCatalog catalog;

    public AppSignalsBackend(AppSettingsStore store, SettingsCatalog catalog)
    {
        this.store = store ?? throw new ArgumentNullException(nameof(store));
        this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
    }

    /// <summary>A value changed (UI thread): the view-model refreshes its snap data and chips.</summary>
    public event Action? Changed;

    public void Set(SettingId id, string json, Action<EngineResult> done)
    {
        ArgumentNullException.ThrowIfNull(done);
        if (id != SnapId && id != ShowId)
        {
            done(new EngineResult(EngineStatus.NotFound, $"'{id}' not found"));
            return;
        }

        bool on;
        try
        {
            using JsonDocument doc = JsonDocument.Parse(json ?? "", new JsonDocumentOptions { MaxDepth = SchemaParser.MaxDepth });
            if (doc.RootElement.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
            {
                done(new EngineResult(EngineStatus.TypeMismatch, "expected a boolean"));
                return;
            }

            on = doc.RootElement.GetBoolean();
        }
        catch (JsonException)
        {
            done(new EngineResult(EngineStatus.TypeMismatch, "value is not valid JSON"));
            return;
        }

        if (id == SnapId)
        {
            store.Update(a => a.SignalsSnapClicks = on);
        }
        else
        {
            store.Update(a => a.SignalsShowOnWaterfall = on);
        }

        catalog.SetValue(id, AppSignalsSchema.Bool(on));
        Changed?.Invoke();
        done(EngineResult.Success);
    }

    public Task<EngineResult> InvokeAsync(SettingId id) => Task.FromResult(new EngineResult(EngineStatus.NotFound, $"'{id}' is not an action"));
}
