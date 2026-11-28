// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.Shell.Onboarding;

/// <summary>
/// Live coaching (plan P5): plain advice when the signal clips, when the squelch has muted everything for 20 s, and a
/// checklist when nothing strong arrives in the first 30 s after a start. Each rule speaks at most once per
/// <see cref="RepeatAfter"/>, never over a higher-priority status message (a lost device), and never changes a setting:
/// its only actions open the preset picker or mute the rule. UI thread only; its timers post to the UI dispatcher.
/// </summary>
/// <remarks>
/// <c>Coaching</c> and <c>CoachingMuted</c> are read from the store on every decision, never cached, because
/// "Show the tips again" and <c>app.help/coaching</c> change them while the app runs (R31).
/// </remarks>
public sealed class Coach : IDisposable
{
    public static readonly TimeSpan RepeatAfter = TimeSpan.FromMinutes(5);
    public static readonly TimeSpan SquelchAfter = TimeSpan.FromSeconds(20);
    public static readonly TimeSpan NothingAfter = TimeSpan.FromSeconds(30);
    public static readonly TimeSpan MessageTime = TimeSpan.FromSeconds(10);

    /// <summary>The SNR the selected VFO must reach within <see cref="NothingAfter"/> for "nothing received" to stay quiet.</summary>
    public const double NothingSnrDb = 6;

    /// <summary>The notification id of the "nothing received" checklist.</summary>
    public const string NothingReceivedNotificationId = "coach-nothing-received";

    private const string SourcePrefix = "source.";
    private const string FileSource = "File";
    private const string SquelchEnabledKey = "squelchEnabled";
    private const string SquelchOpenKey = "squelchOpen";
    private const string SnrKey = "snrDb";

    private readonly MainViewModel main;
    private readonly SettingsCatalog catalog;
    private readonly AppSettingsStore store;
    private readonly HelpPack help;
    private readonly IUiDispatcher ui;
    private readonly TimeProvider time;
    private readonly Dictionary<string, DateTimeOffset> lastFired = new(StringComparer.Ordinal);

    private bool running;
    private bool? squelchOpen;
    private ITimer? squelchTimer;
    private int squelchGeneration;
    private ITimer? nothingTimer;
    private int nothingGeneration;
    private bool signalSeen;
    private bool disposed;

    public Coach(MainViewModel main, SettingsCatalog catalog, AppSettingsStore store, HelpPack help, IUiDispatcher ui, TimeProvider time)
    {
        this.main = main ?? throw new ArgumentNullException(nameof(main));
        this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
        this.store = store ?? throw new ArgumentNullException(nameof(store));
        this.help = help ?? throw new ArgumentNullException(nameof(help));
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        running = main.RunState == RunState.Running;
        main.SourceStarted += OnSourceStarted;
        main.SourceStopped += OnSourceStopped;
        main.OverloadChanged += OnOverloadChanged;
        main.TelemetryUpdated += OnTelemetry;
        catalog.Changed += OnCatalogChanged;
    }

    /// <summary>Opens the preset picker (the checklist's "Choose a preset"). The composition sets it.</summary>
    public Func<Task>? ChoosePreset { get; set; }

