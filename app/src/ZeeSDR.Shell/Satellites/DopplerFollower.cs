// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Text;

namespace ZeeSDR.Shell.Satellites;

/// <summary>The radio as "Tune and start" and the Doppler follower use it. The real one wraps the main view-model; tests use a fake.</summary>
public interface ISatelliteRadio
{
    /// <summary>True while the radio is running.</summary>
    bool IsRunning { get; }

    /// <summary>True while the source is a recording, which cannot follow a satellite.</summary>
    bool IsFileSource { get; }

    /// <summary>The name of the selected receiver's VFO (a snapshot that is safe to read from any thread), or null.</summary>
    string? SelectedVfoName { get; }

    /// <summary>The selected VFO's frequency in Hz (the centre plus its offset).</summary>
    double TunedHz { get; }

    /// <summary>The band the source delivers right now (centre plus or minus half the sample rate). False while unknown.</summary>
    bool TryGetTunableRange(out double lowHz, out double highHz);

    /// <summary>Sets the selected radio's mode (<c>NFM</c>, <c>USB</c>, ...). A failure carries the engine's plain sentence.</summary>
    Task<EngineResult> SetModeAsync(string mode);

    /// <summary>Moves the selected VFO to <paramref name="hz"/> without snapping to its step (<c>zse_tune_vfo_exact</c>). Never called on the UI thread's behalf of the DSP.</summary>
    Task<EngineResult> TuneExactAsync(double hz);

    /// <summary>Applies a preset (which only offers its decoder). Null when applied; otherwise one plain sentence.</summary>
    Task<string?> ApplyPresetAsync(string presetId);

    /// <summary>Offers the decoder of <paramref name="decoderModule"/> ("Turn on the ...?"). Nothing is turned on.</summary>
    void OfferDecoder(string decoderModule);

    /// <summary>The selected VFO's frequency changed (from anywhere, this service's own moves included). May be raised on any thread.</summary>
    event Action<double>? TunedHzChanged;
}

/// <summary>What the follower is doing.</summary>
public enum DopplerState
{
    /// <summary>No session.</summary>
    Off,

    /// <summary>Started before the satellite rose: the radio stays on the nominal frequency until it does.</summary>
    Waiting,

    /// <summary>Following the shift.</summary>
    Following,

    /// <summary>The user retuned by hand: waiting for Resume.</summary>
    Paused,
}

/// <summary>
/// Keeps the VFO on a satellite's downlink as the Doppler shift changes (Phase 4c Task 9, decision D3). A thread-pool timer ticks
/// at 4 Hz; each tick asks <c>Satellite Predictor.look</c> for the shift and moves the VFO with <c>zse_tune_vfo_exact</c> to the
/// <b>nominal</b> downlink plus that shift (never accumulating). A tick is skipped while the previous call has not returned, so
/// calls never queue. A retune from anywhere but this service pauses it ("Resume" continues). It stops at LOS, when the radio
/// stops, and when the target leaves what the radio can receive. Never on the UI thread, never throws, and nothing is logged
/// beyond "started" and "stopped".
/// </summary>
public sealed class DopplerFollower : IDisposable
{
    /// <summary>The update rate: 4 Hz (at most about 25 Hz of staleness at VHF and UHF, below a channel's tolerance).</summary>
    public static readonly TimeSpan Interval = TimeSpan.FromMilliseconds(250);

    private static readonly TimeSpan RecentWindow = TimeSpan.FromSeconds(5);
    private const double MaxShiftHz = 150_000; // far beyond any real Doppler at the bands used: a bad answer must not move the radio
    private const double OwnToleranceHz = 1.5;

    private readonly ISatellitePredictor predictor;
    private readonly ISatelliteRadio radio;
    private readonly TimeProvider time;
    private readonly Func<string, string> text;
    private readonly Action<string> log;
    private readonly object gate = new();
    private readonly List<(double Hz, DateTime At, bool Sticky)> recent = [];
    private string? pinnedVfo;
    private ITimer? timer;
    private int pending;
    private int session;
    private bool disposed;
    private bool seenAbove;
    private int norad;
    private double nominalHz;
    private DateTime losUtc;
    private DopplerState state;
    private string status = "";
    private double shiftHz;

    public DopplerFollower(ISatellitePredictor predictor, ISatelliteRadio radio, TimeProvider time, Func<string, string> text, Action<string>? log = null)
    {
        this.predictor = predictor ?? throw new ArgumentNullException(nameof(predictor));
        this.radio = radio ?? throw new ArgumentNullException(nameof(radio));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        this.text = text ?? throw new ArgumentNullException(nameof(text));
        this.log = log ?? (_ => { });
        radio.TunedHzChanged += OnTunedHz;
    }

