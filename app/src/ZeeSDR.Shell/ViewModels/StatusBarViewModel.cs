// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using System.Globalization;
using System.Text.Json;
using CommunityToolkit.Mvvm.ComponentModel;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Text;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>How important a status-bar message is. A message replaces the current one only at a higher or equal priority.</summary>
public enum StatusPriority { Tip, Info, Coaching, Warning }

/// <summary>
/// The status bar: signal level of the selected VFO, overload of the selected source, the source and its rate, process
/// CPU, and one message line (the 1d coaching slot). Its timers (message expiry, CPU sampling every 2 s) post their
/// bodies to the UI dispatcher, so the view-model is only touched on the UI thread (P25).
/// </summary>
public sealed class StatusBarViewModel : ObservableObject, IDisposable
{
    /// <summary>The tip shown when nothing else is, for the default wheel mode (tune): <c>Tip: scroll on the waterfall to tune; hold Ctrl and scroll to zoom</c> in the app's language.</summary>
    public static string DefaultTip => DefaultTipFor(false);

    /// <summary>The default tip for the wheel mode: the plain wheel tunes (Ctrl zooms), or zooms (Ctrl tunes).</summary>
    public static string DefaultTipFor(bool wheelZoom) =>
        HelpPack.Current.Text(wheelZoom ? HelpKeys.StatusDefaultTipZoom : HelpKeys.StatusDefaultTip);

    /// <summary>How often process CPU is sampled.</summary>
    public static readonly TimeSpan CpuInterval = TimeSpan.FromSeconds(2);

    private const string SourcePrefix = "source.";
    private const string OverloadKey = "overloadFraction";
    private const string SignalKey = "signalDbfs";
    private const string SnrKey = "snrDb";
    private const double OverloadThreshold = 0.01;
    private const char Minus = '\u2212';
    private const string ScannerOwner = "Scanner";
    private const string ActivityKey = "activity";
    private const string StateKey = "state";

    private readonly IUiDispatcher ui;
    private readonly TimeProvider time;
    private readonly Dictionary<string, bool> overloaded = new(StringComparer.Ordinal);
    private readonly Dictionary<(string Vfo, string Key), double> signal = [];
    private readonly ITimer cpuTimer;
    private ITimer? expiryTimer;
    private int messageGeneration;
    private TimeSpan lastCpu;
    private long lastCpuStamp;
    private bool disposed;
    private bool wheelZoom;

    private string? message = DefaultTip;
    private StatusPriority messagePriority = StatusPriority.Tip;
    private string signalText = HelpPack.Current.Text(HelpKeys.StatusSignalNone);
    private bool overloadVisible;
    private string sourceText = "";
    private string cpuText = HelpPack.Current.Text(HelpKeys.StatusCpuNone);
    private string? selectedVfo;
    private string? source;
    private double? sampleRateHz;
    private bool running;
    private string? sticky;
    private StatusPriority stickyPriority;
    private string? scanActivity; // the scanner's "activity" readout while a scan runs

    public StatusBarViewModel(IUiDispatcher ui, TimeProvider time)
    {
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        lastCpu = ReadCpu();
        lastCpuStamp = time.GetTimestamp();
        cpuTimer = time.CreateTimer(_ => ui.Post(SampleCpu), null, CpuInterval, CpuInterval);
    }

    /// <summary><c>Signal −42 dB · SNR 31 dB</c> for the selected VFO, or <c>Signal —</c> when unavailable.</summary>
    public string SignalText
    {
        get => signalText;
        private set => SetProperty(ref signalText, value);
    }

    /// <summary>True while the selected source reports that more than 1 % of samples clip.</summary>
    public bool OverloadVisible
    {
        get => overloadVisible;
        private set => SetProperty(ref overloadVisible, value);
    }

    /// <summary><c>RTL-SDR · 2.4 MS/s</c>, or <c>File · 1.024 MS/s · stopped</c>.</summary>
    public string SourceText
    {
        get => sourceText;
        private set => SetProperty(ref sourceText, value);
    }

    /// <summary>The process's share of all CPUs, for example <c>CPU 3 %</c>.</summary>
    public string CpuText
    {
        get => cpuText;
        private set => SetProperty(ref cpuText, value);
    }

    /// <summary>The message line; the default tip when nothing else is shown.</summary>
    public string? Message
    {
        get => message;
        private set => SetProperty(ref message, value);
    }

    public StatusPriority MessagePriority
    {
        get => messagePriority;
        private set => SetProperty(ref messagePriority, value);
    }

    /// <summary>The selected VFO's name (its telemetry owner); <see cref="SignalText"/> follows it.</summary>
    public string? SelectedVfo
    {
        get => selectedVfo;
        set
        {
            if (SetProperty(ref selectedVfo, value))
            {
                UpdateSignal();
            }
        }
    }

