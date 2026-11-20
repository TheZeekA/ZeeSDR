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
