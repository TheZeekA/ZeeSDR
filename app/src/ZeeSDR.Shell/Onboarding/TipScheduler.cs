// SPDX-License-Identifier: GPL-3.0-or-later
using System.ComponentModel;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Onboarding;

/// <summary>
/// Decides when the six first-use TeachingTips show (plan P4): each at most once (seen when shown, kept in
/// <c>TipsSeen</c>), one at a time, at least <see cref="MinGap"/> apart, and never while <see cref="IsBlocked"/> (the
/// wizard, a dialog or the palette is open). Requests that cannot show yet wait in a first-in, first-out queue without
/// duplicates; a 1 s timer re-checks only while that queue is non-empty. The window shows the tip
/// (<see cref="ShowRequested"/>) and reports back with <see cref="Shown"/>, <see cref="Closed"/> and
/// <see cref="TargetUnavailable"/>. UI thread only; its timers post to the UI dispatcher.
/// </summary>
/// <remarks><c>TipsSeen</c> is read from the store on every decision, never cached (R31).</remarks>
public sealed class TipScheduler : IDisposable
{
    public static readonly TimeSpan MinGap = TimeSpan.FromSeconds(20);
    public static readonly TimeSpan AfterStart = TimeSpan.FromSeconds(5);

    /// <summary>How long a source runs before the zoom tip is asked for.</summary>
    public static readonly TimeSpan ZoomAfter = TimeSpan.FromSeconds(60);

    /// <summary>How long a source with a gain mode runs before the gain tip is asked for.</summary>
    public static readonly TimeSpan GainAfter = TimeSpan.FromSeconds(90);

    /// <summary>How often waiting requests are re-checked.</summary>
    public static readonly TimeSpan Poll = TimeSpan.FromSeconds(1);

    /// <summary>A tune that moves further than this asks for the mode tip.</summary>
    public const double ModeJumpHz = 2_000_000;

    private const string SourcePrefix = "source.";
    private const string BandwidthKey = "bandwidth";
    private const string GainModeKey = "gainMode";
    private static readonly string[] All = [TipIds.Tune, TipIds.Vfo, TipIds.Zoom, TipIds.Mode, TipIds.Bandwidth, TipIds.Gain];

    private readonly MainViewModel main;
    private readonly SettingsCatalog catalog;
    private readonly AppSettingsStore store;
    private readonly HelpPack help;
    private readonly IUiDispatcher ui;
    private readonly TimeProvider time;
    private readonly List<string> queue = [];
    private readonly List<ITimer> runTimers = [];

    private bool enabled = true;
    private string? open;
    private bool openFellBack;
    private DateTimeOffset? lastAt;
    private ITimer? poll;
    private int runGeneration;
    private double lastTunedHz;
    private int tuneCount;
    private bool disposed;

    public TipScheduler(MainViewModel main, SettingsCatalog catalog, AppSettingsStore store, HelpPack help, IUiDispatcher ui, TimeProvider time)
    {
        this.main = main ?? throw new ArgumentNullException(nameof(main));
        this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
        this.store = store ?? throw new ArgumentNullException(nameof(store));
        this.help = help ?? throw new ArgumentNullException(nameof(help));
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        lastTunedHz = main.TunedHz;
        main.SourceStarted += OnSourceStarted;
        main.SourceStopped += OnSourceStopped;
        main.OverloadChanged += OnOverloadChanged;
        main.PropertyChanged += OnMainPropertyChanged;
        catalog.Changed += OnCatalogChanged;
    }

    /// <summary>
    /// False under <c>--skip-onboarding</c> or while the wizard is pending (the composition sets it): requests are
    /// dropped and waiting ones are forgotten. Setting it true shows nothing by itself.
    /// </summary>
    public bool Enabled
    {
        get => enabled;
        set
        {
            enabled = value;
            if (!value)
            {
                queue.Clear();
                StopPoll();
            }
        }
    }

    /// <summary>True while something else is in front (the wizard, a dialog, the palette): tips wait.</summary>
    public Func<bool> IsBlocked { get; set; } = () => false;

    /// <summary>Show this tip now. The window answers with <see cref="Shown"/> (or <see cref="TargetUnavailable"/>), then <see cref="Closed"/>.</summary>
    public event Action<TipRequest>? ShowRequested;

