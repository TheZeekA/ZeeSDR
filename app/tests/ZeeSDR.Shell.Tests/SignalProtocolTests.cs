// SPDX-License-Identifier: GPL-3.0-or-later
using System.Globalization;
using System.Text;
using ZeeSDR.Shell.Signals;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class SignalProtocolTests
{
    private const string Example = """
        {"seq": 17, "centerHz": 100000000, "sampleRate": 2400000, "noiseFloorDb": -92.5,
         "signals": [{"id": 4, "hz": 100200000, "bandwidthHz": 175000, "peakDb": -41.2, "snrDb": 51.3,
                      "active": true, "ageMs": 5250}]}
        """;

    private static string Signal(string? id = "4", string hz = "100200000", string bw = "175000", string snr = "30") =>
        "{" + (id is null ? "" : $"\"id\":{id},") + $"\"hz\":{hz},\"bandwidthHz\":{bw},\"peakDb\":-40,\"snrDb\":{snr},\"active\":true,\"ageMs\":10}}";

    private static string Reply(params string[] signals) => "{\"seq\":1,\"centerHz\":1e8,\"sampleRate\":2400000,\"noiseFloorDb\":null,\"signals\":[" + string.Join(",", signals) + "]}";

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ParsesContractExample()
    {
        Assert.IsTrue(SignalProtocol.TryParse(Example, out SignalSnapshot s, out int dropped));
        Assert.AreEqual(0, dropped);
        Assert.AreEqual(17L, s.Seq);
        Assert.AreEqual(100_000_000d, s.CenterHz);
        Assert.AreEqual(2_400_000d, s.SampleRate);
        Assert.AreEqual(-92.5f, s.NoiseFloorDb);
        DetectedSignal d = s.Signals.Single();
        Assert.AreEqual(new DetectedSignal(4, 100_200_000, 175_000, -41.2f, 51.3f, true, 5250), d);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void NullNoiseFloorAndDisabledReply()
    {
        Assert.IsTrue(SignalProtocol.TryParse(Reply(Signal()), out SignalSnapshot s, out _));
        Assert.IsNull(s.NoiseFloorDb);
        Assert.IsTrue(SignalProtocol.TryParse("{\"seq\":9,\"signals\":[]}", out SignalSnapshot off, out int dropped));
        Assert.AreEqual(9L, off.Seq);
        Assert.IsEmpty(off.Signals);
        Assert.AreEqual(0, dropped);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void DropsBadSignals()
    {
        string[] bad =
        [
            Signal(hz: "\"NaN\""), Signal(hz: "0"), Signal(hz: "2e12"), Signal(bw: "-1"), Signal(id: null), Signal(id: "-3"), Signal(snr: "1e400"),
            "42", "null", "{\"id\":1}",
        ];
        foreach (string b in bad)
        {
            Assert.IsTrue(SignalProtocol.TryParse(Reply(Signal(id: "1"), b), out SignalSnapshot s, out int dropped), b);
            Assert.AreEqual(1, dropped, b);
            Assert.AreEqual(1u, s.Signals.Single().Id, b);
        }

        // The 65th is dropped; a repeated id too.
        string[] many = [.. Enumerable.Range(1, 65).Select(i => Signal(id: i.ToString(CultureInfo.InvariantCulture), hz: (100_000_000 + i * 1000).ToString(CultureInfo.InvariantCulture)))];
        Assert.IsTrue(SignalProtocol.TryParse(Reply(many), out SignalSnapshot m, out int d65));
        Assert.HasCount(64, m.Signals);
        Assert.AreEqual(1, d65);
        Assert.IsTrue(SignalProtocol.TryParse(Reply(Signal(id: "7"), Signal(id: "7", hz: "100300000")), out SignalSnapshot dup, out int dd));
        Assert.HasCount(1, dup.Signals);
        Assert.AreEqual(1, dd);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SortsByFrequency()
    {
        Assert.IsTrue(SignalProtocol.TryParse(Reply(Signal("1", "100500000"), Signal("2", "99000000")), out SignalSnapshot s, out _));
        CollectionAssert.AreEqual((double[])[99_000_000, 100_500_000], s.Signals.Select(x => x.Hz).ToArray());
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void RefusesWhatIsNotTheContract()
    {
        foreach (string json in new[] { "[]", "42", "\"x\"", "null", "{}", "{\"seq\":1}", "{\"seq\":\"1\",\"signals\":[]}", "{\"seq\":1,\"signals\":{}}", "{not json", "", "{\"seq\":1.5,\"signals\":[]}" })
        {
            Assert.IsFalse(SignalProtocol.TryParse(json, out SignalSnapshot s, out int dropped), json);
            Assert.IsEmpty(s.Signals);
            Assert.AreEqual(0, dropped);
        }

        Assert.IsFalse(SignalProtocol.TryParse("{\"seq\":1,\"signals\":[" + new string(' ', SignalProtocol.MaxBytes) + "]}", out _, out _), "too large");
        Assert.IsFalse(SignalProtocol.TryParse(new StringBuilder().Insert(0, "[", 40).ToString(), out _, out _), "too deep");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void StrengthThresholds()
    {
        Assert.AreEqual(SignalStrength.Weak, SignalProtocol.StrengthOf(11.9f));
        Assert.AreEqual(SignalStrength.Medium, SignalProtocol.StrengthOf(12));
        Assert.AreEqual(SignalStrength.Medium, SignalProtocol.StrengthOf(24.9f));
        Assert.AreEqual(SignalStrength.Strong, SignalProtocol.StrengthOf(25));
    }
}

[TestClass]
public class ModeGuessTests
{
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    [DataRow(100e6, 180e3, "signals.guess.wfm")]
    [DataRow(120e6, 8e3, "signals.guess.airband")]
    [DataRow(162e6, 12e3, "signals.guess.nfm")]
    [DataRow(14.2e6, 2.7e3, "signals.guess.ssb")]
    [DataRow(7e6, 300d, "signals.guess.carrier")]
    [DataRow(433e6, 50e3, "signals.guess.data")]
    [DataRow(50e6, 500e3, null)]
    // Boundaries: first match wins.
    [DataRow(76e6, 120e3, "signals.guess.wfm")]
    [DataRow(108.1e6, 120e3, "signals.guess.data")] // 120 kHz is data's upper edge; the FM band ends at 108 MHz
    [DataRow(75.9e6, 150e3, null)]
    [DataRow(108e6, 8e3, "signals.guess.airband")] // 108 MHz is in both ranges; 8 kHz is not wide enough for WFM
    [DataRow(137e6, 12e3, "signals.guess.airband")]
    [DataRow(137.1e6, 12e3, "signals.guess.nfm")]
    [DataRow(100e6, 6e3, "signals.guess.nfm")]
    [DataRow(100e6, 5e3, null)]
    [DataRow(100e6, 1.5e3, "signals.guess.ssb")]
    [DataRow(100e6, 999d, "signals.guess.carrier")]
    [DataRow(100e6, 1e3, null)]
    [DataRow(100e6, 16.1e3, "signals.guess.data")]
    [DataRow(100e6, 120e3, "signals.guess.wfm")]
    [DataRow(433e6, 120e3, "signals.guess.data")]
    [DataRow(100e6, double.NaN, null)]
    [DataRow(100e6, -5d, null)]
    public void Table(double hz, double bw, string? expected)
    {
        Assert.AreEqual(expected, ModeGuess.Key(hz, bw));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ModesForBookmarks()
    {
        Assert.AreEqual("WFM", ModeGuess.ModeOf(ModeGuess.Wfm, 100e6));
        Assert.AreEqual("LSB", ModeGuess.ModeOf(ModeGuess.Ssb, 7e6));
        Assert.AreEqual("USB", ModeGuess.ModeOf(ModeGuess.Ssb, 14.2e6));
        Assert.AreEqual("", ModeGuess.ModeOf(null, 14.2e6));
        Assert.AreEqual("", ModeGuess.ModeOf(ModeGuess.Data, 433e6));
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void EveryKeyHasCopy()
    {
        foreach (string k in new[] { ModeGuess.Wfm, ModeGuess.Airband, ModeGuess.Nfm, ModeGuess.Ssb, ModeGuess.Carrier, ModeGuess.Data })
        {
            Assert.IsFalse(string.IsNullOrWhiteSpace(ZeeSDR.Shell.Help.HelpPack.Embedded.Text(k)), k);
        }
    }
}
