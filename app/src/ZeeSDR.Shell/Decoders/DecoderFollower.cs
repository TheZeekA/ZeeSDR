// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Decoders;

/// <summary>
/// Keeps the decoders on the frequency you listen to (Phase 4a P8, ruling I1).
/// <list type="bullet">
/// <item>While "Follow the radio" is on, a retune of the radio moves every enabled decoder's VFO there with
/// <c>zse_vfo_set_offset</c> (never <c>zse_tune_vfo</c>, which would move the centre).</item>
/// <item>Moves are throttled to 4 a second; the last one is always sent. A move that would put the decoder's
/// passband outside the band is skipped.</item>
/// <item>"Moved by the user" is a VFO_CHANGED of a decoder VFO that the follower didn't send (no recent request within
/// 1 Hz). It turns following off and says so. An engine clamp to the band edge never does.</item>
/// </list>
/// UI thread only.
/// </summary>
public sealed class DecoderFollower : IDisposable
{
    public static readonly TimeSpan MoveInterval = TimeSpan.FromMilliseconds(250);
    private const int MaxPending = 8;

    private readonly IEngineClient engine;
    private readonly MainViewModel main;
    private readonly Func<bool> following;
    private readonly Action stopFollowing;
    private readonly Func<IEnumerable<string>> enabledDecoders;
    private readonly TimeProvider time;
    private readonly IUiDispatcher ui;
    private readonly Dictionary<string, List<double>> pending = new(StringComparer.Ordinal);
    private DateTimeOffset lastMove = DateTimeOffset.MinValue;
    private ITimer? timer;
    private bool movePending;
    private bool disposed;

    public DecoderFollower(IEngineClient engine, MainViewModel main, Func<bool> following, Action stopFollowing,
        Func<IEnumerable<string>> enabledDecoders, TimeProvider time, IUiDispatcher ui)
    {
        this.engine = engine ?? throw new ArgumentNullException(nameof(engine));
        this.main = main ?? throw new ArgumentNullException(nameof(main));
        this.following = following ?? throw new ArgumentNullException(nameof(following));
        this.stopFollowing = stopFollowing ?? throw new ArgumentNullException(nameof(stopFollowing));
        this.enabledDecoders = enabledDecoders ?? throw new ArgumentNullException(nameof(enabledDecoders));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        main.PropertyChanged += OnMainChanged;
        main.VfoUpdated += OnVfo;
    }

    /// <summary>How many moves were sent (tests).</summary>
    public int Moves { get; private set; }

    /// <summary>
    /// The offset that puts a decoder of bandwidth <paramref name="bandwidthHz"/> on the radio's frequency, or null when
    /// its passband would leave the band.
    /// </summary>
    public double? OffsetForRadio(double bandwidthHz)
    {
        double offset = main.TunedHz - main.CentreHz;
        double half = main.BandHz / 2;
        if (!double.IsFinite(offset) || half <= 0 || Math.Abs(offset) + (Math.Max(0, bandwidthHz) / 2) > half)
        {
            return null;
        }

        return offset;
    }

    /// <summary>Moves one decoder to the radio's frequency now ("Move to where I'm listening", turning on). False when out of the band.</summary>
    public async Task<EngineResult> MoveNowAsync(string instance)
    {
        double bw = main.AllVfos.TryGetValue(instance, out VfoState? v) ? v.BandwidthHz : 0;
        if (OffsetForRadio(bw) is not double offset)
        {
            return new EngineResult(EngineStatus.OutOfRange, "outside the band");
        }

        Remember(instance, offset);
        Moves++;
        return await engine.SetVfoOffsetAsync(instance, offset).ConfigureAwait(true);
    }

    public void Dispose()
    {
        if (disposed)
        {
            return;
        }

        disposed = true;
        main.PropertyChanged -= OnMainChanged;
        main.VfoUpdated -= OnVfo;
        timer?.Dispose();
    }

    private void OnMainChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(MainViewModel.TunedHz) && following())
        {
            Request();
        }
    }

    /// <summary>Sends now when the last move is 250 ms old, else once the 250 ms are up (with the frequency then).</summary>
    private void Request()
    {
        if (disposed)
        {
            return;
        }

        DateTimeOffset now = time.GetUtcNow();
        if (now - lastMove >= MoveInterval)
        {
            SendAll();
            return;
        }

        if (!movePending)
        {
            movePending = true;
            timer ??= time.CreateTimer(_ => ui.Post(OnTimer), null, Timeout.InfiniteTimeSpan, Timeout.InfiniteTimeSpan);
            timer.Change(lastMove + MoveInterval - now, Timeout.InfiniteTimeSpan);
        }
    }

    private void OnTimer()
    {
        movePending = false;
        if (!disposed && following())
        {
            SendAll();
        }
    }

    private void SendAll()
    {
        lastMove = time.GetUtcNow();
        foreach (string instance in enabledDecoders().ToList())
        {
            if (!main.AllVfos.TryGetValue(instance, out VfoState? v) || OffsetForRadio(v.BandwidthHz) is not double offset)
            {
                continue; // no VFO yet, or the passband would leave the band: skipped
            }

            if (Math.Abs(v.OffsetHz - offset) < 1)
            {
                continue; // already there
            }

            Remember(instance, offset);
            Moves++;
            _ = engine.SetVfoOffsetAsync(instance, offset);
        }
    }

    private void Remember(string instance, double offset)
    {
        if (!pending.TryGetValue(instance, out List<double>? list))
        {
            pending[instance] = list = [];
        }

        list.Add(offset);
        if (list.Count > MaxPending)
        {
            list.RemoveAt(0);
        }
    }

    private void OnVfo(string name, VfoState? state)
    {
        if (disposed || state is null || !DecoderCatalog.IsDecoderInstance(name) || !enabledDecoders().Contains(name))
        {
            return;
        }

        // Review I-1: the first sight of a decoder VFO (it appeared because the decoder was turned on, possibly after the
        // turn-on's own move was sent) is recorded, never taken as a move.
        if (!seen.TryGetValue(name, out double before))
        {
            seen[name] = state.OffsetHz;
            return;
        }

        // Review I-2: an offset that didn't change is never a move by the user (a bandwidth or label update).
        if (Math.Abs(before - state.OffsetHz) <= 1)
        {
            return;
        }

        List<double> list = pending.TryGetValue(name, out List<double>? l) ? l : [];
        int match = list.FindIndex(o => Math.Abs(o - state.OffsetHz) <= 1);
        if (match >= 0)
        {
            list.RemoveRange(0, match + 1); // ours (and any older ones it overtook)
            seen[name] = state.OffsetHz;
            return;
        }

        // An engine clamp of our own move: at the band edge, on the side we asked for (review I-3).
        double half = main.BandHz / 2;
        bool clamped = list.Count > 0 && half > 0 && Math.Abs(state.OffsetHz) >= half - (state.BandwidthHz / 2) - 1
            && Math.Sign(state.OffsetHz) == Math.Sign(list[^1]);
        seen[name] = state.OffsetHz;
        if (clamped)
        {
            list.Clear(); // the engine kept our move inside the band: still ours
            return;
        }

        list.Clear();
        if (following())
        {
            stopFollowing();
        }
    }

    private readonly Dictionary<string, double> seen = new(StringComparer.Ordinal);
    /// <summary>A decoder VFO went away (turned off): it will be new again when it comes back.</summary>
    public void Forget(string instance)
    {
        seen.Remove(instance);
        pending.Remove(instance);
    }
}
