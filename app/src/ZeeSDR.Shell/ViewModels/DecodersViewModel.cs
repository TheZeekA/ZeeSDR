// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.ObjectModel;
using System.Text.Json;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using ZeeSDR.Shell.Decoders;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Palette;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.Shell.ViewModels;

/// <summary>
/// One decoder's card in the Decoders section (Phase 4a P8): title and summary from the help pack, Turn on / Turn off,
/// the status sentence from its telemetry, "Move to where I'm listening" while on, a refusal's sentence, and the
/// preset's offer ("Turn on the {title}"). UI thread only.
/// </summary>
public sealed class DecoderCardViewModel : ObservableObject
{
    private readonly HelpPack help;
    private bool isOn;
    private bool busy;
    private string status = "";
    private DecoderState state;
    private string? error;
    private bool offered;

    internal DecoderCardViewModel(DecoderInfo info, HelpPack help, Func<DecoderCardViewModel, Task> turnOn, Func<DecoderCardViewModel, Task> turnOff,
        Func<DecoderCardViewModel, Task> move)
    {
        Info = info;
        this.help = help;
        Title = help.Text(info.HelpPrefix + ".title");
        Summary = help.Text(info.HelpPrefix + ".summary");
        Badge = info.Experimental ? help.Text(info.HelpPrefix + ".experimental") : null;
        InfoText = TryText(info.HelpPrefix + ".info");
        HelpText = TryText(info.HelpPrefix + ".help");
        ToggleCommand = new AsyncRelayCommand(() => isOn ? turnOff(this) : turnOn(this), () => !busy);
        MoveCommand = new AsyncRelayCommand(() => move(this), () => isOn && !busy);
    }

    public DecoderInfo Info { get; }

    public string Instance => Info.Instance;

    public string Title { get; }

    public string Summary { get; }

    /// <summary>"Experimental: ..." for a decoder not yet confirmed with a real signal (Meteor), else null.</summary>
    public string? Badge { get; }

    /// <summary>A line that is always shown (the SSTV note that pictures may show people), or null.</summary>
    public string? InfoText { get; }

    /// <summary>What it shows, what you need, how to start and why you might see nothing; null when the pack has none for this decoder.</summary>
    public string? HelpText { get; }

    public string HelpHeader => help.Text(HelpKeys.DecodersHelpHeader);

    public bool IsOn
    {
        get => isOn;
        internal set
        {
            if (SetProperty(ref isOn, value))
            {
                OnPropertyChanged(nameof(ToggleText));
                MoveCommand.NotifyCanExecuteChanged();
                if (!value)
                {
                    Status = "";
                    State = DecoderState.Off;
                }
            }
        }
    }

    /// <summary>"Turn on" or "Turn off".</summary>
    public string ToggleText => help.Text(isOn ? HelpKeys.DecodersTurnOff : HelpKeys.DecodersTurnOn);

    public string MoveText => help.Text(HelpKeys.DecodersMove);

    /// <summary>The decoder's own status sentence (telemetry <c>status</c>), or "" while off.</summary>
    public string Status
    {
        get => status;
        internal set => SetProperty(ref status, value);
    }

    public DecoderState State
    {
        get => state;
        internal set => SetProperty(ref state, value);
    }

    /// <summary>Why the last Turn on or Move didn't work, or null.</summary>
    public string? Error
    {
        get => error;
        internal set => SetProperty(ref error, value);
    }

    /// <summary>A preset suggested this decoder: the card shows <see cref="OfferText"/> until it is turned on.</summary>
    public bool OfferedByPreset
    {
        get => offered;
        internal set => SetProperty(ref offered, value);
    }

    public string OfferText => help.Text(HelpKeys.DecodersOffer).Replace("{title}", Title.ToLowerInvariant(), StringComparison.Ordinal);

    public IAsyncRelayCommand ToggleCommand { get; }

    public IAsyncRelayCommand MoveCommand { get; }

    private string? TryText(string key)
    {
        try
        {
            return help.Text(key);
        }
        catch (KeyNotFoundException)
        {
            return null;
        }
    }

    internal bool Busy
    {
        get => busy;
        set
        {
            busy = value;
            ToggleCommand.NotifyCanExecuteChanged();
            MoveCommand.NotifyCanExecuteChanged();
        }
    }
}

