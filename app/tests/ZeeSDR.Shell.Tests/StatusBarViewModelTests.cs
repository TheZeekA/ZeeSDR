// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using System.Text.RegularExpressions;
using Microsoft.Extensions.Time.Testing;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class StatusBarViewModelTests
{
    private const string Tip = "Tip: scroll on the waterfall to tune; hold Ctrl and scroll to zoom";

    private static JsonElement J(string json)
    {
        using var doc = JsonDocument.Parse(json);
        return doc.RootElement.Clone();
    }

    private static FakeTimeProvider NewTime() => new(new DateTimeOffset(2026, 11, 17, 8, 0, 0, TimeSpan.Zero));

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void DefaultTipNamesTheRightWheelAction()
    {
        using var s = new StatusBarViewModel(new QueueDispatcher(), NewTime());
        Assert.AreEqual("Tip: scroll on the waterfall to tune; hold Ctrl and scroll to zoom", s.Message);
        s.SetWheelZoom(true);
        Assert.AreEqual("Tip: scroll on the waterfall to zoom; hold Ctrl and scroll to tune", s.Message);
        s.PostMessage("x", StatusPriority.Info, null);
        s.SetWheelZoom(false);
        Assert.AreEqual("x", s.Message);
        s.ClearMessage("x");
        Assert.AreEqual("Tip: scroll on the waterfall to tune; hold Ctrl and scroll to zoom", s.Message);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void MessagePriorityAndExpiry()
    {
        var ui = new QueueDispatcher();
        FakeTimeProvider time = NewTime();
        using var s = new StatusBarViewModel(ui, time);
        Assert.AreEqual(Tip, s.Message, "the default tip");

        s.PostMessage("info", StatusPriority.Info, TimeSpan.FromSeconds(5));
        Assert.AreEqual("info", s.Message);

        s.PostMessage("another tip", StatusPriority.Tip, null);
        Assert.AreEqual("info", s.Message, "a lower priority does not replace");

        s.PostMessage("warn", StatusPriority.Warning, TimeSpan.FromSeconds(3));
        Assert.AreEqual("warn", s.Message, "a higher priority replaces");
        s.PostMessage("coach", StatusPriority.Coaching, null);
        Assert.AreEqual("warn", s.Message);

        s.PostMessage("warn 2", StatusPriority.Warning, TimeSpan.FromSeconds(2));
        Assert.AreEqual("warn 2", s.Message, "an equal priority replaces");

        time.Advance(TimeSpan.FromSeconds(2));
        ui.RunAll();
        Assert.AreEqual(Tip, s.Message, "an expired message gives way to the tip");

        // The earlier messages' timers (5 s, 3 s) must not clear a newer message.
        s.PostMessage("stays", StatusPriority.Info, null);
        time.Advance(TimeSpan.FromSeconds(10));
        ui.RunAll();
        Assert.AreEqual("stays", s.Message, "no duration: it stays until replaced");

        s.ClearMessage("something else");
        Assert.AreEqual("stays", s.Message);
        s.ClearMessage("stays");
        Assert.AreEqual(Tip, s.Message);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ExpiryPostsToUiThread()
    {
        var ui = new QueueDispatcher();
        FakeTimeProvider time = NewTime();
        using var s = new StatusBarViewModel(ui, time);
        ui.RunAll();

        s.PostMessage("x", StatusPriority.Warning, TimeSpan.FromSeconds(1));
        time.Advance(TimeSpan.FromSeconds(1));
        Assert.AreEqual("x", s.Message, "the timer thread never touches the view-model");
        Assert.IsGreaterThan(0, ui.PendingCount, "the expiry was posted");
        ui.RunAll();
        Assert.AreEqual(Tip, s.Message);

        s.PostMessage("a", StatusPriority.Warning, TimeSpan.FromSeconds(1));
        time.Advance(TimeSpan.FromMilliseconds(500));
        s.PostMessage("b", StatusPriority.Warning, TimeSpan.FromSeconds(1));
        time.Advance(TimeSpan.FromMilliseconds(600));
        ui.RunAll();
        Assert.AreEqual("b", s.Message, "the replaced message's expiry does not clear the new one");
        time.Advance(TimeSpan.FromMilliseconds(400));
        ui.RunAll();
        Assert.AreEqual(Tip, s.Message);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void OverloadOnlyForSelectedSource()
    {
        var ui = new QueueDispatcher();
        using var s = new StatusBarViewModel(ui, NewTime());
        s.SetSource("RTL-SDR", 2_400_000, running: true);
        Assert.IsFalse(s.OverloadVisible);

        s.OnTelemetry("source.File", "overloadFraction", J("0.5"));
        Assert.IsFalse(s.OverloadVisible, "another source's overload");
        s.OnTelemetry("source.RTL-SDR", "overloadFraction", J("0.005"));
        Assert.IsFalse(s.OverloadVisible, "1 % or less is fine");
        s.OnTelemetry("source.RTL-SDR", "overloadFraction", J("0.02"));
        Assert.IsTrue(s.OverloadVisible);
        s.OnTelemetry("source.RTL-SDR", "overloadFraction", J("null"));
        Assert.IsFalse(s.OverloadVisible, "unavailable is not overloaded");

        s.OnOverload("File", true);
        Assert.IsFalse(s.OverloadVisible);
        s.OnOverload("RTL-SDR", true);
        Assert.IsTrue(s.OverloadVisible);

        s.SetSource("File", 1_024_000, running: false);
        Assert.IsTrue(s.OverloadVisible, "File reported an overload earlier");
        s.OnOverload("File", false);
        Assert.IsFalse(s.OverloadVisible);
        s.SetSource("RTL-SDR", 2_400_000, running: true);
        Assert.IsTrue(s.OverloadVisible);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void SignalAndSourceText()
    {
        var ui = new QueueDispatcher();
        using var s = new StatusBarViewModel(ui, NewTime());
        Assert.AreEqual("Signal —", s.SignalText);

        s.SelectedVfo = "Radio";
        s.OnTelemetry("Radio", "signalDbfs", J("-42.4"));
        s.OnTelemetry("Radio", "snrDb", J("31.2"));
        Assert.AreEqual("Signal \u221242 dB · SNR 31 dB", s.SignalText);

        s.OnTelemetry("Radio 2", "signalDbfs", J("-10"));
        Assert.AreEqual("Signal \u221242 dB · SNR 31 dB", s.SignalText, "only the selected VFO");

        s.SelectedVfo = "Radio 2";
        Assert.AreEqual("Signal \u221210 dB", s.SignalText);
        s.SelectedVfo = "Radio";
        s.OnTelemetry("Radio", "signalDbfs", J("null"));
        Assert.AreEqual("Signal —", s.SignalText);

        s.SetSource("RTL-SDR", 2_400_000, running: true);
        Assert.AreEqual("RTL-SDR · 2.4 MS/s", s.SourceText);
        s.SetSource("File", 1_024_000, running: false);
        Assert.AreEqual("File · 1.024 MS/s · stopped", s.SourceText);
        s.SetSource("File", null, running: false);
        Assert.AreEqual("File · stopped", s.SourceText);
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void StickyMessageComesBackAfterOthers()
    {
        var ui = new QueueDispatcher();
        FakeTimeProvider time = NewTime();
        using var s = new StatusBarViewModel(ui, time);

        s.SetSticky("unplugged", StatusPriority.Warning);
        Assert.AreEqual("unplugged", s.Message);
        s.PostMessage("boom", StatusPriority.Warning, TimeSpan.FromSeconds(8));
        Assert.AreEqual("boom", s.Message);
        time.Advance(TimeSpan.FromSeconds(8));
        ui.RunAll();
        Assert.AreEqual("unplugged", s.Message, "the sticky note comes back, not the tip");

        s.PostMessage("other", StatusPriority.Warning, null);
        s.ClearMessage("other");
        Assert.AreEqual("unplugged", s.Message);

        s.SetSticky(null, StatusPriority.Warning);
        Assert.AreEqual(Tip, s.Message, "cleared: back to the tip");
    }

    /// <summary>
    /// Owner bug (0.2.0-beta.4): the scan looked stuck because "Now checking" only showed the tuned frequency. While a scan
    /// runs the status bar shows the scanner's own sentence (its <c>activity</c> readout).
    /// </summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ScannerActivityShowsWhileScanning()
    {
        var ui = new QueueDispatcher();
        FakeTimeProvider time = NewTime();
        using var s = new StatusBarViewModel(ui, time);

        s.OnTelemetry("Scanner", "activity", J("\"Checking 74.000–76.000 MHz for signals…\""));
        Assert.AreEqual("Checking 74.000–76.000 MHz for signals…", s.Message);
        s.OnTelemetry("Scanner", "activity", J("\"Listening to 74.300 MHz.\""));
        Assert.AreEqual("Listening to 74.300 MHz.", s.Message);

        s.PostMessage("Set up for Airband.", StatusPriority.Info, TimeSpan.FromSeconds(6));
        time.Advance(TimeSpan.FromSeconds(6));
        ui.RunAll();
        Assert.AreEqual("Listening to 74.300 MHz.", s.Message, "the scan's sentence comes back after another message");

        s.SetSticky("unplugged", StatusPriority.Warning);
        s.OnTelemetry("Scanner", "activity", J("\"Checking the signal on 74.300 MHz…\""));
        Assert.AreEqual("unplugged", s.Message, "a warning stays in front");
        s.SetSticky(null, StatusPriority.Warning);
        Assert.AreEqual("Checking the signal on 74.300 MHz…", s.Message);

        s.OnTelemetry("Scanner", "activity", J("\"\""));
        Assert.AreEqual(Tip, s.Message, "idle: back to the tip");
        s.OnTelemetry("Scanner", "activity", J("null"));
        Assert.AreEqual(Tip, s.Message);
        s.OnTelemetry("Recorder", "activity", J("\"not the scanner\""));
        Assert.AreEqual(Tip, s.Message);
    }

    /// <summary>Owner bug (0.2.0-beta.6): after the scanner was stopped the sentence stayed. An idle state clears it at once.</summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void ScannerStoppingClearsTheSentenceWithoutAnActivityUpdate()
    {
        var ui = new QueueDispatcher();
        using var s = new StatusBarViewModel(ui, NewTime());

        s.OnTelemetry("Scanner", "state", J("\"scanning\""));
        s.OnTelemetry("Scanner", "activity", J("\"Checking 74.000–76.000 MHz for signals…\""));
        Assert.AreEqual("Checking 74.000–76.000 MHz for signals…", s.Message);
        s.OnTelemetry("Scanner", "state", J("\"listening\""));
        Assert.AreEqual("Checking 74.000–76.000 MHz for signals…", s.Message, "still running");

        s.OnTelemetry("Scanner", "state", J("\"idle\""));
        Assert.AreEqual(Tip, s.Message, "stopped: the sentence goes at once");

        s.OnTelemetry("Scanner", "activity", J("\"Checking 1.000–2.000 MHz for signals…\""));
        s.OnTelemetry("Scanner", "state", J("null"));
        Assert.AreEqual(Tip, s.Message, "a missing state ends it too");

        s.OnTelemetry("Scanner", "activity", J("\"Listening to 74.300 MHz.\""));
        s.OnTelemetry("Recorder", "state", J("\"idle\""));
        Assert.AreEqual("Listening to 74.300 MHz.", s.Message, "another owner's state is not the scanner's");
    }

    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void CpuIsSampledOnTheUiThread()
    {
        var ui = new QueueDispatcher();
        FakeTimeProvider time = NewTime();
        using var s = new StatusBarViewModel(ui, time);
        string before = s.CpuText;
        time.Advance(TimeSpan.FromSeconds(2));
        Assert.AreEqual(before, s.CpuText, "posted, not run on the timer thread");
        ui.RunAll();
        StringAssert.Matches(s.CpuText, new Regex(@"^CPU \d+ %$"));
    }
}
