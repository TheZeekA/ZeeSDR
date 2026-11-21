// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Connections;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.ViewModels;
using static ZeeSDR.Shell.Tests.MainViewModelTests;

namespace ZeeSDR.Shell.Tests;

/// <summary>The Connections section (Phase 3b Task 18-lite) over the fake engine's Rigctl Server.</summary>
[TestClass]
public class ConnectionsViewModelTests
{
    private const string Rigctl = "Rigctl Server";

    public TestContext TestContext { get; set; } = null!;

    private static void Telemetry(MainRig rig, string key, string json) =>
        rig.Engine.Emit(new EngineEvent(EngineEventType.Telemetry, Rigctl, "{\"owner\":\"" + Rigctl + "\",\"key\":\"" + key + "\",\"value\":" + json + "}"));

    private sealed class FakeClipboard : IClipboard
    {
        public string? Text { get; private set; }

        public void SetText(string text) => Text = text;
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void LanGuardConfirmsOnlyTurningOn()
    {
        var lan = new SettingId(Rigctl, "allowLan");
        Assert.IsTrue(LanGuard.NeedsConfirmation(lan, "true"));
        Assert.IsFalse(LanGuard.NeedsConfirmation(lan, "false"));
        Assert.IsFalse(LanGuard.NeedsConfirmation(new SettingId(Rigctl, "enabled"), "true"), "another key");
        Assert.IsTrue(LanGuard.NeedsConfirmation(new SettingId("IQ Exporter", "allowLan"), "true"), "any network owner");
        Assert.IsTrue(LanGuard.NeedsConfirmation(new SettingId("sink.Radio.Network", "allowLan"), "true"), "a network sink");
        Assert.IsTrue(LanGuard.NeedsConfirmation(new SettingId("Radio", "allowLan"), "true"), "any owner's allowLan (security review M2)");
        Assert.IsFalse(LanGuard.NeedsConfirmation(lan, "{"), "not JSON");
        Assert.IsTrue(NetworkOwners.IsGuarded(new SettingId(Rigctl, "port")));
        Assert.IsFalse(NetworkOwners.IsGuarded(new SettingId(Rigctl, "vfo")));
        Assert.IsFalse(NetworkOwners.IsNetworkSink("sink..Network"));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void HiddenInSimpleAndHowToSteps()
    {
        using var rig = new MainRig(TestContext);
        rig.Init();
        ConnectionsViewModel c = rig.Main.Connections;
        ConnectionToolViewModel tool = c.Tool(Rigctl)!;
        Assert.IsFalse(c.IsVisible, "Simple");
        rig.Complete(rig.Main.SetTierAsync(Tier.Advanced));
        Assert.IsTrue(c.IsVisible);
        CollectionAssert.AreEqual((string[])["WSJT-X", "Gpredict", "fldigi"], tool.HowToSteps.Select(h => h.Program).ToArray());
        foreach (HowTo h in tool.HowToSteps)
        {
            Assert.IsTrue(h.Steps.Any(s => s.Contains("127.0.0.1", StringComparison.Ordinal)), h.Program);
            Assert.IsFalse(h.Steps.Any(s => s.Contains("localhost", StringComparison.OrdinalIgnoreCase)), h.Program + ": never localhost");
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void LoadingSendsNothing()
    {
        using var rig = new MainRig(TestContext);
        rig.Init();
        Assert.IsNotNull(rig.Main.Connections.Tool(Rigctl));
        Assert.AreEqual(0, rig.Engine.Calls.Count(s => s.Contains(Rigctl, StringComparison.Ordinal) && !s.StartsWith("Get", StringComparison.Ordinal)),
            string.Join(" | ", rig.Engine.Calls));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void StatusNoticeAndRowsFollowTheDoorbell()
    {
        using var rig = new MainRig(TestContext);
        int calls = 0;
        rig.Engine.Methods[(Rigctl, "connections")] = _ =>
        {
            calls++;
            return new EngineResult<string>(EngineStatus.Ok, "",
                "{\"connections\":[{\"peer\":\"127.0.0.1:50123\",\"sinceMs\":125000,\"bytesIn\":10,\"bytesOut\":20},{\"peer\":\"127.0.0.1:50124\",\"sinceMs\":4000,\"bytesIn\":1,\"bytesOut\":2}]}");
        };
        rig.Init();
        ConnectionToolViewModel tool = rig.Main.Connections.Tool(Rigctl)!;
        Assert.AreEqual(rig.Main.Help.Text(HelpKeys.ConnectionsNoPrograms), tool.NoPrograms);

        const string status = "Listening on this computer only (127.0.0.1:4532).";
        Telemetry(rig, "status", "\"" + status + "\"");
        Telemetry(rig, "address", "\"127.0.0.1:4532\"");
        Telemetry(rig, "notice", "\"A program tried to connect, but 4 are already connected.\"");
        Assert.AreEqual(status, tool.Status, "verbatim");
        Assert.AreEqual("A program tried to connect, but 4 are already connected.", tool.Notice);

        Telemetry(rig, "clients", "2");
        rig.Ui.RunAll();
        Assert.AreEqual(1, calls, "one read per doorbell");
        Assert.HasCount(2, tool.Connections);
        Assert.AreEqual("127.0.0.1:50123", tool.Connections[0].Peer);
        Assert.AreEqual(TimeSpan.FromSeconds(125), tool.Connections[0].Connected);
        Assert.AreEqual("127.0.0.1:50123, connected 2 min", tool.Describe(tool.Connections[0]));
        Assert.AreEqual("", tool.NoPrograms);

        // One program left as another came: the doorbell rings with the same count, and the list is read again (M5).
        Telemetry(rig, "clients", "2");
        rig.Ui.RunAll();
        Assert.AreEqual(2, calls, "every doorbell reads the list");

        Telemetry(rig, "clients", "0");
        rig.Ui.RunAll();
        Assert.AreEqual(2, calls, "no read for none");
        Assert.IsEmpty(tool.Connections);
        Telemetry(rig, "status", "\"Off.\"");
        Assert.AreEqual(2, calls, "nothing to read with none connected");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void CopyAddressCopiesBoundAddress()
    {
        using var rig = new MainRig(TestContext);
        rig.Init();
        var clip = new FakeClipboard();
        rig.Main.Connections.Clipboard = clip;
        ConnectionToolViewModel tool = rig.Main.Connections.Tool(Rigctl)!;
        Assert.IsFalse(tool.CopyAddressCommand.CanExecute(null), "off: nothing to copy");
        Telemetry(rig, "address", "\"127.0.0.1:4532\"");
        tool.CopyAddressCommand.Execute(null);
        Assert.AreEqual("127.0.0.1:4532", clip.Text);
    }

    /// <summary>
    /// Ruling I2 for an owner that registers after start-up: a stream's output switched to the network audio sink
    /// (<c>sink.Radio 2.Network</c>) that an earlier session left open to other computers is pointed out, once.
    /// </summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NetworkSinkRegisteredLaterIsPointedOut()
    {
        using var rig = new MainRig(TestContext);
        rig.Init();
        Assert.IsFalse(rig.Main.Notifications.Visible.Any(x => x.Id == ConnectionsViewModel.TurnedOnEarlierId));

        void Register(string owner, bool lan)
        {
            SettingDescriptor[] d = [.. rig.Catalog.SettingsOf(Rigctl).Where(x => x.Id.Key is "enabled" or "allowLan" or "port")
                .Select(x => x with { Id = new SettingId(owner, x.Id.Key) })];
            using var v = System.Text.Json.JsonDocument.Parse("{\"enabled\": true, \"allowLan\": " + (lan ? "true" : "false") + ", \"port\": 7355}");
            rig.Catalog.ReplaceOwner(owner, d, v.RootElement.EnumerateObject().ToDictionary(p => p.Name, p => p.Value.Clone()));
        }

        Register("sink.Radio.Network", lan: false);
        Assert.IsFalse(rig.Main.Notifications.Visible.Any(x => x.Id == ConnectionsViewModel.TurnedOnEarlierId), "not open to other computers");

        Register("sink.Radio 2.Network", lan: true);
        ShellNotification n = rig.Main.Notifications.Visible.Single(x => x.Id == ConnectionsViewModel.TurnedOnEarlierId);
        Assert.AreEqual("Network sound output (Radio 2)", n.Title);
        Assert.AreEqual("Other computers can connect (turned on earlier).", n.Message);
        Assert.IsNull(rig.Main.Connections.Tool("sink.Radio 2.Network"), "a sink has no card: it sits in Audio");

        rig.Main.Notifications.Dismiss(ConnectionsViewModel.TurnedOnEarlierId);
        rig.Catalog.RemoveOwner("sink.Radio 2.Network");
        Register("sink.Radio 2.Network", lan: true); // switched away and back: the user has seen it this session
        Assert.IsFalse(rig.Main.Notifications.Visible.Any(x => x.Id == ConnectionsViewModel.TurnedOnEarlierId), "once per owner");
    }

    /// <summary>Ruling I2: a tool the engine loaded on and open to other computers is pointed out once.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void TurnedOnEarlierNotice()
    {
        using var rig = new MainRig(TestContext, e =>
        {
            Assert.IsTrue(e.SetValueAsync(Rigctl, "enabled", "true").GetAwaiter().GetResult().Ok);
            Assert.IsTrue(e.SetValueAsync(Rigctl, "allowLan", "true").GetAwaiter().GetResult().Ok);
        });
        rig.Init();
        ShellNotification? n = rig.Main.Notifications.Visible.FirstOrDefault(x => x.Id == ConnectionsViewModel.TurnedOnEarlierId);
        Assert.IsNotNull(n, "the notice shows");
        Assert.AreEqual("Other computers can connect (turned on earlier).", n.Message);
        Assert.IsTrue(rig.Main.Connections.Tool(Rigctl)!.OpenToNetwork);
    }

    private const string Iq = "IQ Exporter";

    private static void IqTelemetry(MainRig rig, string key, string json) =>
        rig.Engine.Emit(new EngineEvent(EngineEventType.Telemetry, Iq, "{\"owner\":\"" + Iq + "\",\"key\":\"" + key + "\",\"value\":" + json + "}"));

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void IqExporterCardExplainsItselfAndHasTwoHowTos()
    {
        using var rig = new MainRig(TestContext);
        rig.Init();
        rig.Complete(rig.Main.SetTierAsync(Tier.Advanced));
        ConnectionToolViewModel tool = rig.Main.Connections.Tool(Iq)!;
        Assert.IsNotNull(tool, "the engine has an IQ Exporter");
        Assert.AreEqual("Send raw signal to another program", tool.Title);
        Assert.Contains("raw signal", tool.Explanation, StringComparison.Ordinal);
        Assert.Contains("off until you turn it on", tool.Explanation, StringComparison.Ordinal);
        Assert.HasCount(2, tool.HowToSteps);
        Assert.AreEqual("How to use the raw signal", tool.HowToTitle);
        Assert.IsTrue(tool.HowToSteps[0].Steps.Any(s => s.Contains("127.0.0.1", StringComparison.Ordinal)));
        Assert.IsFalse(tool.HowToSteps.SelectMany(h => h.Steps).Any(s => s.Contains("localhost", StringComparison.OrdinalIgnoreCase)));
        Assert.AreEqual("", rig.Main.Connections.Tool(Rigctl)!.Explanation, "only the IQ exporter explains itself");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void IqExporterShowsRateEstimateAndDropped()
    {
        using var rig = new MainRig(TestContext);
        int estimates = 0;
        rig.Engine.Methods[(Iq, "estimate")] = _ =>
        {
            estimates++;
            return new EngineResult<string>(EngineStatus.Ok, "", "{\"bytesPerSecond\":4096000,\"text\":\"about 4.1 MB/s, 33 Mbit/s\"}");
        };
        rig.Init();
        rig.Ui.RunAll();
        ConnectionToolViewModel tool = rig.Main.Connections.Tool(Iq)!;
        Assert.AreEqual("This needs about 4.1 MB/s, 33 Mbit/s.", tool.BandwidthText);
        int before = estimates;
        Assert.IsGreaterThan(0, before);

        IqTelemetry(rig, "bytesPerSecond", "2048000");
        rig.Ui.RunAll();
        Assert.AreEqual("Data rate: 2 MB/s", tool.DataRateText);
        Assert.AreEqual(before + 1, estimates, "a changed rate asks for a new estimate");
        IqTelemetry(rig, "bytesPerSecond", "0");
        Assert.AreEqual("", tool.DataRateText);

        Assert.AreEqual("Nothing thrown away.", tool.DroppedText);
        IqTelemetry(rig, "droppedBytes", "1500000");
        Assert.AreEqual("1.5 MB of signal thrown away because a program or the network was too slow.", tool.DroppedText);
        IqTelemetry(rig, "droppedBytes", "0");
        Assert.AreEqual("Nothing thrown away.", tool.DroppedText);
        Assert.AreEqual("", rig.Main.Connections.Tool(Rigctl)!.DroppedText, "rigctl has no such line");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void IqExporterRowsFollowTheDoorbellAndCopyAddress()
    {
        using var rig = new MainRig(TestContext);
        rig.Engine.Methods[(Iq, "connections")] = _ => new EngineResult<string>(EngineStatus.Ok, "",
            "{\"connections\":[{\"peer\":\"127.0.0.1:50999\",\"sinceMs\":3000,\"bytesIn\":0,\"bytesOut\":900}]}");
        rig.Init();
        var clip = new FakeClipboard();
        rig.Main.Connections.Clipboard = clip;
        ConnectionToolViewModel tool = rig.Main.Connections.Tool(Iq)!;
        IqTelemetry(rig, "address", "\"127.0.0.1:1234\"");
        IqTelemetry(rig, "clients", "1");
        rig.Ui.RunAll();
        Assert.HasCount(1, tool.Connections);
        Assert.AreEqual("127.0.0.1:50999, connected 3 s", tool.Describe(tool.Connections[0]));
        tool.CopyAddressCommand.Execute(null);
        Assert.AreEqual("127.0.0.1:1234", clip.Text);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SizeFormatsBytes()
    {
        Assert.AreEqual("900 B", ConnectionToolViewModel.Size(900));
        Assert.AreEqual("12 KB", ConnectionToolViewModel.Size(12000));
        Assert.AreEqual("4.1 MB", ConnectionToolViewModel.Size(4096000));
        Assert.AreEqual("1.2 GB", ConnectionToolViewModel.Size(1.2e9));
    }
}
