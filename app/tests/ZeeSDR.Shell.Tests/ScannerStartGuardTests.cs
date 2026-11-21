// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Scanning;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Tests;

/// <summary>
/// Owner bug (0.2.0-beta.5, "Start Scanner after VOR"): the scanner must never scan with a decoder's VFO. A decoder
/// receiver is never offered, can't be chosen, and a start with one set first goes back to the selected receiver.
/// </summary>
[TestClass]
public class ScannerStartGuardTests
{
    private sealed class Recorder : ISettingBackend
    {
        public List<string> Calls { get; } = [];

        public EngineResult StartResult { get; set; } = EngineResult.Success;

        public void Set(SettingId id, string json, Action<EngineResult> done)
        {
            Calls.Add($"Set({id.Owner}/{id.Key}, {json})");
            done(EngineResult.Success);
        }

        public Task<EngineResult> InvokeAsync(SettingId id)
        {
            Calls.Add($"Invoke({id.Owner}/{id.Key})");
            return Task.FromResult(StartResult);
        }
    }

    private static SettingsCatalog Catalog(string vfo)
    {
        var c = new SettingsCatalog();
        SettingDescriptor d = TierFilterTests.Get("Scanner", "vfo");
        SettingDescriptor start = TierFilterTests.Get("Scanner", "start");
        using var v = JsonDocument.Parse(JsonSerializer.Serialize(vfo));
        c.ReplaceOwner("Scanner", [d, start], new Dictionary<string, JsonElement> { ["vfo"] = v.RootElement.Clone() });
        return c;
    }

    private static readonly string[] RangeKeys = ["vfo", "target", "startHz", "stopHz", "start"];

    private static SettingsCatalog RangeCatalog(double start, double stop, string target = "range")
    {
        var c = new SettingsCatalog();
        SettingDescriptor[] d = [.. RangeKeys.Select(k => TierFilterTests.Get("Scanner", k))];
        using var v = JsonDocument.Parse(
            $"{{\"vfo\":\"\",\"target\":\"{target}\",\"startHz\":{start.ToString(System.Globalization.CultureInfo.InvariantCulture)},\"stopHz\":{stop.ToString(System.Globalization.CultureInfo.InvariantCulture)}}}");
        c.ReplaceOwner("Scanner", d, v.RootElement.EnumerateObject().ToDictionary(p => p.Name, p => p.Value.Clone()));
        return c;
    }

    /// <summary>
    /// Owner bug (0.2.0-beta.5): "Start Scanner after VOR" scanned the old 74–76 MHz range, not the band they were on. A
    /// range the user never set by hand follows the preset in use when the scan starts, and the status says which band.
    /// </summary>
    [TestMethod]
    public void UntouchedRangeFollowsThePresetsBand()
    {
        var inner = new Recorder();
        var said = new List<string>();
        var guard = new ScannerStartGuard(inner, RangeCatalog(74_000_000, 76_000_000))
        {
            CurrentBand = () => (108_000_000, 117_950_000, "Airport beacons (VOR)"),
            RangeSetByHand = () => false,
            Said = said.Add,
        };
        guard.InvokeAsync(new SettingId("Scanner", "start")).GetAwaiter().GetResult();
        CollectionAssert.AreEqual((string[])["Set(Scanner/startHz, 108000000)", "Set(Scanner/stopHz, 117950000)", "Invoke(Scanner/start)"], inner.Calls);
        CollectionAssert.AreEqual((string[])["Scanning the Airport beacons (VOR) band: 108.000–117.950 MHz."], said);
    }

    [TestMethod]
    public void RangeSetByHandIsKept()
    {
        var inner = new Recorder();
        bool byHand = false;
        var guard = new ScannerStartGuard(inner, RangeCatalog(74_000_000, 76_000_000))
        {
            CurrentBand = () => (108_000_000, 117_950_000, "Airport beacons (VOR)"),
            RangeSetByHand = () => byHand,
            RangeChangedByHand = () => byHand = true,
        };
        guard.Set(new SettingId("Scanner", "startHz"), "74000000", _ => { });
        Assert.IsTrue(byHand, "a range edit in the panel counts as by hand");
        inner.Calls.Clear();
        guard.InvokeAsync(new SettingId("Scanner", "start")).GetAwaiter().GetResult();
        CollectionAssert.AreEqual((string[])["Invoke(Scanner/start)"], inner.Calls, "the user's own range is scanned");
    }