    /// <summary>Raised (on any thread) when <see cref="State"/>, <see cref="Status"/> or <see cref="ShiftHz"/> changes.</summary>
    public event Action? Changed;

    public DopplerState State
    {
        get
        {
            lock (gate)
            {
                return state;
            }
        }
    }

    /// <summary>The plain sentence for the current state, or empty when there is nothing to say.</summary>
    public string Status
    {
        get
        {
            lock (gate)
            {
                return status;
            }
        }
    }

    /// <summary>The shift applied now (Hz), zero when not following.</summary>
    public double ShiftHz
    {
        get
        {
            lock (gate)
            {
                return shiftHz;
            }
        }
    }

    /// <summary>The nominal downlink of the session (Hz).</summary>
    public double NominalHz
    {
        get
        {
            lock (gate)
            {
                return nominalHz;
            }
        }
    }

    /// <summary>True while a session exists (waiting, following or paused).</summary>
    public bool IsActive => State != DopplerState.Off;

    /// <summary>Starts a session on <paramref name="satelliteNorad"/> around <paramref name="nominal"/> Hz until <paramref name="los"/>. A running session is replaced.</summary>
    public void Start(int satelliteNorad, double nominal, DateTime los, IReadOnlyList<double>? alsoOurs = null)
    {
        if (disposed || !double.IsFinite(nominal) || nominal <= 0)
        {
            return;
        }

        lock (gate)
        {
            StopTimerLocked();
            norad = satelliteNorad;
            nominalHz = nominal;
            losUtc = los;
            seenAbove = false;
            shiftHz = 0;
            recent.Clear();
            DateTime t0 = time.GetUtcNow().UtcDateTime;
            recent.Add((nominal, t0, true)); // a late event of the tune that came just before is ours (and of a preset's)
            foreach (double h in alsoOurs ?? [])
            {
                recent.Add((h, t0, true));
            }

            pinnedVfo = radio.SelectedVfoName;
            session++;
            state = DopplerState.Waiting;
            status = text(HelpKeys.SatellitesDopplerWaiting);
            StartTimerLocked();
        }

        log("Doppler started");
        RaiseChanged();
    }

    /// <summary>Stops the session. Safe to call at any time, from any thread.</summary>
    public void Stop() => StopWith(text(HelpKeys.SatellitesDopplerStopped), logIt: true);

    /// <summary>Continues after a pause: the next tick moves the VFO back to the satellite.</summary>
    public void Resume()
    {
        lock (gate)
        {
            if (disposed || state != DopplerState.Paused)
            {
                return;
            }

            recent.Clear();
            pinnedVfo = radio.SelectedVfoName;
            session++;
            state = DopplerState.Waiting;
            status = text(HelpKeys.SatellitesDopplerWaiting);
            StartTimerLocked();
        }

        RaiseChanged();
    }

    public void Dispose()
    {
        lock (gate)
        {
            if (disposed)
            {
                return;
            }

            disposed = true;
            StopTimerLocked();
            state = DopplerState.Off;
        }

        radio.TunedHzChanged -= OnTunedHz;
    }

