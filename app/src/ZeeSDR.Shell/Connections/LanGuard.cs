// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Frozen;
using System.Text.Json;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Connections;

/// <summary>The engine owners that open network connections (P13): the Connections section's tools, and the network sinks.</summary>
public static class NetworkOwners
{
    /// <summary>The owners shown in the Connections section ("Rigctl Server" now; the client and the IQ exporter in 3c).</summary>
    public static IReadOnlySet<string> Connections { get; } = new[] { "Rigctl Server", "Rigctl Client", "IQ Exporter" }.ToFrozenSet(StringComparer.Ordinal);

    /// <summary>The keys of a network owner that only the user, in the panel, may set (never a preset, an import or a remote).</summary>
    public static IReadOnlySet<string> GuardedKeys { get; } = new[] { "enabled", LanGuard.Key, "host", "port" }.ToFrozenSet(StringComparer.Ordinal);

    /// <summary>A network sink: <c>sink.&lt;stream&gt;.Network</c>.</summary>
    public static bool IsNetworkSink(string owner) =>
        owner is not null && owner.StartsWith("sink.", StringComparison.Ordinal) && owner.EndsWith(".Network", StringComparison.Ordinal)
        && owner.Length > "sink..Network".Length;

    /// <summary>True for any owner that opens network connections.</summary>
    public static bool IsNetworkOwner(string owner) => owner is not null && (Connections.Contains(owner) || IsNetworkSink(owner));

    /// <summary>True for a key of a network owner that presets, imports and remotes must never set.</summary>
    public static bool IsGuarded(SettingId id) => IsNetworkOwner(id.Owner) && GuardedKeys.Contains(id.Key);
}

/// <summary>
/// Turning on "Allow other computers" asks first (ruling I2): the panel's set path sends <c>allowLan = true</c> only after
/// <see cref="IConfirmService.ConfirmLanAsync"/> says yes. Turning it off never asks.
/// </summary>
public static class LanGuard
{
    public const string Key = "allowLan";

    /// <summary>True when <paramref name="id"/> is an <c>allowLan</c> (of any owner: security review M2) and <paramref name="json"/> turns it on.</summary>
    public static bool NeedsConfirmation(SettingId id, string? json) => id.Key == Key && IsTrue(json);

    /// <summary>True when <paramref name="d"/> may never be pinned into Simple mode or offered by the palette (any owner's <c>allowLan</c>).</summary>
    public static bool IsLanSwitch(SettingDescriptor d)
    {
        ArgumentNullException.ThrowIfNull(d);
        return d.Id.Key == Key;
    }

    internal static bool IsTrue(string? json)
    {
        if (string.IsNullOrWhiteSpace(json))
        {
            return false;
        }

        try
        {
            using JsonDocument doc = JsonDocument.Parse(json);
            return doc.RootElement.ValueKind == JsonValueKind.True;
        }
        catch (JsonException)
        {
            return false;
        }
    }
}

/// <summary>Asks the user before other computers can connect (the app shows the LAN warning dialog).</summary>
public interface IConfirmService
{
    /// <summary>True when the user chose "Allow other computers" for <paramref name="toolTitle"/> on <paramref name="port"/>.</summary>
    Task<bool> ConfirmLanAsync(string toolTitle, int port);
}

/// <summary>
/// The panel's engine backend with the LAN guard in front (ruling I2): every row's change passes here. A turn-on of
/// <c>allowLan</c> waits for <see cref="Confirm"/>, and so does turning on (<c>enabled</c>) an owner whose
/// <c>allowLan</c> was left on by an earlier session and hasn't been confirmed in this one (security review M1). With no
/// confirmation service, or a "no", nothing is sent and the row goes back to the engine's value (a refusal without a
/// message).
/// </summary>
public sealed class LanGuardBackend : ISettingBackend
{
    private readonly ISettingBackend inner;
    private readonly SettingsCatalog catalog;
    private readonly HashSet<string> confirmed = new(StringComparer.Ordinal); // owners the user allowed this session

    public LanGuardBackend(ISettingBackend inner, SettingsCatalog catalog)
    {
        this.inner = inner ?? throw new ArgumentNullException(nameof(inner));
        this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
    }

    /// <summary>The confirmation (set by the app); null refuses every turn-on.</summary>
    public IConfirmService? Confirm { get; set; }

    public void Set(SettingId id, string json, Action<EngineResult> done)
    {
        ArgumentNullException.ThrowIfNull(done);
        bool openingEarlierLan = id.Key == "enabled" && LanGuard.IsTrue(json) && !confirmed.Contains(id.Owner)
            && catalog.ValueOf(new SettingId(id.Owner, LanGuard.Key)).ValueKind == JsonValueKind.True;
        if (!LanGuard.NeedsConfirmation(id, json) && !openingEarlierLan)
        {
            inner.Set(id, json, done);
            return;
        }

        _ = AskThenSetAsync(id, json, done);
    }

    public Task<EngineResult> InvokeAsync(SettingId id) => inner.InvokeAsync(id);

    private async Task AskThenSetAsync(SettingId id, string json, Action<EngineResult> done)
    {
        bool yes = false;
        if (Confirm is { } c)
        {
            int port = catalog.ValueOf(new SettingId(id.Owner, "port")) is { ValueKind: JsonValueKind.Number } p && p.TryGetInt32(out int n) ? n : 0;
            try
            {
                yes = await c.ConfirmLanAsync(id.Owner, port).ConfigureAwait(true);
            }
#pragma warning disable CA1031 // A failed question is a "no": nothing is opened to the network.
            catch (Exception)
#pragma warning restore CA1031
            {
                yes = false;
            }
        }

        if (yes)
        {
            confirmed.Add(id.Owner);
            inner.Set(id, json, done);
        }
        else
        {
            done(new EngineResult(EngineStatus.Rejected, ""));
        }
    }
}