/// <summary>
/// The Decoders section (Phase 4a P8, Task 8): a card per decoder of <see cref="DecoderCatalog"/> whose module is loaded
/// (from <c>zse_list_modules</c>, read again on MODULES_CHANGED). Loading sends nothing.
/// <list type="bullet">
/// <item>Turn on: the pager notice first when it was never accepted (Cancel sends nothing); then
/// <c>zse_enable_instance</c>; then, while "Follow the radio" is on and the radio is inside the band, a move to the
/// radio's frequency; then the chip label; then an output client and its tab in the pane.</item>
/// <item>Turn off: the sensitive views are cleared first, then <c>zse_enable_instance(…, 0)</c>, the tab and client go.
/// Messages exist only in memory (P4).</item>
/// <item>Presets only offer a decoder (<see cref="Offer"/>); nothing but these buttons turns one on.</item>
/// </list>
/// UI thread only.
/// </summary>
public sealed class DecodersViewModel : ObservableObject, IDisposable
{
    public const string FollowStoppedId = "decoders-follow-stopped";

    /// <summary>The notification that offers a preset's decoder (<see cref="ShowOffer"/>).</summary>
    public const string OfferNotificationId = "decoder-offer";

    private static readonly TimeSpan DrainTimeout = TimeSpan.FromSeconds(3);

    private readonly IEngineClient engine;
    private readonly MainViewModel main;
    private readonly AppSettingsStore store;
    private readonly IWaterfall waterfall;
    private readonly IUiDispatcher ui;
    private readonly TimeProvider time;
    private readonly HelpPack help;
    private readonly Dictionary<string, DecoderOutputClient> clients = new(StringComparer.Ordinal);
    private bool disposed;
    private bool noticeForSession; // the self-test's acceptance: never saved (ruling I5)
    private bool scanning; // the scanner's last state was scanning or listening

    public DecodersViewModel(IEngineClient engine, MainViewModel main, SettingsCatalog catalog, AppSettingsStore store, IWaterfall waterfall,
        IUiDispatcher ui, TimeProvider time)
    {
        this.engine = engine ?? throw new ArgumentNullException(nameof(engine));
        this.main = main ?? throw new ArgumentNullException(nameof(main));
        ArgumentNullException.ThrowIfNull(catalog);
        this.store = store ?? throw new ArgumentNullException(nameof(store));
        this.waterfall = waterfall ?? throw new ArgumentNullException(nameof(waterfall));
        this.ui = ui ?? throw new ArgumentNullException(nameof(ui));
        this.time = time ?? throw new ArgumentNullException(nameof(time));
        help = main.Help;
        Pane = new DecoderOutputPaneViewModel(store) { Help = help };
        Saver = new PictureSaver(help, () => store.Current.PicturesFolder, log: s => Log?.Invoke(s));
        Settings = new AppDecodersBackend(store, catalog);
        Follower = new DecoderFollower(engine, main, () => store.Current.DecodersFollowRadio, StopFollowing,
            () => Cards.Where(c => c.IsOn).Select(c => c.Instance), time, ui);
        main.TelemetryUpdated += OnTelemetry;
        engine.EventsReceived += OnEvents;
    }

    public ObservableCollection<DecoderCardViewModel> Cards { get; } = [];

    public DecoderOutputPaneViewModel Pane { get; }

    /// <summary>Saves decoder pictures (Meteor, SSTV) into the pictures folder.</summary>
    public PictureSaver Saver { get; }

    /// <summary>The <c>app.decoders</c> backend (the app registers it for the panel).</summary>
    public AppDecodersBackend Settings { get; }

    public DecoderFollower Follower { get; }

    /// <summary>The app's dialogs (the pager notice); null refuses every first turn-on of the pager (tests, start-up).</summary>
    public IDialogs? Dialogs { get; set; }

    /// <summary>Where the client logs (counts and errors only).</summary>
    public Action<string>? Log { get; set; }

    /// <summary>The time zone the tables show times in (tests pin it).</summary>
    public TimeZoneInfo? Zone { get; set; }

    public DecoderCardViewModel? Card(string instance) => Cards.FirstOrDefault(c => c.Instance == instance);