    /// <summary>A rule spoke (its <see cref="CoachRules"/> id).</summary>
    public event Action<string>? Fired;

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
        main.TelemetryUpdated -= OnTelemetry;
        catalog.Changed -= OnCatalogChanged;
        CancelSquelch();
        CancelNothing();
    }

    /// <summary>Runs the overload rule as if <c>OverloadChanged(true)</c> arrived (the app's self-test).</summary>
    /// <remarks>It speaks even with no source running: the self-test drives it without starting one.</remarks>
    internal void SimulateOverloadForTest() => Overloaded(requireRunning: false);

    private string? RadioOwner => main.SelectedVfo?.Name ?? main.Sync.RadioInstances.Order(StringComparer.Ordinal).FirstOrDefault();

    /// <summary>Coaching is on, the rule isn't muted, and it hasn't spoken in the last <see cref="RepeatAfter"/>.</summary>
    private bool MaySpeak(string rule)
    {
        AppSettings s = store.Current;
        if (disposed || !s.Coaching || s.CoachingMuted.Contains(rule, StringComparer.Ordinal))
        {
            return false;
        }

        return !lastFired.TryGetValue(rule, out DateTimeOffset last) || time.GetUtcNow() - last >= RepeatAfter;
    }

    private void Spoke(string rule)
    {
        lastFired[rule] = time.GetUtcNow();
        Fired?.Invoke(rule);
    }

    /// <summary>Posts <paramref name="text"/> in the status bar unless a more important message is showing.</summary>
    private bool Post(string rule, string text)
    {
        if (!MaySpeak(rule) || main.Status.MessagePriority > StatusPriority.Coaching)
        {
            return false;
        }

        main.Status.PostMessage(text, StatusPriority.Coaching, MessageTime);
        Spoke(rule);
        return true;
    }

    private void OnSourceStarted()
    {
        if (disposed)
        {
            return;
        }

        running = true;
        squelchOpen = null;
        CancelSquelch();
        CancelNothing();
        signalSeen = false;
        if (main.SelectedSource is { } src && src != FileSource && MaySpeak(CoachRules.NothingReceived))
        {
            int generation = ++nothingGeneration;
            nothingTimer = time.CreateTimer(_ => ui.Post(() => OnNothingTimer(generation)), null, NothingAfter, Timeout.InfiniteTimeSpan);
        }
    }

    private void OnSourceStopped(string reason)
    {
        running = false;
        squelchOpen = null;
        CancelSquelch();
        CancelNothing();
    }

    private void OnOverloadChanged(bool on)
    {
        if (on)
        {
            Overloaded(requireRunning: true);
        }
    }

    /// <summary>The overload rule: only while a source runs (a stale clip report after Stop says nothing), unless the self-test asks.</summary>
    private void Overloaded(bool requireRunning)
    {
        if (disposed || (requireRunning && !running))
        {
            return;
        }

        bool auto = main.SelectedSource is { } src &&
            catalog.ValueOf(new SettingId(SourcePrefix + src, "gainMode")) is { ValueKind: JsonValueKind.String } mode && mode.GetString() == "auto";
        Post(CoachRules.Overload, help.Text(auto ? HelpKeys.CoachOverloadAuto : HelpKeys.CoachOverload));
    }

    private void OnTelemetry(SettingId id, JsonElement value)
    {
        if (disposed || !running || id.Owner != RadioOwner)
        {
            return;
        }

        if (id.Key == SquelchOpenKey)
        {
            squelchOpen = value.ValueKind switch
            {
                JsonValueKind.True => true,
                JsonValueKind.False => false,
                _ => null,
            };
            UpdateSquelch();
        }
        else if (id.Key == SnrKey && value.ValueKind == JsonValueKind.Number && value.TryGetDouble(out double snr) &&
            double.IsFinite(snr) && snr >= NothingSnrDb)
        {
            signalSeen = true;
            CancelNothing();
        }
    }

    private void OnCatalogChanged(SettingsCatalogChange change)
    {
        if (!disposed && running && change.Owner == RadioOwner &&
            (change.Kind is SettingsChangeKind.OwnerReplaced or SettingsChangeKind.OwnerRemoved || change.Keys.Contains(SquelchEnabledKey)))
        {
            UpdateSquelch();
        }
    }

    private bool SquelchEnabled =>
        RadioOwner is { } radio && catalog.ValueOf(new SettingId(radio, SquelchEnabledKey)).ValueKind == JsonValueKind.True;

    /// <summary>Arms the 20 s check while the squelch is on and closed; anything else cancels it.</summary>
    private void UpdateSquelch()
    {
        if (!running || squelchOpen != false || !SquelchEnabled)
        {
            CancelSquelch();
            return;
        }

        if (squelchTimer is null && MaySpeak(CoachRules.SquelchClosed))
        {
            int generation = ++squelchGeneration;
            squelchTimer = time.CreateTimer(_ => ui.Post(() => OnSquelchTimer(generation)), null, SquelchAfter, Timeout.InfiniteTimeSpan);
        }
    }

    /// <summary>UI thread (posted by the squelch timer).</summary>
    private void OnSquelchTimer(int generation)
    {
        if (disposed || generation != squelchGeneration)
        {
            return;
        }

        CancelSquelch();
        if (running && squelchOpen == false && SquelchEnabled)
        {
            Post(CoachRules.SquelchClosed, help.Text(HelpKeys.CoachSquelch));
        }
    }

    /// <summary>UI thread (posted by the 30 s timer).</summary>
    private void OnNothingTimer(int generation)
    {
        if (disposed || generation != nothingGeneration)
        {
            return;
        }

        CancelNothing();
        if (!running || signalSeen || main.SelectedSource is null or FileSource || !MaySpeak(CoachRules.NothingReceived))
        {
            return;
        }

        main.Notifications.Show(new ShellNotification(NothingReceivedNotificationId, NotificationSeverity.Informational,
            help.Text(HelpKeys.CoachNothingTitle), string.Join("\n", help.Lines(HelpKeys.CoachChecklistSteps)),
            [
                new NotificationAction(help.Text(HelpKeys.CoachChoosePreset), () => ChoosePreset?.Invoke() ?? Task.CompletedTask),
                new NotificationAction(help.Text(HelpKeys.CoachDontShowAgain), () =>
                {
                    Mute(CoachRules.NothingReceived);
                    main.Notifications.Dismiss(NothingReceivedNotificationId);
                    return Task.CompletedTask;
                }),
            ]));
        Spoke(CoachRules.NothingReceived);
    }

    private void Mute(string rule) => store.Update(a =>
    {
        if (!a.CoachingMuted.Contains(rule, StringComparer.Ordinal))
        {
            a.CoachingMuted.Add(rule);
        }
    });

    private void CancelSquelch()
    {
        ++squelchGeneration;
        squelchTimer?.Dispose();
        squelchTimer = null;
    }

    private void CancelNothing()
    {
        ++nothingGeneration;
        nothingTimer?.Dispose();
        nothingTimer = null;
    }
}
