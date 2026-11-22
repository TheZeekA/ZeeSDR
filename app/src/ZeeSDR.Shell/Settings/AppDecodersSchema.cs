// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Settings;

/// <summary>
/// The shell-owned <c>app.decoders</c> settings (Phase 4a P12, trimmed by the pre-flight rulings): <c>followRadio</c>,
/// and (Phase 4b) <c>autoSavePictures</c> and <c>picturesFolder</c>; all advanced, in the Decoders section.
/// </summary>
public static class AppDecodersSchema
{
    public const string Owner = "app.decoders";
    public const string FollowRadioKey = "followRadio";
    public const string AutoSaveKey = "autoSavePictures";
    public const string PicturesFolderKey = "picturesFolder";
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
            new(new SettingId(Owner, AutoSaveKey), Group, "Save pictures automatically", "", SettingType.Bool, "bool", 0, 0, 0, [],
                Bool(true), Tier.Advanced, "",
                new SettingHelp(
                    "Saves each finished satellite or SSTV picture as a PNG file.",
                    "SSTV is slow-scan television, a way of sending still pictures by radio. When a picture is finished (all its lines arrived, the signal stopped for two minutes, or you turned the decoder off) ZeeSDR saves it as a PNG picture file in your pictures folder. Pictures from other stations may show people.",
                    "On: finished pictures of at least 64 lines are saved for you, never over an older file. Off: nothing is saved until you press Save picture.",
                    "Leave it on so a picture is not lost when a pass ends. Turn it off if you only want to look, or to choose which pictures to keep."),
                None, true, false, None),
            new(new SettingId(Owner, PicturesFolderKey), Group, "Pictures folder", "", SettingType.Folder, "folder", 0, 0, 0, [],
                Str(""), Tier.Advanced, "",
                new SettingHelp(
                    "The folder where decoder pictures are saved.",
                    "Satellite and SSTV pictures are saved here as PNG files named for the decoder, the date and the time. The folder is created the first time a picture is saved. Leave it empty to use the Pictures folder inside ZeeSDR Recordings.",
                    "Pictures are saved into the folder you type. If it can't be used, ZeeSDR says so in one sentence and keeps the picture on screen.",
                    "Change it to keep pictures on another drive or in a folder that is backed up. Leave it empty if you have no preference."),
                None, true, false, None),
        ];
        var values = new Dictionary<string, JsonElement>(StringComparer.Ordinal)
        {
            [FollowRadioKey] = Bool(current.DecodersFollowRadio),
            [AutoSaveKey] = Bool(current.AutoSavePictures),
            [PicturesFolderKey] = Str(current.PicturesFolder ?? ""),
        };
        return (settings, values);
    }

    internal static JsonElement Str(string s)
    {
        using JsonDocument doc = JsonDocument.Parse(JsonSerializer.Serialize(s));
        return doc.RootElement.Clone();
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
    private static readonly SettingId AutoSaveId = new(AppDecodersSchema.Owner, AppDecodersSchema.AutoSaveKey);
    private static readonly SettingId FolderId = new(AppDecodersSchema.Owner, AppDecodersSchema.PicturesFolderKey);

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
        if (id != FollowId && id != AutoSaveId && id != FolderId)
        {
            done(new EngineResult(EngineStatus.NotFound, $"'{id}' not found"));
            return;
        }

        try
        {
            using JsonDocument doc = JsonDocument.Parse(json ?? "", new JsonDocumentOptions { MaxDepth = SchemaParser.MaxDepth });
            if (id == FolderId)
            {
                if (doc.RootElement.ValueKind != JsonValueKind.String)
                {
                    done(new EngineResult(EngineStatus.TypeMismatch, "expected a string"));
                    return;
                }

                string folder = doc.RootElement.GetString() ?? "";
                if (FolderPath.Problem(folder) is { } why)
                {
                    done(new EngineResult(EngineStatus.InvalidArg, "That folder can't be used: " + why + "."));
                    return;
                }

                store.Update(a => a.PicturesFolder = folder);
                catalog.SetValue(FolderId, AppDecodersSchema.Str(folder));
                done(EngineResult.Success);
                return;
            }

            if (doc.RootElement.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
            {
                done(new EngineResult(EngineStatus.TypeMismatch, "expected a boolean"));
                return;
            }

            bool on = doc.RootElement.GetBoolean();
            if (id == AutoSaveId)
            {
                store.Update(a => a.AutoSavePictures = on);
                catalog.SetValue(AutoSaveId, AppDecodersSchema.Bool(on));
            }
            else
            {
                SetFollowRadio(on);
            }
        }
        catch (JsonException)
        {
            done(new EngineResult(EngineStatus.TypeMismatch, "value is not valid JSON"));
            return;
        }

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