    /// <summary>The tip for the current wheel mode.</summary>
    public string CurrentTip => DefaultTipFor(wheelZoom);

    /// <summary>The wheel mode changed: the default tip follows it, also while it is showing.</summary>
    public void SetWheelZoom(bool zoom)
    {
        if (zoom == wheelZoom)
        {
            return;
        }

        string old = CurrentTip;
        wheelZoom = zoom;
        if (string.Equals(message, old, StringComparison.Ordinal) && messagePriority == StatusPriority.Tip)
        {
            Message = CurrentTip;
        }
    }

    /// <summary>Shows <paramref name="text"/> unless a higher-priority message is showing. It expires after <paramref name="duration"/> (null: until replaced).</summary>
    public void PostMessage(string text, StatusPriority p, TimeSpan? duration)
    {
        ArgumentNullException.ThrowIfNull(text);
        if (p < MessagePriority)
        {
            return;
        }

        int generation = ++messageGeneration;
        Message = text;
        MessagePriority = p;
        expiryTimer?.Dispose();
        expiryTimer = null;
        if (duration is { } d && !disposed)
        {
            expiryTimer = time.CreateTimer(_ => ui.Post(() => Expire(generation)), null, d < TimeSpan.Zero ? TimeSpan.Zero : d, Timeout.InfiniteTimeSpan);
        }
    }

    /// <summary>
    /// A note that holds while a condition lasts (a lost device). It is shown now (when <paramref name="p"/> allows),
    /// and whenever a later message expires or is cleared it comes back instead of the tip. Null removes it.
    /// </summary>
    public void SetSticky(string? text, StatusPriority p)
    {
        string? old = sticky;
        sticky = text;
        stickyPriority = p;
        if (text is not null)
        {
            PostMessage(text, p, null);
        }
        else if (old is not null && string.Equals(Message, old, StringComparison.Ordinal))
        {
            ShowTip();
        }
    }

    /// <summary>Removes <paramref name="text"/> if it is the message showing (for example the "busy" note once the engine is free).</summary>
    public void ClearMessage(string text)
    {
        if (string.Equals(Message, text, StringComparison.Ordinal))
        {
            ShowTip();
        }
    }

    /// <summary>The selected source (bare name), its sample rate (null when unknown) and whether it runs.</summary>
    public void SetSource(string? name, double? sampleRateHz, bool running)
    {
        source = name;
        this.sampleRateHz = sampleRateHz is { } r && double.IsFinite(r) && r > 0 ? r : null;
        this.running = running;
        UpdateSource();
        UpdateOverload();
    }

    /// <summary>A readout from <c>TELEMETRY</c>: the selected VFO's <c>signalDbfs</c>/<c>snrDb</c> and each source's <c>overloadFraction</c>.</summary>
    public void OnTelemetry(string owner, string key, JsonElement value)
    {
        ArgumentNullException.ThrowIfNull(owner);
        double? number = value.ValueKind == JsonValueKind.Number && value.TryGetDouble(out double x) && double.IsFinite(x) ? x : null;
        if (key == OverloadKey && owner.StartsWith(SourcePrefix, StringComparison.Ordinal))
        {
            overloaded[owner[SourcePrefix.Length..]] = number > OverloadThreshold;
            UpdateOverload();
        }
        else if (owner == ScannerOwner && key == ActivityKey)
        {
            OnScanActivity(value.ValueKind == JsonValueKind.String ? value.GetString() : null);
        }
        else if (owner == ScannerOwner && key == StateKey)
        {
            // Owner bug (0.2.0-beta.6): the sentence outlived a stop. The scanner's state is the truth: anything but
            // scanning or listening (idle, a missing value) means the scan is over, whatever the activity readout says.
            string? state = value.ValueKind == JsonValueKind.String ? value.GetString() : null;
            if (state is not ("scanning" or "listening"))
            {
                OnScanActivity(null);
            }
        }
        else if (key is SignalKey or SnrKey)
        {
            if (number is { } n)
            {
                signal[(owner, key)] = n;
            }
            else
            {
                signal.Remove((owner, key));
            }

            if (owner == selectedVfo)
            {
                UpdateSignal();
            }
        }
    }

    /// <summary>An <c>OVERLOAD</c> event (bare source name), or a source that stopped (false).</summary>
    public void OnOverload(string source, bool overloaded)
    {
        ArgumentNullException.ThrowIfNull(source);
        this.overloaded[source] = overloaded;
        UpdateOverload();
    }