    /// <summary>Asks for the tip <paramref name="id"/> (a <see cref="TipIds"/> value). Ignored when it was seen, is open or waits already.</summary>
    public void Request(string id)
    {
        ArgumentNullException.ThrowIfNull(id);
        if (disposed || !enabled || !All.Contains(id, StringComparer.Ordinal) || Seen(id) || id == open ||
            queue.Contains(id, StringComparer.Ordinal))
        {
            return;
        }

        queue.Add(id);
        TryShow();
    }

    /// <summary>The window showed <paramref name="id"/>: it is seen and never shows again (until <see cref="ResetSeen"/>).</summary>
    public void Shown(string id)
    {
        ArgumentNullException.ThrowIfNull(id);
        if (!Seen(id))
        {
            store.Update(a =>
            {
                if (!a.TipsSeen.Contains(id, StringComparer.Ordinal))
                {
                    a.TipsSeen.Add(id);
                }
            });
        }
    }

    /// <summary>The tip <paramref name="id"/> closed; the next one may follow after <see cref="MinGap"/>.</summary>
    public void Closed(string id)
    {
        ArgumentNullException.ThrowIfNull(id);
        if (id != open)
        {
            return;
        }

        open = null;
        openFellBack = false;
        lastAt = time.GetUtcNow();
        TryShow();
    }

    /// <summary>
    /// The tip's target is hidden or not realised: it is asked for once more at the side-panel toggle, prefixed
    /// "In the settings panel: ". A second report closes it.
    /// </summary>
    public void TargetUnavailable(string id)
    {
        ArgumentNullException.ThrowIfNull(id);
        if (id != open || disposed)
        {
            return;
        }

        if (openFellBack)
        {
            Closed(id);
            return;
        }

        openFellBack = true;
        TipText t = TipFor(id);
        ShowRequested?.Invoke(new TipRequest(id, TipTargets.SidePanelToggle, new TipText(t.Title, help.Text(HelpKeys.TipFallbackPrefix) + t.Text), true));
    }

    /// <summary>
    /// For the app's self-test (one tip right after another): forgets when the last tip showed, so the next one doesn't
    /// wait <see cref="MinGap"/>.
    /// </summary>
    internal void ForgetLastTipForTest() => lastAt = null;

    /// <summary>"Show the tips again": forgets which tips were seen and which coaching rules were muted.</summary>
    public void ResetSeen() => store.Update(a =>
    {
        a.TipsSeen.Clear();
        a.CoachingMuted.Clear();
    });

    public void Dispose()
    {
        if (disposed)
        {
            return;
        }

        disposed = true;
        main.SourceStarted -= OnSourceStarted;
        main.SourceStopped -= OnSourceStopped;
        main.OverloadChanged -= OnOverloadChanged;
        main.PropertyChanged -= OnMainPropertyChanged;
        catalog.Changed -= OnCatalogChanged;
        CancelRunTimers();
        StopPoll();
        queue.Clear();
    }

    private static string Target(string id) => id switch
    {
        TipIds.Mode => TipTargets.ModePicker,
        TipIds.Bandwidth => TipTargets.BandwidthRow,
        TipIds.Gain => TipTargets.GainRow,
        _ => TipTargets.Waterfall,
    };

    private bool Seen(string id) => store.Current.TipsSeen.Contains(id, StringComparer.Ordinal);

    private void TryShow()
    {
        if (disposed)
        {
            return;
        }

        queue.RemoveAll(Seen);

        // A waiting tip whose row has been hidden meanwhile (a mode without bandwidth, a source without a gain mode) is
        // dropped unseen: a later trigger may ask for it again.
        queue.RemoveAll(id => !TargetShown(id));
        if (queue.Count == 0)
        {
            StopPoll();
            return;
        }

        DateTimeOffset now = time.GetUtcNow();
        if (!enabled || open is not null || (lastAt is { } last && now - last < MinGap) || IsBlocked())
        {
            EnsurePoll();
            return;
        }

        string id = queue[0];
        queue.RemoveAt(0);
        open = id;
        openFellBack = false;
        lastAt = now;
        if (queue.Count == 0)
        {
            StopPoll();
        }

        ShowRequested?.Invoke(new TipRequest(id, Target(id), TipFor(id), false));
    }

    /// <summary>The tip's text; the zoom tip follows the wheel mode (the pack's entry is the tune-mode wording).</summary>
    private TipText TipFor(string id)
    {
        TipText t = help.Tip(id);
        return id == TipIds.Zoom && store.Current.Display.Clamped().WheelMode == "zoom"
            ? new TipText(t.Title, help.Text(HelpKeys.TipZoomWheelZoom))
            : t;
    }