    /// <summary>Reads which decoders the engine has (a card each) and which are on. Sends nothing.</summary>
    public async Task RefreshAsync()
    {
        EngineResult<IReadOnlyList<ModuleInstanceInfo>> r = await engine.ListInstancesAsync().ConfigureAwait(true);
        if (disposed || !r.Ok || r.Value is null)
        {
            return;
        }

        foreach (DecoderInfo info in DecoderCatalog.Known)
        {
            ModuleInstanceInfo? found = r.Value.FirstOrDefault(i => i.Instance == info.Instance && i.Module == info.Module);
            DecoderCardViewModel? card = Card(info.Instance);
            if (found is null)
            {
                if (card is not null)
                {
                    await StopClientAsync(card).ConfigureAwait(true);
                    Cards.Remove(card);
                    Follower.Forget(card.Instance); // review M-9
                }

                continue;
            }

            if (card is null)
            {
                card = new DecoderCardViewModel(info, help, TurnOnAsync, TurnOffAsync, MoveToRadioAsync);
                Cards.Insert(Math.Min(Cards.Count, DecoderCatalog.Known.ToList().IndexOf(info)), card);
            }

            if (found.Enabled && !card.IsOn)
            {
                if (NoticeNeeded(card.Info))
                {
                    // Review M-6: on without the notice ever accepted (another program, an old config): turned off, not shown.
                    await engine.EnableInstanceAsync(card.Instance, false).ConfigureAwait(true);
                    continue;
                }

                card.IsOn = true; // on already (another session's instance): show its output
                await StartClientAsync(card).ConfigureAwait(true);
            }
            else if (!found.Enabled && card.IsOn)
            {
                await StopClientAsync(card).ConfigureAwait(true);
                card.IsOn = false;
                Follower.Forget(card.Instance); // review M-9
            }
        }
    }

    /// <summary>A preset suggests the decoder of <paramref name="module"/>: its card offers "Turn on the …". Nothing is turned on (P10).</summary>
    public void Offer(string? module)
    {
        foreach (DecoderCardViewModel c in Cards)
        {
            c.OfferedByPreset = module is not null && c.Info.Module == module && !c.IsOn;
        }
    }

    /// <summary>
    /// A preset the user picked suggests the decoder of <paramref name="module"/> (owner bug, 0.2.0-beta.2: the card's offer
    /// alone sat in the Decoders section, which starts collapsed): a notification asks "Turn on the ...?" with a button that
    /// turns it on (the pager notice still comes first), and says to press Start while the radio is stopped. Nothing is
    /// turned on until the button is pressed (P10).
    /// </summary>
    public void ShowOffer(string? module)
    {
        Offer(module);
        if (Cards.FirstOrDefault(c => module is not null && c.Info.Module == module && !c.IsOn) is not { } card)
        {
            return;
        }

        string title = card.Title.ToLowerInvariant();
        string message = main.RunState == RunState.Running ? card.Summary : card.Summary + " " + help.Text(HelpKeys.DecodersOfferStopped);
        main.Notifications.Show(new ShellNotification(OfferNotificationId, NotificationSeverity.Informational,
            help.Text(HelpKeys.DecodersOfferAsk).Replace("{title}", title, StringComparison.Ordinal), message,
            [new NotificationAction(card.OfferText, async () =>
            {
                if (await TurnOnAsync(card).ConfigureAwait(true))
                {
                    main.Notifications.Dismiss(OfferNotificationId);
                }
            })]));
    }

    /// <summary>True while a decoder with a first-use notice (pager, APRS) has not had it accepted, and the self-test has not stood in for it.</summary>
    private bool NoticeNeeded(DecoderInfo info) =>
        info.NeedsNotice && !noticeForSession && !(info.IsAprs ? store.Current.AprsNoticeAccepted : store.Current.PagerNoticeAccepted);

    /// <summary>Turns a decoder on (see the class remarks). Returns true when it is on.</summary>
    public async Task<bool> TurnOnAsync(DecoderCardViewModel card)
    {
        ArgumentNullException.ThrowIfNull(card);
        if (card.IsOn || card.Busy)
        {
            return card.IsOn;
        }

        card.Busy = true;
        try
        {
            card.Error = null;
            if (NoticeNeeded(card.Info))
            {
                bool? accepted = Dialogs is { } d
                    ? await (card.Info.IsAprs ? d.ShowAprsNoticeAsync() : d.ShowPagerNoticeAsync()).ConfigureAwait(true)
                    : false;
                if (accepted is null)
                {
                    card.Error = help.Text(HelpKeys.DecodersDialogBusy); // review M-10: another window is open
                    return false;
                }

                if (accepted is false)
                {
                    return false; // Cancel: nothing sent
                }

                if (card.Info.IsAprs)
                {
                    store.Update(s => s.AprsNoticeAccepted = true);
                }
                else
                {
                    store.Update(s => s.PagerNoticeAccepted = true);
                }
            }

            EngineResult on = await engine.EnableInstanceAsync(card.Instance, true).ConfigureAwait(true);
            if (!on.Ok)
            {
                card.Error = string.IsNullOrEmpty(on.Message) ? help.Text(HelpKeys.DecodersCouldNotTurnOn) : on.Message;
                return false;
            }

            card.IsOn = true;
            card.OfferedByPreset = false;
            if (store.Current.DecodersFollowRadio)
            {
                await Follower.MoveNowAsync(card.Instance).ConfigureAwait(true); // skipped outside the band
            }

            waterfall.SetVfoLabel(card.Instance, card.Info.VfoLabel);
            await StartClientAsync(card).ConfigureAwait(true);
            return true;
        }
        finally
        {
            card.Busy = false;
        }
    }

