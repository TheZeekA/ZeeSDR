// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Globalization;
using System.Text.Json;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using ZeeSDR.Shell.Connections;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Settings;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>Puts text on the clipboard (the app's; a fake in tests).</summary>
public interface IClipboard
{
    void SetText(string text);
}

/// <summary>One connected program: where from, how long, and the bytes each way.</summary>
public sealed record ConnectionRow(string Peer, TimeSpan Connected, long BytesIn, long BytesOut);

/// <summary>A program's step-by-step help: its name and the lines.</summary>
public sealed record HowTo(string Program, IReadOnlyList<string> Steps);

/// <summary>
/// One network tool's card in Connections (P13): its status sentence and last notice (verbatim from the engine), the
/// address it listens on, the connected programs (read with the <c>connections</c> method on each <c>clients</c>
/// doorbell; nothing is polled on a timer), Copy address, Disconnect all, and for the rigctl server the WSJT-X,
/// Gpredict and fldigi steps from the help pack. Loading it sends nothing. UI thread only.
/// </summary>
public sealed class ConnectionToolViewModel : ObservableObject
{
    private readonly IEngineClient engine;
    private readonly SettingsCatalog catalog;
    private readonly HelpPack help;
    private readonly TimeProvider time;
    private string status = "";
    private string notice = "";
    private string address = "";
    private int clients;
    private int readGeneration;

    public ConnectionToolViewModel(string owner, IEngineClient engine, SettingsCatalog catalog, HelpPack help, TimeProvider time)
    {
        Owner = owner ?? throw new ArgumentNullException(nameof(owner));
        this.engine = engine ?? throw new ArgumentNullException(nameof(engine));
        this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
        this.help = help ?? throw new ArgumentNullException(nameof(help));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        CopyAddressCommand = new RelayCommand(CopyAddress, () => address.Length > 0);
        DisconnectAllCommand = new AsyncRelayCommand(DisconnectAllAsync, () => clients > 0);
        HowToSteps = owner == "Rigctl Server"
            ?
            [
                new HowTo("WSJT-X", help.Lines(HelpKeys.ConnectionsRigctlHowToWsjtxSteps)),
                new HowTo("Gpredict", help.Lines(HelpKeys.ConnectionsRigctlHowToGpredictSteps)),
                new HowTo("fldigi", help.Lines(HelpKeys.ConnectionsRigctlHowToFldigiSteps)),
            ]
            : [];
        ReadAll();
    }

    public string Owner { get; }

    public string Title => Owner;

    /// <summary>The engine's status sentence ("Off.", "Listening on this computer only (127.0.0.1:4532).", …).</summary>
    public string Status
    {
        get => status;
        private set => SetProperty(ref status, value);
    }

    /// <summary>The last notice (a program refused because it is full, a stalled program disconnected), or "".</summary>
    public string Notice
    {
        get => notice;
        private set => SetProperty(ref notice, value);
    }

    /// <summary>The bound address, e.g. <c>127.0.0.1:4532</c>; "" while off.</summary>
    public string Address
    {
        get => address;
        private set
        {
            if (SetProperty(ref address, value))
            {
                CopyAddressCommand.NotifyCanExecuteChanged();
            }
        }
    }

    public int Clients
    {
        get => clients;
        private set
        {
            if (SetProperty(ref clients, value))
            {
                OnPropertyChanged(nameof(NoPrograms));
                DisconnectAllCommand.NotifyCanExecuteChanged();
            }
        }
    }

    /// <summary>"No programs connected." while none is, else "".</summary>
    public string NoPrograms => clients == 0 && Connections.Count == 0 ? help.Text(HelpKeys.ConnectionsNoPrograms) : "";

    /// <summary>True while the tool is on and other computers may connect (the warning stays visible on the card).</summary>
    public bool OpenToNetwork => Bool("enabled") && Bool(LanGuard.Key);

    public ObservableCollection<ConnectionRow> Connections { get; } = [];

    public IRelayCommand CopyAddressCommand { get; }

    public IAsyncRelayCommand DisconnectAllCommand { get; }

    /// <summary>Set by the app; null: Copy address does nothing.</summary>
    public IClipboard? Clipboard { get; set; }

    /// <summary>Posts a short status message (Copy address's "Copied …"); set by the owner of the card.</summary>
    public Action<string>? Said { get; set; }

    /// <summary>The rigctl server's WSJT-X, Gpredict and fldigi steps; empty for other tools.</summary>
    public IReadOnlyList<HowTo> HowToSteps { get; }

    /// <summary>A row as shown: "127.0.0.1:50123, connected 2 min".</summary>
    public string Describe(ConnectionRow r)
    {
        ArgumentNullException.ThrowIfNull(r);
        return help.Text(HelpKeys.ConnectionsConnectedFor).Replace("{peer}", r.Peer, StringComparison.Ordinal)
            .Replace("{time}", Duration(r.Connected), StringComparison.Ordinal);
    }

    /// <summary>"40 s", "2 min", "1 h 5 min".</summary>
    public static string Duration(TimeSpan t) =>
        t.TotalSeconds < 60 ? string.Create(CultureInfo.InvariantCulture, $"{Math.Max(0, (int)t.TotalSeconds)} s")
        : t.TotalHours < 1 ? string.Create(CultureInfo.InvariantCulture, $"{(int)t.TotalMinutes} min")
        : string.Create(CultureInfo.InvariantCulture, $"{(int)t.TotalHours} h {t.Minutes} min");

    /// <summary>A telemetry update of this owner.</summary>
    internal void OnTelemetry(string key, JsonElement v)
    {
        switch (key)
        {
            case "status":
                Status = Str(v);
                RereadIfConnected();
                break;
            case "notice":
                Notice = Str(v);
                RereadIfConnected();
                break;
            case "address":
                Address = Str(v);
                RereadIfConnected();
                break;
            case "clients":
                int n = v.ValueKind == JsonValueKind.Number && v.TryGetInt32(out int c) ? Math.Max(0, c) : 0;
                if (n != clients)
                {
                    Clients = n; // the doorbell may also arrive through the catalog (ReadAll): one read per change
                    _ = ReadConnectionsAsync();
                }

                break;
        }
    }

    /// <summary>
    /// Any other readout of the tool changing (a program replaced by another keeps the count, but the server's status
    /// or notice moves) reads the list again while programs are connected, so the rows never go stale.
    /// </summary>
    private void RereadIfConnected()
    {
        if (clients > 0)
        {
            _ = ReadConnectionsAsync();
        }
    }

    /// <summary>The owner's values changed (enabled, allowLan): the card's warning follows.</summary>
    internal void OnValues() => OnPropertyChanged(nameof(OpenToNetwork));

    /// <summary>Reads every readout again (the owner was replaced).</summary>
    internal void ReadAll()
    {
        Status = Str(catalog.TelemetryOf(new SettingId(Owner, "status")));
        Notice = Str(catalog.TelemetryOf(new SettingId(Owner, "notice")));
        Address = Str(catalog.TelemetryOf(new SettingId(Owner, "address")));
        int was = clients;
        Clients = catalog.TelemetryOf(new SettingId(Owner, "clients")) is { ValueKind: JsonValueKind.Number } c && c.TryGetInt32(out int n) ? Math.Max(0, n) : 0;
        OnPropertyChanged(nameof(OpenToNetwork));
        if (was != clients)
        {
            _ = ReadConnectionsAsync();
        }
    }

    /// <summary>Reads the connected programs (the <c>connections</c> method); only the newest read lands.</summary>
    internal async Task ReadConnectionsAsync()
    {
        int generation = ++readGeneration;
        if (clients == 0)
        {
            Connections.Clear();
            OnPropertyChanged(nameof(NoPrograms));
            return;
        }

        EngineResult<string> r = await engine.CallAsync(Owner, "connections", "{}").ConfigureAwait(true);
        if (generation != readGeneration || !r.Ok)
        {
            return;
        }

        var rows = new List<ConnectionRow>();
        try
        {
            using JsonDocument doc = JsonDocument.Parse(r.Value ?? "");
            if (doc.RootElement.ValueKind == JsonValueKind.Object && doc.RootElement.TryGetProperty("connections", out JsonElement list)
                && list.ValueKind == JsonValueKind.Array)
            {
                foreach (JsonElement c in list.EnumerateArray())
                {
                    if (c.ValueKind != JsonValueKind.Object || !c.TryGetProperty("peer", out JsonElement peer) || peer.ValueKind != JsonValueKind.String)
                    {
                        continue;
                    }

                    rows.Add(new ConnectionRow(peer.GetString()!, TimeSpan.FromMilliseconds(Math.Max(0, Long(c, "sinceMs"))), Long(c, "bytesIn"), Long(c, "bytesOut")));
                }
            }
        }
        catch (JsonException)
        {
            return;
        }

        Connections.Clear();
        foreach (ConnectionRow row in rows)
        {
            Connections.Add(row);
        }

        OnPropertyChanged(nameof(NoPrograms));
    }

    private static long Long(JsonElement o, string key) =>
        o.TryGetProperty(key, out JsonElement v) && v.ValueKind == JsonValueKind.Number && v.TryGetInt64(out long n) ? n : 0;

    private static string Str(JsonElement v) => v.ValueKind == JsonValueKind.String ? v.GetString() ?? "" : "";

    private bool Bool(string key) => catalog.ValueOf(new SettingId(Owner, key)).ValueKind == JsonValueKind.True;

    private void CopyAddress()
    {
        if (address.Length > 0 && Clipboard is { } c)
        {
            c.SetText(address);
            Said?.Invoke(help.Text(HelpKeys.ConnectionsCopied).Replace("{address}", address, StringComparison.Ordinal));
        }
    }

    private async Task DisconnectAllAsync() => await engine.CallAsync(Owner, "disconnectAll", "{}").ConfigureAwait(true);
}

/// <summary>
/// The Connections section (P13, Advanced only): a card per network tool the engine has. When a tool was left open to
/// other computers by an earlier session, a notice says so once at start-up ("Other computers can connect (turned on
/// earlier)."). UI thread only.
/// </summary>
public sealed class ConnectionsViewModel : ObservableObject, IDisposable
{
    public const string TurnedOnEarlierId = "connections-turned-on-earlier";

    private readonly IEngineClient engine;
    private readonly SettingsCatalog catalog;
    private readonly MainViewModel main;
    private readonly TimeProvider time;
    private bool warnedEarlier;
    private IClipboard? clipboard;
    private bool disposed;

    public ConnectionsViewModel(IEngineClient engine, SettingsCatalog catalog, MainViewModel main, TimeProvider time)
    {
        this.engine = engine ?? throw new ArgumentNullException(nameof(engine));
        this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
        this.main = main ?? throw new ArgumentNullException(nameof(main));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        catalog.Changed += OnCatalogChanged;
        main.TelemetryUpdated += OnTelemetry;
        main.PropertyChanged += OnMainChanged;
        Rebuild();
    }

    public ObservableCollection<ConnectionToolViewModel> Tools { get; } = [];

    /// <summary>The section is for Advanced mode only.</summary>
    public bool IsVisible => main.Tier == Tier.Advanced && Tools.Count > 0;

    /// <summary>Set by the app before or after the tools exist: every card copies through it.</summary>
    public IClipboard? Clipboard
    {
        get => clipboard;
        set
        {
            clipboard = value;
            foreach (ConnectionToolViewModel t in Tools)
            {
                t.Clipboard = value;
            }
        }
    }

    public ConnectionToolViewModel? Tool(string owner) => Tools.FirstOrDefault(t => t.Owner == owner);

    public void Dispose()
    {
        if (disposed)
        {
            return;
        }

        disposed = true;
        catalog.Changed -= OnCatalogChanged;
        main.TelemetryUpdated -= OnTelemetry;
        main.PropertyChanged -= OnMainChanged;
    }

    private void Rebuild()
    {
        foreach (string owner in catalog.Owners.Where(o => NetworkOwners.Connections.Contains(o)))
        {
            if (Tool(owner) is null)
            {
                var tool = new ConnectionToolViewModel(owner, engine, catalog, main.Help, time)
                {
                    Clipboard = Clipboard,
                    Said = s => main.Status.PostMessage(s, StatusPriority.Info, TimeSpan.FromSeconds(4)),
                };
                Tools.Add(tool);
                WarnIfOpenedEarlier(tool);
            }
        }

        for (int i = Tools.Count - 1; i >= 0; i--)
        {
            if (!catalog.Owners.Contains(Tools[i].Owner))
            {
                Tools.RemoveAt(i);
            }
        }

        OnPropertyChanged(nameof(IsVisible));
    }

    /// <summary>Ruling I2: a tool the engine loaded on and open to other computers is pointed out once per session.</summary>
    private void WarnIfOpenedEarlier(ConnectionToolViewModel tool)
    {
        if (warnedEarlier || !tool.OpenToNetwork)
        {
            return;
        }

        warnedEarlier = true;
        main.Notifications.Show(new ShellNotification(TurnedOnEarlierId, NotificationSeverity.Warning, tool.Title,
            main.Help.Text(HelpKeys.ConnectionsTurnedOnEarlier), []));
    }

    private void OnTelemetry(SettingId id, JsonElement v)
    {
        if (!disposed && NetworkOwners.Connections.Contains(id.Owner))
        {
            Tool(id.Owner)?.OnTelemetry(id.Key, v);
        }
    }

    private void OnCatalogChanged(SettingsCatalogChange c)
    {
        if (disposed || !NetworkOwners.Connections.Contains(c.Owner))
        {
            return;
        }

        switch (c.Kind)
        {
            case SettingsChangeKind.OwnerRemoved:
            case SettingsChangeKind.OwnerReplaced:
                Rebuild();
                Tool(c.Owner)?.ReadAll();
                break;
            case SettingsChangeKind.Values:
                Tool(c.Owner)?.OnValues();
                break;
            case SettingsChangeKind.Telemetry:
                Tool(c.Owner)?.ReadAll(); // the readouts the sync loaded (the first "Off.", for one)
                break;
        }
    }

    private void OnMainChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(MainViewModel.Tier))
        {
            OnPropertyChanged(nameof(IsVisible));
        }
    }
}