    private void EnsurePoll()
    {
        if (poll is null && !disposed)
        {
            poll = time.CreateTimer(_ => ui.Post(OnPoll), null, Poll, Poll);
        }
    }

    private void StopPoll()
    {
        poll?.Dispose();
        poll = null;
    }

    /// <summary>UI thread (posted by the poll timer).</summary>
    private void OnPoll()
    {
        if (!disposed && poll is not null)
        {
            TryShow();
        }
    }

    private void OnSourceStarted()
    {
        if (disposed)
        {
            return;
        }

        CancelRunTimers();
        int generation = runGeneration;
        After(AfterStart, generation, () => Request(TipIds.Tune));
        After(ZoomAfter, generation, () => Request(TipIds.Zoom));
        if (SourceHasGainMode())
        {
            After(GainAfter, generation, () =>
            {
                if (SourceHasGainMode())
                {
                    Request(TipIds.Gain);
                }
            });
        }
    }

    private void OnSourceStopped(string reason) => CancelRunTimers();

    private void OnOverloadChanged(bool on)
    {
        // Only a source with a shown gain mode row gets the gain tip: nothing hidden gets a tip.
        if (on && !disposed && SourceHasGainMode())
        {
            Request(TipIds.Gain);
        }
    }

    private void OnMainPropertyChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (disposed || e.PropertyName != nameof(MainViewModel.TunedHz))
        {
            return;
        }

        double hz = main.TunedHz;
        double moved = Math.Abs(hz - lastTunedHz);
        lastTunedHz = hz;

        // Only a tune while a source runs counts: the frequency the engine reports as it starts up (0 → 100 MHz) is no
        // user's tune, and would ask for the mode tip before anything is on screen.
        if (moved == 0 || main.RunState != RunState.Running)
        {
            return;
        }

        tuneCount++;
        if (Seen(TipIds.Tune))
        {
            Request(TipIds.Vfo);
        }

        if (tuneCount >= 2)
        {
            Request(TipIds.Zoom);
        }

        if (moved > ModeJumpHz)
        {
            Request(TipIds.Mode);
        }
    }

    private void OnCatalogChanged(SettingsCatalogChange change)
    {
        if (disposed || change.Kind != SettingsChangeKind.Values || !change.Keys.Contains("mode") || !main.Sync.RadioInstances.Contains(change.Owner))
        {
            return;
        }

        // The mode's visibility flips arrive in the same engine batch, just after the value: decide once the batch has landed,
        // and only when the bandwidth row is shown in the new mode.
        string owner = change.Owner;
        ui.Post(() =>
        {
            if (!disposed && RowShown(new SettingId(owner, BandwidthKey)))
            {
                Request(TipIds.Bandwidth);
            }
        });
    }

    private bool SourceHasGainMode() => main.SelectedSource is { } src && RowShown(new SettingId(SourcePrefix + src, GainModeKey));

    /// <summary>True when the row is visible and shown by the current tier (or pinned).</summary>
    private bool RowShown(SettingId id) =>
        catalog.TryGet(id, out SettingDescriptor d) && TierFilter.IsShown(d, main.Tier, store.IsPinned(id));

    /// <summary>The bandwidth row of the selected radio.</summary>
    private SettingId? BandwidthRow() =>
        (main.SelectedVfo?.Name ?? main.Sync.RadioInstances.Order(StringComparer.Ordinal).FirstOrDefault()) is { } radio
            ? new SettingId(radio, BandwidthKey)
            : null;

    /// <summary>Whether the tip's target row is still shown (tips without a settings row always are).</summary>
    private bool TargetShown(string id) => id switch
    {
        TipIds.Bandwidth => BandwidthRow() is { } row && RowShown(row),
        TipIds.Gain => SourceHasGainMode(),
        _ => true,
    };

    private void After(TimeSpan delay, int generation, Action then)
    {
        runTimers.Add(time.CreateTimer(_ => ui.Post(() =>
        {
            if (!disposed && generation == runGeneration)
            {
                then();
            }
        }), null, delay, Timeout.InfiniteTimeSpan));
    }

    private void CancelRunTimers()
    {
        ++runGeneration;
        foreach (ITimer t in runTimers)
        {
            t.Dispose();
        }

        runTimers.Clear();
    }
}
