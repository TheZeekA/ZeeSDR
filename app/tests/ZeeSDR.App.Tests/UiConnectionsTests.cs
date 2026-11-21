// SPDX-License-Identifier: GPL-3.0-or-later
using System.Net;
using System.Net.Sockets;
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Definitions;

namespace ZeeSDR.App.Tests;

/// <summary>
/// The Connections section and the LAN warning in the real window (Phase 3b Task 19). Ruling B4: every session that
/// turns on "Allow other computers" binds 127.0.0.2 through ZEESDR_TEST_NETWORK_BIND, so no test ever listens on a
/// non-loopback address (and no firewall prompt appears).
/// </summary>
[TestClass]
public sealed class UiConnectionsTests
{
    private const string Rigctl = "Rigctl Server";
    private static readonly TimeSpan FindTimeout = UiPaletteTests.FindTimeout;
    private static readonly TimeSpan ReactTimeout = UiPaletteTests.ReactTimeout;
    private static readonly Dictionary<string, string> LoopbackOnly = new() { ["ZEESDR_TEST_NETWORK_BIND"] = "127.0.0.2" };

    public TestContext TestContext { get; set; } = null!;

    private static int FreePort()
    {
        var l = new TcpListener(IPAddress.Loopback, 0);
        l.Start();
        int port = ((IPEndPoint)l.LocalEndpoint).Port;
        l.Stop();
        return port;
    }

