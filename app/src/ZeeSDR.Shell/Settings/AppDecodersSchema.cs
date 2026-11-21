// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Settings;

/// <summary>
/// The shell-owned <c>app.decoders</c> settings (Phase 4a P12, trimmed by the pre-flight rulings): only
/// <c>followRadio</c>, advanced, in the Decoders section.
/// </summary>
public static class AppDecodersSchema
{
    public const string Owner = "app.decoders";
    public const string FollowRadioKey = "followRadio";
    private const string Group = "Decoders";

    private static readonly IReadOnlyList<string> None = [];

    public static (IReadOnlyList<SettingDescriptor> Settings, IReadOnlyDictionary<string, JsonElement> Values) Build(AppSettings current)
    {
        ArgumentNullException.ThrowIfNull(current);
        SettingDescriptor[] settings =
        [
            new(new SettingId(Owner, FollowRadioKey), Group, "Keep decoders on the frequency I'm listening to", "", SettingType.Bool, "bool", 0, 0, 0, [],
                Bool(true), Tier.Advanced, "",
                new SettingHelp(
                    "Moves the decoders to the frequency you are listening to.",
                    "A decoder listens on its own frequency, shown as a small labelled marker on the spectrum. With this on, when you tune the radio the decoders follow it, so they decode what you hear.",
                    "On: each decoder that is turned on moves with the radio, at most four times a second. Off: decoders stay where they are until you move them.",
                    "Leave it on. Turn it off to keep a decoder on one channel while you listen elsewhere; moving a decoder by hand turns it off for you."),
                None, true, false, None),
        ];
        var values = new Dictionary<string, JsonElement>(StringComparer.Ordinal) { [FollowRadioKey] = Bool(current.DecodersFollowRadio) };
        return (settings, values);
    }

    internal static JsonElement Bool(bool b)
    {
        using JsonDocument doc = JsonDocument.Parse(b ? "true" : "false");
        return doc.RootElement.Clone();
    }
}

/// <summary>The <c>app.decoders</c> settings: writes <see cref="AppSettings.DecodersFollowRadio"/> and the catalog's value. UI thread only.</summary>
public sealed class AppDecodersBackend : ISettingBackend
{
    private static readonly SettingId FollowId = new(AppDecodersSchema.Owner, AppDecodersSchema.FollowRadioKey);

    private readonly AppSettingsStore store;
    private readonly SettingsCatalog catalog;

    public AppDecodersBackend(AppSettingsStore store, SettingsCatalog catalog)
    {
        this.store = store ?? throw new ArgumentNullException(nameof(store));
        this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
    }

    public void Set(SettingId id, string json, Action<EngineResult> done)
    {
        ArgumentNullException.ThrowIfNull(done);
        if (id != FollowId)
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

        SetFollowRadio(on);
        done(EngineResult.Success);
    }

    public Task<EngineResult> InvokeAsync(SettingId id) => Task.FromResult(new EngineResult(EngineStatus.NotFound, $"'{id}' is not an action"));

    /// <summary>Sets <c>followRadio</c> from anywhere (the follower turns it off when you move a decoder).</summary>
    public void SetFollowRadio(bool on)
    {
        store.Update(a => a.DecodersFollowRadio = on);
        catalog.SetValue(FollowId, AppDecodersSchema.Bool(on));
    }
}