    /// <summary>Turns a decoder off: its sensitive views are cleared first, then the engine instance, the tab and the client.</summary>
    public async Task TurnOffAsync(DecoderCardViewModel card)
    {
        ArgumentNullException.ThrowIfNull(card);
        if (!card.IsOn || card.Busy)
        {
            return;
        }

        card.Busy = true;
        try
        {
            Pane.Tab(card.Instance)?.ClearSensitive();
            EngineResult off = await engine.EnableInstanceAsync(card.Instance, false).ConfigureAwait(true);
            if (!off.Ok)
            {
                // Review M-8: it is still on in the engine, so the card stays on (its rows were cleared) and says why.
                card.Error = string.IsNullOrEmpty(off.Message) ? help.Text(HelpKeys.DecodersCouldNotTurnOff) : off.Message;
                return;
            }

            await StopClientAsync(card, drain: true).ConfigureAwait(true);
            card.IsOn = false;
            Follower.Forget(card.Instance);
        }
        finally
        {
            card.Busy = false;
        }
    }

    /// <summary>
    /// A preset was applied (owner bug, 0.2.0-beta.5): every decoder that is on and isn't the preset's own
    /// (<paramref name="keepModule"/>) is turned off, and the status bar says so. Returns how many went off.
    /// </summary>
    public async Task<int> TurnOffAllExceptAsync(string? keepModule)
    {
        int n = 0;
        foreach (DecoderCardViewModel card in Cards.Where(c => c.IsOn && c.Info.Module != keepModule).ToList())
        {
            await TurnOffAsync(card).ConfigureAwait(true);
            if (!card.IsOn)
            {
                n++;
                main.Status.PostMessage(help.Text(HelpKeys.DecodersOffForPreset).Replace("{title}", card.Title.ToLowerInvariant(), StringComparison.Ordinal),
                    StatusPriority.Info, TimeSpan.FromSeconds(6));
            }
        }

        return n;
    }

    /// <summary>
    /// A scan started (owner bug, 0.2.0-beta.5: "Start Scanner after VOR"): a decoder follows the radio, and the scan moves
    /// it all the time, so every decoder that is on is turned off (its pane goes with it) and the status bar says so.
    /// </summary>
    private async Task TurnOffForScanAsync()
    {
        bool any = false;
        foreach (DecoderCardViewModel card in Cards.Where(c => c.IsOn).ToList())
        {
            await TurnOffAsync(card).ConfigureAwait(true);
            any |= !card.IsOn;
        }

        if (any && !disposed)
        {
            main.Status.PostMessage(help.Text(HelpKeys.DecodersOffForScan), StatusPriority.Info, TimeSpan.FromSeconds(8));
        }
    }

    /// <summary>
    /// The self-test only (ruling I5): the pager notice counts as accepted until the app closes. Nothing is saved, so
    /// the user still sees the notice the first time they turn the decoder on.
    /// </summary>
    public void AcceptNoticeForSelfTest() => noticeForSession = true;

    /// <summary>"Move to where I'm listening".</summary>
    public async Task MoveToRadioAsync(DecoderCardViewModel card)
    {
        ArgumentNullException.ThrowIfNull(card);
        EngineResult r = await Follower.MoveNowAsync(card.Instance).ConfigureAwait(true);
        card.Error = r.Ok ? null : help.Text(HelpKeys.DecodersOutsideBand);
    }