    [TestMethod]
    public void NoPresetOrListScanLeavesTheRange()
    {
        var inner = new Recorder();
        var guard = new ScannerStartGuard(inner, RangeCatalog(74_000_000, 76_000_000)) { CurrentBand = () => null, RangeSetByHand = () => false };
        guard.InvokeAsync(new SettingId("Scanner", "start")).GetAwaiter().GetResult();
        var list = new ScannerStartGuard(inner, RangeCatalog(74_000_000, 76_000_000, "list"))
        {
            CurrentBand = () => (108_000_000, 117_950_000, "VOR"),
            RangeSetByHand = () => false,
        };
        list.InvokeAsync(new SettingId("Scanner", "start")).GetAwaiter().GetResult();
        CollectionAssert.AreEqual((string[])["Invoke(Scanner/start)", "Invoke(Scanner/start)"], inner.Calls);
    }

    [TestMethod]
    public void StartWithADecoderReceiverGoesBackToTheSelectedOne()
    {
        var inner = new Recorder();
        var guard = new ScannerStartGuard(inner, Catalog("VOR Receiver"));
        EngineResult r = guard.InvokeAsync(new SettingId("Scanner", "start")).GetAwaiter().GetResult();
        Assert.IsTrue(r.Ok);
        CollectionAssert.AreEqual((string[])["Set(Scanner/vfo, \"\")", "Invoke(Scanner/start)"], inner.Calls);
    }

    [TestMethod]
    public void StartWithARadioIsUntouched()
    {
        var inner = new Recorder();
        var guard = new ScannerStartGuard(inner, Catalog("Radio 2"));
        guard.InvokeAsync(new SettingId("Scanner", "start")).GetAwaiter().GetResult();
        guard.InvokeAsync(new SettingId("Scanner", "stop")).GetAwaiter().GetResult();
        CollectionAssert.AreEqual((string[])["Invoke(Scanner/start)", "Invoke(Scanner/stop)"], inner.Calls);
    }

    [TestMethod]
    public void ADecoderReceiverCantBeChosen()
    {
        var inner = new Recorder();
        var guard = new ScannerStartGuard(inner, Catalog(""));
        EngineResult? got = null;
        guard.Set(new SettingId("Scanner", "vfo"), "\"Pager Decoder\"", r => got = r);
        Assert.IsFalse(got!.Value.Ok);
        StringAssert.Contains(got.Value.Message, "decoder");
        Assert.IsEmpty(inner.Calls);
        guard.Set(new SettingId("Scanner", "vfo"), "\"Radio 2\"", r => got = r);
        Assert.IsTrue(got!.Value.Ok);
    }

    [TestMethod]
    public void RefusalWithoutWordsStillSaysSomething()
    {
        var inner = new Recorder { StartResult = new EngineResult(EngineStatus.Rejected, "") };
        var guard = new ScannerStartGuard(inner, Catalog(""));
        EngineResult r = guard.InvokeAsync(new SettingId("Scanner", "start")).GetAwaiter().GetResult();
        Assert.IsFalse(r.Ok);
        Assert.AreEqual(ScannerStartGuard.CouldNotStart, r.Message);
        inner.StartResult = new EngineResult(EngineStatus.Rejected, "Press Start first: the scanner needs the radio running.");
        Assert.AreEqual("Press Start first: the scanner needs the radio running.",
            guard.InvokeAsync(new SettingId("Scanner", "start")).GetAwaiter().GetResult().Message, "the engine's own sentence");
    }

    [TestMethod]
    public void DecoderReceiversAreNotOffered()
    {
        SettingDescriptor d = TierFilterTests.Get("Scanner", "vfo") with
        {
            Options = [new("", "The selected receiver", ""), new("Radio", "Radio", ""), new("VOR Receiver", "VOR Receiver", ""), new("Pager Decoder", "Pager Decoder", "")],
        };
        CollectionAssert.AreEqual((string[])["", "Radio"], ScannerStartGuard.Offered(d).Options.Select(o => o.Value).ToArray());
        SettingDescriptor other = TierFilterTests.Get("Scanner", "levelMode");
        Assert.AreSame(other, ScannerStartGuard.Offered(other));
    }
}