    /// <summary>One 4 Hz step. Public for tests (the timer calls it); skipped while the previous one is still running.</summary>
    public async Task TickAsync()
    {
        if (Interlocked.CompareExchange(ref pending, 1, 0) != 0)
        {
            return;
        }

        try
        {
            int mySession;
            int id;
            double nom;
            DateTime los;
            string? pin;
            lock (gate)
            {
                if (disposed || state is DopplerState.Off or DopplerState.Paused)
                {
                    return;
                }

                mySession = session;
                id = norad;
                nom = nominalHz;
                los = losUtc;
                pin = pinnedVfo;
            }

            DateTime now = time.GetUtcNow().UtcDateTime;
            if (now >= los)
            {
                StopWith(text(HelpKeys.SatellitesDopplerEnded), logIt: true, mySession);
                return;
            }

            if (!radio.IsRunning || radio.IsFileSource)
            {
                StopWith(text(HelpKeys.SatellitesDopplerRadioStopped), logIt: true, mySession);
                return;
            }

            if (radio.SelectedVfoName is not { } current || !string.Equals(current, pin, StringComparison.Ordinal))
            {
                PauseForSession(mySession); // the selected receiver changed: never tune a different one
                return;
            }

            EngineResult<LookResult> look = await predictor.LookAsync(id, now, (long)Math.Round(nom)).ConfigureAwait(false);
            if (!look.Ok || look.Value is null)
            {
                StopWith(TextTemplate.Fill(text(HelpKeys.SatellitesDopplerFailed), ("reason", look.Message)), logIt: true, mySession);
                return;
            }

            LookResult l = look.Value;
            if (l.Elevation < 0)
            {
                bool wasAbove;
                lock (gate)
                {
                    wasAbove = seenAbove;
                }

                if (wasAbove)
                {
                    StopWith(text(HelpKeys.SatellitesDopplerEnded), logIt: true, mySession); // set below the horizon
                }

                return; // not risen yet: the radio stays on the nominal frequency
            }

            double target = nom + l.DopplerHz;
            if (!double.IsFinite(target) || Math.Abs(l.DopplerHz) > MaxShiftHz)
            {
                StopWith(TextTemplate.Fill(text(HelpKeys.SatellitesDopplerFailed), ("reason", "the orbit data gave an impossible shift")), logIt: true, mySession);
                return;
            }

            if (!radio.TryGetTunableRange(out double low, out double high) || target < low || target > high)
            {
                StopWith(text(HelpKeys.SatellitesDopplerOutOfBand), logIt: true, mySession);
                return;
            }

            lock (gate)
            {
                if (disposed || session != mySession || state is DopplerState.Off or DopplerState.Paused)
                {
                    return;
                }

                seenAbove = true;
                AddRecentLocked(target);
            }

            EngineResult tuned = await radio.TuneExactAsync(target).ConfigureAwait(false);
            if (!tuned.Ok)
            {
                StopWith(TextTemplate.Fill(text(HelpKeys.SatellitesDopplerFailed), ("reason", tuned.Message)), logIt: true, mySession);
                return;
            }

            bool changed;
            lock (gate)
            {
                if (disposed || session != mySession || state is DopplerState.Off or DopplerState.Paused)
                {
                    return;
                }

                changed = state != DopplerState.Following || Math.Abs(shiftHz - l.DopplerHz) >= 1;
                state = DopplerState.Following;
                shiftHz = l.DopplerHz;
                status = TextTemplate.Fill(text(HelpKeys.SatellitesDopplerChip), ("shift", FrequencyText.Short(l.DopplerHz, UiFormat.Culture)));
            }

            if (changed)
            {
                RaiseChanged();
            }
        }
        catch (Exception ex) when (ex is not OutOfMemoryException)
        {
            StopWith(TextTemplate.Fill(text(HelpKeys.SatellitesDopplerFailed), ("reason", ex.GetType().Name)), logIt: true);
        }
        finally
        {
            Volatile.Write(ref pending, 0);
        }
    }

    private void OnTunedHz(double hz)
    {
        bool paused = false;
        lock (gate)
        {
            if (disposed || state is not (DopplerState.Following or DopplerState.Waiting))
            {
                return;
            }

            DateTime nowUtc = time.GetUtcNow().UtcDateTime;
            foreach ((double r, DateTime at, bool sticky) in recent)
            {
                if ((sticky || nowUtc - at <= RecentWindow) && Math.Abs(r - hz) <= OwnToleranceHz)
                {
                    return; // this service's own move
                }
            }

            StopTimerLocked();
            session++;
            state = DopplerState.Paused;
            shiftHz = 0;
            status = text(HelpKeys.SatellitesDopplerPaused);
            paused = true;
        }

        if (paused)
        {
            RaiseChanged();
        }
    }

    private void PauseForSession(int mySession)
    {
        lock (gate)
        {
            if (disposed || session != mySession || state is not (DopplerState.Following or DopplerState.Waiting))
            {
                return;
            }

            StopTimerLocked();
            session++;
            state = DopplerState.Paused;
            shiftHz = 0;
            status = text(HelpKeys.SatellitesDopplerPaused);
        }

        RaiseChanged();
    }

    private void StopWith(string sentence, bool logIt, int? onlySession = null)
    {
        bool wasActive;
        lock (gate)
        {
            if (onlySession is { } s && s != session)
            {
                return; // an older session's tick: it must not stop a newer one
            }

            wasActive = state != DopplerState.Off;
            StopTimerLocked();
            session++;
            state = DopplerState.Off;
            shiftHz = 0;
            status = wasActive || disposed ? sentence : status;
        }

        if (wasActive)
        {
            if (logIt)
            {
                log("Doppler stopped");
            }

            RaiseChanged();
        }
    }

    private void AddRecentLocked(double target)
    {
        DateTime at = time.GetUtcNow().UtcDateTime;
        recent.RemoveAll(r => !r.Sticky && at - r.At > RecentWindow);
        recent.Add((target, at, false));
    }

    private void StartTimerLocked()
    {
        timer?.Dispose();
        timer = time.CreateTimer(_ => _ = TickAsync(), null, Interval, Interval);
    }

    private void StopTimerLocked()
    {
        timer?.Dispose();
        timer = null;
    }

    private void RaiseChanged()
    {
        try
        {
            Changed?.Invoke();
        }
        catch (Exception ex) when (ex is not OutOfMemoryException)
        {
            log("Doppler status listener failed");
        }
    }
}
