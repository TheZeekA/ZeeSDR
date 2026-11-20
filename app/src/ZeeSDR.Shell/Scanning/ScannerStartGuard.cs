// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Decoders;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Scanning;

/// <summary>
/// The panel's path to the Scanner (owner bug, 0.2.0-beta.5: "Start Scanner after VOR"): the scanner never scans with a
/// decoder's VFO. A decoder receiver is not offered (<see cref="Offered"/>) and can't be chosen; a start while one is
/// set (from an older session) first puts the scanner back on the selected receiver. A refused start always says
/// something: the engine's sentence, or <see cref="CouldNotStart"/>.
/// </summary>
public sealed class ScannerStartGuard(ISettingBackend inner, SettingsCatalog catalog) : ISettingBackend
{
    public const string Owner = "Scanner";

    /// <summary>The words for a refused start that came without the engine's own.</summary>
    public static string CouldNotStart => Help.HelpPack.Embedded.Text(Help.HelpKeys.ScannerCouldNotStart);

    /// <summary>The words for choosing a decoder's receiver.</summary>
    public static string DecoderReceiver => Help.HelpPack.Embedded.Text(Help.HelpKeys.ScannerDecoderReceiver);

    private readonly ISettingBackend inner = inner ?? throw new ArgumentNullException(nameof(inner));
    private readonly SettingsCatalog catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));

    /// <summary>The Scanner's receiver choice without decoder receivers; any other descriptor as it is.</summary>
    public static SettingDescriptor Offered(SettingDescriptor d)
    {
        ArgumentNullException.ThrowIfNull(d);
        return d.Id.Owner == Owner && d.Id.Key == "vfo" && d.Options.Any(o => DecoderCatalog.IsDecoderInstance(o.Value))
            ? d with { Options = [.. d.Options.Where(o => !DecoderCatalog.IsDecoderInstance(o.Value))] }
            : d;
    }

    public void Set(SettingId id, string json, Action<EngineResult> done)
    {
        ArgumentNullException.ThrowIfNull(done);
        if (id.Owner == Owner && id.Key == "vfo" && DecoderCatalog.IsDecoderInstance(StringOf(json)))
        {
            done(new EngineResult(EngineStatus.Rejected, DecoderReceiver));
            return;
        }

        inner.Set(id, json, done);
    }

    public async Task<EngineResult> InvokeAsync(SettingId id)
    {
        if (id.Owner != Owner || id.Key != "start")
        {
            return await inner.InvokeAsync(id).ConfigureAwait(true);
        }

        JsonElement vfo = catalog.ValueOf(new SettingId(Owner, "vfo"));
        if (vfo.ValueKind == JsonValueKind.String && DecoderCatalog.IsDecoderInstance(vfo.GetString()))
        {
            var back = new TaskCompletionSource<EngineResult>(TaskCreationOptions.RunContinuationsAsynchronously);
            inner.Set(new SettingId(Owner, "vfo"), "\"\"", back.SetResult);
            EngineResult reset = await back.Task.ConfigureAwait(true);
            if (!reset.Ok)
            {
                return new EngineResult(reset.Status, DecoderReceiver);
            }
        }

        EngineResult r = await inner.InvokeAsync(id).ConfigureAwait(true);
        return r.Ok || !string.IsNullOrWhiteSpace(r.Message) ? r : new EngineResult(r.Status, CouldNotStart);
    }

    private static string? StringOf(string json)
    {
        try
        {
            using var doc = JsonDocument.Parse(json);
            return doc.RootElement.ValueKind == JsonValueKind.String ? doc.RootElement.GetString() : null;
        }
        catch (JsonException)
        {
            return null;
        }
    }
}