    private static AutomationElement Control(UiSession s, string key)
    {
        AutomationElement row = s.Find(AutomationIds.Setting(Rigctl, key), FindTimeout);
        return row.FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.SettingControl))
            ?? throw new AssertFailedException($"the {key} row has no control");
    }

    private static bool IsOn(AutomationElement toggle) => toggle.Patterns.Toggle.Pattern.ToggleState.Value == ToggleState.On;

    /// <summary>Turns the server on at a free port (Advanced must be showing).</summary>
    private static int TurnOn(UiSession s)
    {
        int port = FreePort();
        Control(s, "port").Patterns.RangeValue.Pattern.SetValue(port);
        AutomationElement enabled = Control(s, "enabled");
        enabled.Patterns.Toggle.Pattern.Toggle();
        s.WaitUntil(() => Status(s).Contains($":{port}", StringComparison.Ordinal), ReactTimeout, $"the server to listen on {port} (status '{Status(s)}')");
        return port;
    }

    private static string Status(UiSession s) => s.TryFindAnywhere(AutomationIds.ConnectionStatus(Rigctl))?.Properties.Name.ValueOrDefault ?? "";

    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void HiddenInSimpleShownInAdvanced()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        Assert.IsNull(s.TryFindAnywhere(AutomationIds.ConnectionsSection), "Simple");
        UiToolbar.SetTier(s, "Advanced");
        s.FindAnywhere(AutomationIds.ConnectionsSection, FindTimeout);
        s.WaitUntil(() => Status(s) == "Off.", ReactTimeout, $"the status 'Off.' (reads '{Status(s)}')");
        AutomationElement howTo = s.FindAnywhere(AutomationIds.ConnectionHowTo(Rigctl), FindTimeout);
        howTo.Patterns.ExpandCollapse.Pattern.Expand();
        s.WaitUntil(() => howTo.FindFirstDescendant(cf => cf.ByName("WSJT-X")) is not null, ReactTimeout, "the WSJT-X steps");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    /// <summary>"Allow other computers" asks first: Cancel keeps it off, Confirm turns it on and the status says so.</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void LanToggleAsksFirst()
    {
        UiSession.RequireDesktop();
#if !DEBUG
        // Security review I2: only a Debug (testing) engine honours ZEESDR_TEST_NETWORK_BIND; a Release engine would
        // bind 0.0.0.0. This test never runs against one.
        Assert.Inconclusive("needs a Debug build: only its engine binds 127.0.0.2 for \"Allow other computers\"");
#endif
        using UiSession s = UiSession.Start("", TestContext.CancellationToken, environment: LoopbackOnly);
        UiToolbar.WaitReady(s);
        UiToolbar.SetTier(s, "Advanced");
        TurnOn(s);

        AutomationElement lan = Control(s, "allowLan");
        lan.Patterns.Toggle.Pattern.Toggle();
        s.FindAnywhere(AutomationIds.LanWarningDialog, FindTimeout);
        AutomationElement text = s.FindAnywhere(AutomationIds.LanWarningText, FindTimeout);
        StringAssert.StartsWith(text.Name, "Other computers on your network will be able to connect to this program and control your radio. There is no password.");
        s.FindAnywhere(AutomationIds.LanWarningCancel, FindTimeout).Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => s.TryFindAnywhere(AutomationIds.LanWarningDialog) is null, ReactTimeout, "the warning to close");
        s.WaitUntil(() => !IsOn(Control(s, "allowLan")), ReactTimeout, "the toggle to be off after Cancel");
        Assert.IsFalse(Status(s).Contains("Anyone on your network", StringComparison.Ordinal), Status(s));

        Control(s, "allowLan").Patterns.Toggle.Pattern.Toggle();
        AutomationElement again = s.FindAnywhere(AutomationIds.LanWarningDialog, FindTimeout); // asks again
        AutomationElement? confirm = null;
        try
        {
            // By its id, or by the template part's own name (UI Automation can keep the first id it read for a part).
            s.WaitUntil(() => (confirm = s.TryFindAnywhere(AutomationIds.LanWarningConfirm)
                ?? again.FindFirstDescendant(cf => cf.ByAutomationId("PrimaryButton").And(cf.ByControlType(ControlType.Button)))) is not null, FindTimeout, "the Confirm button");
        }
        catch (Exception e) when (e is not OperationCanceledException)
        {
            string buttons = string.Join(", ", again.FindAllDescendants(cf => cf.ByControlType(ControlType.Button)).Select(b => $"{b.Properties.AutomationId.ValueOrDefault}/{b.Properties.Name.ValueOrDefault}"));
            throw new AssertFailedException($"no Confirm button; the dialog's buttons: {buttons}\n{LogTail(s)}", e);
        }

        confirm!.Patterns.Invoke.Pattern.Invoke();
        s.WaitUntil(() => Status(s).Contains("Anyone on your network", StringComparison.Ordinal), ReactTimeout, $"the status after Confirm (reads '{Status(s)}')");
        Assert.IsTrue(IsOn(Control(s, "allowLan")));
        string address = s.FindAnywhere(AutomationIds.ConnectionAddress(Rigctl), FindTimeout).Properties.Name.ValueOrDefault ?? "";
        StringAssert.StartsWith(address, "127.0.0.2:", "the test bind override, never a real network address");
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    /// <summary>
    /// The "Send raw signal to another program" card (IQ exporter): plain-language explanation, the bandwidth sentence,
    /// the dropped line and the how-to are there for a beginner; turning it on at a free port lists a connected program.
    /// </summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void IqExporterCardExplainsAndListsAProgram()
    {
        UiSession.RequireDesktop();
        const string iq = "IQ Exporter";
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        UiToolbar.SetTier(s, "Advanced");
        AutomationElement card = s.FindAnywhere(AutomationIds.ConnectionTool(iq), FindTimeout);
        Assert.AreEqual("Send raw signal to another program", card.Name);
        AutomationElement explain = s.FindAnywhere(AutomationIds.ConnectionExplain(iq), FindTimeout);
        StringAssert.Contains(explain.Name, "off until you turn it on");
        s.WaitUntil(() => (s.TryFindAnywhere(AutomationIds.ConnectionBandwidth(iq))?.Name ?? "").StartsWith("This needs", StringComparison.Ordinal),
            ReactTimeout, "the bandwidth sentence");
        s.WaitUntil(() => (s.TryFindAnywhere(AutomationIds.ConnectionDropped(iq))?.Name ?? "") == "Nothing thrown away.", ReactTimeout, "the dropped line");
        AutomationElement howTo = s.FindAnywhere(AutomationIds.ConnectionHowTo(iq), FindTimeout);
        howTo.Patterns.ExpandCollapse.Pattern.Expand();
        s.WaitUntil(() => howTo.FindFirstDescendant(cf => cf.ByName("A program on this computer")) is not null, ReactTimeout, "the how-to steps");

        int port = FreePort();
        AutomationElement Ctl(string key) => s.Find(AutomationIds.Setting(iq, key), FindTimeout)
            .FindFirstDescendant(cf => cf.ByAutomationId(AutomationIds.SettingControl)) ?? throw new AssertFailedException($"the {key} row has no control");
        Ctl("port").Patterns.RangeValue.Pattern.SetValue(port);
        Ctl("enabled").Patterns.Toggle.Pattern.Toggle();
        string StatusOf() => s.TryFindAnywhere(AutomationIds.ConnectionStatus(iq))?.Properties.Name.ValueOrDefault ?? "";
        s.WaitUntil(() => StatusOf().Contains($":{port}", StringComparison.Ordinal), ReactTimeout, $"the exporter to listen on {port} (status '{StatusOf()}')");
        using var client = new TcpClient();
        client.Connect(IPAddress.Loopback, port);
        AutomationElement list = s.FindAnywhere(AutomationIds.ConnectionList(iq), FindTimeout);
        s.WaitUntil(() => list.FindFirstDescendant(cf => cf.ByControlType(ControlType.Text))?.Name?.StartsWith("127.0.0.1:", StringComparison.Ordinal) == true,
            ReactTimeout, "the program in the list");
        client.Close();
        Ctl("enabled").Patterns.Toggle.Pattern.Toggle();
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    /// <summary>A program connected from this computer shows in the card's list.</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void StatusShowsConnectedProgram()
    {
        UiSession.RequireDesktop();
        using UiSession s = UiSession.Start("", TestContext.CancellationToken);
        UiToolbar.WaitReady(s);
        UiToolbar.SetTier(s, "Advanced");
        int port = TurnOn(s);
        using var client = new TcpClient();
        client.Connect(IPAddress.Loopback, port);
        AutomationElement list = s.FindAnywhere(AutomationIds.ConnectionList(Rigctl), FindTimeout);
        s.WaitUntil(() => list.FindFirstDescendant(cf => cf.ByControlType(ControlType.Text))?.Name?.StartsWith("127.0.0.1:", StringComparison.Ordinal) == true,
            ReactTimeout, "the program in the list");
        client.Close();
        Assert.AreEqual(0, s.Close(), "exit code after closing");
    }

    /// <summary>Closing the window with a program connected exits 0 and leaves the port free.</summary>
    [TestMethod]
    [Timeout(180000, CooperativeCancellation = true)]
    public void CloseWithRigctlClientConnectedExitsZero()
    {
        UiSession.RequireDesktop();
        int port;
        using var client = new TcpClient();
        using (UiSession s = UiSession.Start("", TestContext.CancellationToken))
        {
            UiToolbar.WaitReady(s);
            UiToolbar.SetTier(s, "Advanced");
            port = TurnOn(s);
            client.Connect(IPAddress.Loopback, port);
            client.GetStream().Write("f\n"u8);
            Assert.AreEqual(0, s.Close(), "exit code with a program connected");
        }

        var again = new TcpListener(IPAddress.Loopback, port);
        again.Start(); // the port is free again
        again.Stop();
    }

    private static string LogTail(UiSession s)
    {
        string dir = Path.Combine(s.ConfigRoot, "logs");
        string? file = Directory.Exists(dir) ? Directory.GetFiles(dir).OrderByDescending(File.GetLastWriteTimeUtc).FirstOrDefault() : null;
        if (file is null)
        {
            return "(no log)";
        }

        using var fs = new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
        using var r = new StreamReader(fs);
        return string.Join("\n", r.ReadToEnd().Split('\n').TakeLast(20));
    }
}