    /// <summary>The palette's "Turn on the pager decoder" / "Turn off the pager decoder", one per card.</summary>
    public IEnumerable<PaletteAction> PaletteActions() => Cards.Select(c =>
    {
        string title = help.Text((c.IsOn ? HelpKeys.DecodersPaletteOff : HelpKeys.DecodersPaletteOn)).Replace("{title}", c.Title.ToLowerInvariant(), StringComparison.Ordinal);
        return new PaletteAction(title, "decoder " + c.Info.VfoLabel.ToLowerInvariant(), () => c.IsOn ? TurnOffAsync(c) : TurnOnAsync(c));
    }).ToList();

    /// <summary>Every decoder's rows are forgotten (exit). The engine turns decoders off at its next start (ruling B2).</summary>
    public void Dispose()
    {
        if (disposed)
        {
            return;
        }

        disposed = true;
        main.TelemetryUpdated -= OnTelemetry;
        engine.EventsReceived -= OnEvents;
        Follower.Dispose();
        foreach (DecoderOutputClient c in clients.Values)
        {
            c.Dispose();
        }

        clients.Clear();
        Pane.Clear();
    }

    private void StopFollowing()
    {
        Settings.SetFollowRadio(false);
        main.Notifications.Show(new ShellNotification(FollowStoppedId, NotificationSeverity.Informational, help.Text(HelpKeys.DecodersTitle),
            help.Text(HelpKeys.DecodersFollowStopped), []));
    }

    private async Task StartClientAsync(DecoderCardViewModel card)
    {
        if (clients.ContainsKey(card.Instance))
        {
            return;
        }

        var client = new DecoderOutputClient(engine, card.Instance, ui, s => Log?.Invoke(s), time);
        clients[card.Instance] = client;
        if (!await client.StartAsync(CancellationToken.None).ConfigureAwait(true) || disposed || !clients.ContainsKey(card.Instance))
        {
            return; // no protocol 1 (logged): the card still works, without a tab
        }

        Pane.Add(new DecoderTabViewModel(card.Info, client, help, time, ui, Zone, Saver, () => store.Current.AutoSavePictures));
    }

    /// <summary>Removes the tab and the client; with <paramref name="drain"/>, one last fetch first (the module flushed its picture while turning off).</summary>
    private async Task StopClientAsync(DecoderCardViewModel card, bool drain = false)
    {
        if (drain && clients.TryGetValue(card.Instance, out DecoderOutputClient? last))
        {
            await last.DrainAsync(DrainTimeout).ConfigureAwait(true);
        }

        Pane.Remove(card.Instance);
        if (clients.Remove(card.Instance, out DecoderOutputClient? c))
        {
            c.Dispose();
        }
    }

    private void OnTelemetry(SettingId id, JsonElement v)
    {
        if (id.Owner == "Scanner" && id.Key == "state")
        {
            bool now = v.ValueKind == JsonValueKind.String && v.GetString() is "scanning" or "listening";
            if (now && !scanning && !disposed)
            {
                _ = TurnOffForScanAsync();
            }

            scanning = now;
            return;
        }

        if (disposed || Card(id.Owner) is not { } card)
        {
            return;
        }

        bool live = card.IsOn || card.Busy; // also while turning on: the decoder's first status can come before Enable returns
        if (id.Key == "status" && live)
        {
            card.Status = v.ValueKind == JsonValueKind.String ? DecoderText.Clean(v.GetString(), 200) : "";
        }
        else if (id.Key == "state" && live)
        {
            card.State = DecoderProtocol.ParseState(v.ValueKind == JsonValueKind.String ? v.GetString() : null);
        }

        if (Pane.Tab(id.Owner) is { } tab)
        {
            tab.OnTelemetry(id.Key, v);
        }
        else if (clients.TryGetValue(id.Owner, out DecoderOutputClient? c))
        {
            c.OnTelemetry(id.Key, v);
        }
    }

    private void OnEvents(IReadOnlyList<EngineEvent> batch)
    {
        if (disposed)
        {
            return;
        }

        bool modules = false;
        foreach (EngineEvent e in batch)
        {
            if (e.Type is EngineEventType.SourceStopped or EngineEventType.SourceStarted or EngineEventType.ModulesChanged)
            {
                foreach (DecoderOutputClient c in clients.Values)
                {
                    c.OnEngineEvent(e.Type); // B3: the last rows after a stop are still read
                }
            }

            modules |= e.Type == EngineEventType.ModulesChanged;
        }

        if (modules)
        {
            _ = RefreshAsync();
        }
    }
}