    /// <summary>Forgets every signal readout (a source stopped: the engine nulls them, this makes sure none is left).</summary>
    public void ClearSignal()
    {
        signal.Clear();
        UpdateSignal();
    }

    public void Dispose()
    {
        disposed = true;
        cpuTimer.Dispose();
        expiryTimer?.Dispose();
        expiryTimer = null;
    }

    private static TimeSpan ReadCpu()
    {
        try
        {
            using var p = Process.GetCurrentProcess();
            return p.TotalProcessorTime;
        }
        catch (Exception e) when (e is InvalidOperationException or NotSupportedException or System.ComponentModel.Win32Exception)
        {
            return TimeSpan.Zero;
        }
    }

    private static string Db(double x)
    {
        string s = Math.Round(x, MidpointRounding.AwayFromZero).ToString("F0", CultureInfo.InvariantCulture);
        if (s[0] == '-')
        {
            s = s == "-0" ? "0" : Minus + s[1..];
        }

        return s + " dB";
    }

    /// <summary>
    /// The scanner's own sentence while a scan runs ("Checking 74.000–76.000 MHz for signals…", "Listening to 74.300
    /// MHz."): shown at Info, and it comes back after other messages until the scan ends (empty), like a sticky note
    /// below a warning. Owner bug (0.2.0-beta.4): "Now checking" alone made a working scan look stuck.
    /// </summary>
    private void OnScanActivity(string? text)
    {
        string? old = scanActivity;
        scanActivity = string.IsNullOrWhiteSpace(text) ? null : text;
        if (scanActivity is { } now)
        {
            PostMessage(now, StatusPriority.Info, null);
        }
        else if (old is not null && string.Equals(Message, old, StringComparison.Ordinal))
        {
            ShowTip();
        }
    }

    /// <summary>UI thread (posted by the expiry timer).</summary>
    private void Expire(int generation)
    {
        if (!disposed && generation == messageGeneration)
        {
            ShowTip();
        }
    }

    private void ShowTip()
    {
        ++messageGeneration;
        expiryTimer?.Dispose();
        expiryTimer = null;
        Message = sticky ?? scanActivity ?? CurrentTip;
        MessagePriority = sticky is not null ? stickyPriority : scanActivity is not null ? StatusPriority.Info : StatusPriority.Tip;
    }

    /// <summary>UI thread (posted by the CPU timer).</summary>
    private void SampleCpu()
    {
        if (disposed)
        {
            return;
        }

        TimeSpan cpu = ReadCpu();
        long now = time.GetTimestamp();
        TimeSpan wall = time.GetElapsedTime(lastCpuStamp, now);
        if (wall > TimeSpan.Zero)
        {
            double share = (cpu - lastCpu).TotalSeconds / (wall.TotalSeconds * Environment.ProcessorCount) * 100;
            int pct = (int)Math.Round(Math.Clamp(double.IsFinite(share) ? share : 0, 0, 100), MidpointRounding.AwayFromZero);
            CpuText = TextTemplate.Fill(HelpPack.Current.Text(HelpKeys.StatusCpu), ("pct", pct.ToString(CultureInfo.InvariantCulture)));
        }

        lastCpu = cpu;
        lastCpuStamp = now;
    }

    private void UpdateSignal()
    {
        if (selectedVfo is null || !signal.TryGetValue((selectedVfo, SignalKey), out double level))
        {
            SignalText = HelpPack.Current.Text(HelpKeys.StatusSignalNone);
            return;
        }

        string text = signal.TryGetValue((selectedVfo, SnrKey), out double snr)
            ? TextTemplate.Fill(HelpPack.Current.Text(HelpKeys.StatusSignalSnr), ("level", Db(level)), ("snr", Db(snr)))
            : TextTemplate.Fill(HelpPack.Current.Text(HelpKeys.StatusSignal), ("level", Db(level)));

        SignalText = text;
    }

    private void UpdateOverload() =>
        OverloadVisible = source is not null && overloaded.TryGetValue(source, out bool on) && on;

    private void UpdateSource()
    {
        if (source is null)
        {
            SourceText = "";
            return;
        }

        string text = source;
        if (sampleRateHz is { } r)
        {
            string rate = Math.Round(r / 1e6, 3, MidpointRounding.AwayFromZero).ToString("0.###", CultureInfo.InvariantCulture).Replace('.', UiFormat.DecimalSeparator);
            text = TextTemplate.Fill(HelpPack.Current.Text(running ? HelpKeys.StatusSourceRate : HelpKeys.StatusSourceRateStopped), ("source", source), ("rate", rate));
        }
        else if (!running)
        {
            text = TextTemplate.Fill(HelpPack.Current.Text(HelpKeys.StatusSourceStopped), ("source", source));
        }

        SourceText = text;
    }
}
