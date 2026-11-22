// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;
using System.Globalization;
using System.Net.Http;
using System.Runtime.InteropServices;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using ZeeSDR.App.Services;
using ZeeSDR.Native.Devices;
using ZeeSDR.Native.Engine;
using ZeeSDR.Native.Interop;
using ZeeSDR.Native.Render;
using ZeeSDR.Shell;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Import;
using ZeeSDR.Shell.Onboarding;
using ZeeSDR.Shell.Palette;
using ZeeSDR.Shell.Presets;
using ZeeSDR.Shell.Satellites;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Shell.Waterfall;

namespace ZeeSDR.App.Composition;

/// <summary>
/// Builds and owns every service and view-model of the window, starts them (<see cref="StartAsync"/>) and shuts them
/// down in order (<see cref="ShutdownAsync"/>). UI thread only.
/// </summary>
/// <remarks>
/// Wiring that the view-models leave to the app:
/// <list type="bullet">
/// <item>The band plans come from <see cref="BandPlanCatalog"/>: its names feed the display settings, its normalised JSON
/// the waterfall, and its <c>Changed</c> rebuilds the display owner and re-applies the display. It is read off the UI
/// thread at startup and after an import.</item>
/// <item><see cref="MainViewModel"/> is the only writer of the tier (the panel does not follow the engine's echoes).</item>
/// <item>An SDR++ import ends with <see cref="MainViewModel.RefreshAfterImportAsync"/>.</item>
/// <item>The display settings' backend applies through <see cref="MainViewModel.ApplyDisplay"/>; after the renderer
/// attaches (Task 13) <see cref="OnRendererAttached"/> rebuilds the display owner (the renderer's palette names) and
/// applies the display again.</item>
/// </list>
/// </remarks>
public sealed class ShellComposition
{
    /// <summary>The engine ABI this app is built for (<c>zse_abi_version</c>).</summary>
    public const uint EngineAbi = 3;

    /// <summary>The renderer ABI this app is built for (<c>zsr_abi_version</c>).</summary>
    public const uint RendererAbi = 3;

    /// <summary>How long the engine gets to stop at shutdown.</summary>
    public static readonly TimeSpan EngineStopTimeout = TimeSpan.FromSeconds(20);

    /// <summary>How long a shutdown waits for a startup still under way.</summary>
    private static readonly TimeSpan StartupWaitAtShutdown = TimeSpan.FromSeconds(30);

    /// <summary>How long a shutdown waits for an SDR++ import still being applied.</summary>
    private static readonly TimeSpan ImportWaitAtShutdown = TimeSpan.FromSeconds(15);

    /// <summary>The most entries <see cref="SettingsSent"/> keeps.</summary>
    public const int MaxSentRecorded = 4096;

    private const string PaletteSetAsideId = "palette-set-aside";
    private const string MuteOwner = "core";
    private const string MuteKey = "stream.Radio.sink";
    private static readonly TimeSpan MessageTime = TimeSpan.FromSeconds(8);

    private readonly CommandLine cl;
    private TestAudioMute? testMute;
    private readonly Window window;
    private readonly TaskCompletionSource<StartupResult> startup = new(TaskCreationOptions.RunContinuationsAsynchronously);
    private readonly string? pathError;
    private readonly bool argsOk;
    private readonly DeferredFilePicker picker = new();
    private readonly List<SettingId> settingsSent = [];
    private readonly List<PaletteAction> actions;
    private Task<StartupResult>? startTask;
    private Task<EngineResult>? shutdownTask;
    private bool ready;
    private bool paletteNoticeShown;
    private double lastSpectrumHeight = DisplayPrefs.Default.SpectrumHeight;

    private ShellComposition(CommandLine cl, Window window, DispatcherQueue dq)
    {
        this.cl = cl;
        this.window = window;
        Ui = new WinUiDispatcher(dq);
        Time = TimeProvider.System;
        Adapter = AdapterIndex(cl.Adapter);

        // 0. The display culture: the Windows region, or --culture (a test switch). Numbers shown to the user use it; data never does (5a P7).
        if (cl.Culture is { } cultureTag)
        {
            var culture = System.Globalization.CultureInfo.GetCultureInfo(cultureTag);
            System.Globalization.CultureInfo.CurrentCulture = culture;
            System.Globalization.CultureInfo.DefaultThreadCurrentCulture = culture;
            Shell.Text.UiFormat.Culture = culture;
        }

        // 1. Paths, log, settings, bookmarks, band plans.
        AppPaths? paths = null;
        try
        {
            paths = AppPaths.FromCommandLine(cl.ConfigRoot);
        }
        catch (Exception e) when (e is ArgumentException or NotSupportedException or PathTooLongException or System.Security.SecurityException)
        {
            pathError = $"The folder given with --config-root can't be used: {e.Message}";
        }

        argsOk = cl.Errors.Count == 0 && pathError is null;
        Paths = paths ?? AppPaths.Default();
        Log = new FileLog(Paths.LogsDir, Time);
        Log.Info(StartupLine());
        Log.Info($"command line: {Environment.CommandLine}");
        // The pack follows --ui-language (a test switch) or the Windows display language, English where there is no pack (5a P5, P9).
        // Set before any view-model is built: they say their sentences in the app's language from the start (the pseudo audit found they did not).
        Shell.Help.HelpPack.Log = s => Log.Info(s);
        Localization.S.Log = s => Log.Warn(s);
        HelpPack = cl.UiLanguage is { } uiTag
            ? Shell.Help.HelpPack.ForTag(uiTag)
            : Shell.Help.HelpPack.ForCulture(System.Globalization.CultureInfo.CurrentUICulture);
        Shell.Help.HelpPack.SetCurrent(HelpPack);
        Marker = argsOk ? SessionMarker.Begin(Paths.LogsDir) : null; // after the single-instance check (ruling I7)
        Store = new AppSettingsStore(Paths, Ui, Time, s => Log.Warn("settings: " + s));
        if (argsOk)
        {
            // A broken command line changes nothing on disk: the store stays unloaded (it never saves).
            Store.Load();
        }

        Bookmarks = new BookmarkStore(Paths, s => Log.Warn("bookmarks: " + s));
        Bands = new BandPlanCatalog(ShippedBandPlansDir, Paths.BandPlansDir, s => Log.Info(s), Ui);

        // 2. The engine and the deferred waterfall (persisted palettes are read in StartAsync, off the UI thread).
        Engine = new EngineHost(Ui, Time) { Log = s => Log.Warn("engine host: " + s) };
        Waterfall = new DeferredWaterfall();
        Waterfall.PaletteRefused += OnPaletteRefused;

        // 3. Catalog, sync, backends, panel, main window view-model.
        Catalog = new SettingsCatalog { Log = s => Log.Warn("catalog: " + s) };
        Sync = new SettingsSync(Engine, Catalog) { Log = s => Log.Warn("sync: " + s) };
        ISettingBackend engineBackend = Observed(new EngineSettingBackend(Engine));
        MainViewModel? main = null; // the display backend applies through the main view-model, built below
        DisplayBackend = new AppDisplayBackend(Store, Catalog, () => main?.ApplyDisplay());

        // Every app.* owner goes to its own backend; the router sits inside Observed(...), so the self-test still sees
        // every app-owned send (R27). app.help joins once the tip scheduler exists, below.
        AppBackends = new AppBackendRouter();
        AppBackends.Register(AppDisplaySchema.Owner, DisplayBackend);
        Panel = new SettingsPanelViewModel(Catalog, Sync, Store, Engine, engineBackend, Observed(AppBackends), picker, Ui, Time);
        Main = new MainViewModel(Engine, Catalog, Sync, Panel, Store, Bookmarks, Waterfall, () => Bands.Names, Ui, Time)
        {
            Log = s => Log.Info(s),
            BandPlanJson = Bands.RawJson,
            BandPlanLookup = Bands.Get,
            ModeBackend = Observed(new EngineSettingBackend(Engine)),
        };
        main = Main;
        Bands.Changed += OnBandPlansChanged;

        Power = new PowerWatcher(Ui, s => Log.Warn(s));
        Power.Changed += () => Main.OnBattery = Power.OnBattery;
        Main.OnBattery = Power.OnBattery;

        Applier = new ImportApplier(Engine, Store, Bookmarks, Bands, Waterfall, Paths) { AfterApply = Main.RefreshAfterImportAsync };
        Import = new ImportViewModel(new SdrppImporter(), Applier, picker,
            () => ImportTargets.FromCatalog(Catalog, [.. Main.Sources], Bands.ShippedNames, Waterfall.PaletteNames));
        actions = BuildActions(); // the presets' actions join once the presets are read (StartAsync); the provider reads the list live
        PaletteProvider = new PaletteProvider(Main, Catalog, Panel, Bands, actions) { Log = s => Log.Warn(s), DynamicActions = Main.Decoders.PaletteActions };
        Palette = new PaletteViewModel(PaletteProvider);

        // 4. Help: the bundled pack, and the flyout the rows' ⓘ and F1 open (the window sets its mode-picker focus).
        // The pack follows --ui-language (a test switch) or the Windows display language, English where there is no pack (5a P5, P9).
#if DEBUG
        TextTemplate.Strict = cl.SelfTestSeconds > 0; // a missing or unused token fails a self-test run instead of showing "{n}"
#endif
        ShellServices.HelpPack = HelpPack;
        HelpPresenter = new HelpPresenter(HelpPack, Panel, Catalog) { Log = s => Log.Warn(s) };
        ShellServices.HelpPresenter = HelpPresenter;

        // 5. Onboarding (plan P1, P4, P5): the tips wait for the window (OnboardingHost) and are off under
        // --skip-onboarding; coaching runs whenever a source runs, and its "Choose a preset" opens the picker.
        Tips = new TipScheduler(Main, Catalog, Store, HelpPack, Ui, Time) { Enabled = !cl.SkipOnboarding };
        HelpBackend = new AppHelpBackend(Store, Catalog, Tips, Main.Status, HelpPack);
        AppBackends.Register(AppHelpSchema.Owner, HelpBackend);
        AppBackends.Register(AppDecodersSchema.Owner, Main.Decoders.Settings);
        Main.Decoders.Log = s => Log.Info(s);
        AppBackends.Register(AppSignalsSchema.Owner, Main.Signals.Settings);
        AppBackends.Register(AppSatellitesSchema.Owner, Main.SatelliteSettings);
        Main.SatelliteSettings.Log = s => Log.Info(s);
        SatelliteHttp = UpdatePolicy.CreateHandler(); // creating the handler connects to nothing; only the confirmed button press sends
        SatelliteCatalogData = SatelliteCatalog.LoadFile(Path.Combine(ShippedSatellitesDir, "satellites.json"), s => Log.Info("satellites: " + s));
        string satelliteCache = Path.Combine(Paths.Root, "satellites", TleSnapshot.CacheFileName);
        Satellites = new SatellitesViewModel(new EngineSatellitePredictor(Engine), Main.SatelliteSettings, Store,
            new TleUpdater(SatelliteHttp, satelliteCache, () => SatelliteCatalogData.ActiveNorads, Time, s => Log.Info("satellites: " + s)),
            SatelliteCatalogData, CityCatalog.LoadFile(Path.Combine(ShippedSatellitesDir, "cities.json"), s => Log.Info("satellites: " + s)),
            new SatellitePaths(ShippedSatellitesDir, satelliteCache), Ui, Time, s => Log.Info("satellites: " + s));
        satelliteRadio = new MainSatelliteRadio(Main, Engine, () => PresetPicker, () => Presets);
        Satellites.AttachRadio(satelliteRadio);
        Main.Signals.Log = s => Log.Info(s);
        Coach = new Coach(Main, Catalog, Store, HelpPack, Ui, Time)
        {
            ChoosePreset = OpenPresetPickerOrNotReady,
        };
        Coach.Fired += rule => Log.Info("coach: " + rule);

        // 6. The RTL-SDR driver page (plan P8, P9): one view-model for the wizard, the driver dialog and the start-failure
        // offer. Nothing elevates unless the user clicks Install driver; the self-test never launches the real helper.
        Installer = cl.SelfTestSeconds > 0
            ? new ElevatedDriverInstaller(Path.Combine(AppContext.BaseDirectory, ElevatedDriverInstaller.HelperFileName), SelfTestLaunch, ElevatedDriverInstaller.DefaultTimeout)
            : ElevatedDriverInstaller.ForApp();
        DriverSetup = new DriverSetupViewModel(new UsbProbe(), Installer, HelpPack, Ui, Time)
        {
            Log = s => Log.Info(s),
            RefreshEngineDevices = async () =>
            {
                EngineResult r = await Engine.InvokeActionAsync("source." + FirstRunWizardViewModel.RtlSdrSource, "refresh").ConfigureAwait(true);
                if (!r.Ok)
                {
                    Log.Warn($"driver: the engine could not list the RTL-SDRs again: {r.Status} {r.Message}");
                }
            },
        };
        Main.RtlNeedsDriverAsync = DriverSetup.NeedsDriverAsync;
        Main.ShowDriverSetup = () => ShowDriverSetup is { } show ? show() : NotReady("driver dialog");

        // The tips wait while the wizard is pending (it shows once startup has finished, plan P1).
        if (FirstRunWizardViewModel.ShouldShowAtStartup(Store.Current, cl.SkipOnboarding))
        {
            Tips.Enabled = false;
        }
    }

    /// <summary>The self-test's stand-in for the elevated launch: it never starts a process and answers "declined".</summary>
    private static (int Win32Error, int? ExitCode, SafeHandle? Process) SelfTestLaunch(string exe, string args, nint ownerHwnd, TimeSpan timeout) =>
        (1223, null, null);

    /// <summary>
    /// A new first-run wizard (plan P7), or null before the presets exist (startup hasn't succeeded). The window shows it
    /// and disposes it when it closes.
    /// </summary>
    public FirstRunWizardViewModel? CreateWizard() =>
        PresetPicker is not { } picker || !ready
            ? null
            : new FirstRunWizardViewModel(Main, DriverSetup, Presets, picker, Tips, Store, HelpPack, Ui, Time) { Log = s => Log.Info(s) };

    public IUiDispatcher Ui { get; }

    public TimeProvider Time { get; }

    public AppPaths Paths { get; }

    public FileLog Log { get; }

    /// <summary>This run is the self-test.</summary>
    public bool IsSelfTest => cl.SelfTestSeconds > 0;

    /// <summary>The settings live in a <c>--config-root</c> folder, not <c>%APPDATA%ZeeSDR</c>.</summary>
    public bool HasCustomConfigRoot => !string.IsNullOrWhiteSpace(cl.ConfigRoot);

    /// <summary>The unclean-exit marker (5a P13); null when the command line was broken.</summary>
    public SessionMarker? Marker { get; }

    /// <summary>The app's version and commit, from its <c>InformationalVersion</c>.</summary>
    public static AppVersion Version { get; } = AppVersion.Parse(
        System.Reflection.CustomAttributeExtensions.GetCustomAttribute<System.Reflection.AssemblyInformationalVersionAttribute>(typeof(ShellComposition).Assembly)?.InformationalVersion);

    /// <summary>"ZeeSDR 0.5.0+1a2b3c4d5e6f starting on Windows 26300 X64" (invariant, for the log).</summary>
    public static string StartupLine() => string.Create(CultureInfo.InvariantCulture,
        $"ZeeSDR {Version} starting on Windows {Environment.OSVersion.Version.Build} {RuntimeInformation.ProcessArchitecture}");

    public AppSettingsStore Store { get; }

    public BookmarkStore Bookmarks { get; }

    public BandPlanCatalog Bands { get; }

    public EngineHost Engine { get; }

    public DeferredWaterfall Waterfall { get; }

    public SettingsCatalog Catalog { get; }

    public SettingsSync Sync { get; }

    public AppDisplayBackend DisplayBackend { get; }

    /// <summary>The settings panel's backend for every <c>app.*</c> owner (<c>app.display</c>, <c>app.help</c>).</summary>
    public AppBackendRouter AppBackends { get; }

    /// <summary>The <c>app.help</c> settings (coaching on/off, "Show the tips again").</summary>
    public AppHelpBackend HelpBackend { get; }

    /// <summary>Decides when the six first-use TeachingTips show (plan P4).</summary>
    public TipScheduler Tips { get; }

    /// <summary>Live coaching in the status bar and notifications (plan P5).</summary>
    public Coach Coach { get; }

    /// <summary>Launches the elevated driver helper, only from Install driver (under the self-test a stand-in that never launches).</summary>
    public ElevatedDriverInstaller Installer { get; }

    /// <summary>The driver page: the wizard's radio check, the driver dialog and the start-failure offer share it.</summary>
    public DriverSetupViewModel DriverSetup { get; }

    /// <summary>Opens the driver dialog (set by the window).</summary>
    public Func<Task>? ShowDriverSetup { get; set; }

    /// <summary>Opens the first-run wizard again (set by the window; the palette's "Run the setup again").</summary>
    public Func<Task>? ShowWizard { get; set; }

    public SettingsPanelViewModel Panel { get; }

    public MainViewModel Main { get; }

    public PowerWatcher Power { get; }

    public ImportApplier Applier { get; }

    public ImportViewModel Import { get; }

    public PaletteProvider PaletteProvider { get; }

    public PaletteViewModel Palette { get; }

    /// <summary>The help pack: toolbar help, tips, coaching and other shell copy (P2).</summary>
    public HelpPack HelpPack { get; }

    /// <summary>The help flyout (ⓘ, F1); also <see cref="ShellServices.HelpPresenter"/>.</summary>
    public HelpPresenter HelpPresenter { get; }

    /// <summary>The "What are you listening to?" presets: empty until <see cref="StartAsync"/> has read them.</summary>
    public PresetCatalog Presets { get; private set; } = PresetCatalog.Empty;

    /// <summary>Applies presets (given the unwrapped display backend, R27); null until <see cref="StartAsync"/> succeeded.</summary>
    public PresetApplier? PresetApplier { get; private set; }

    /// <summary>The toolbar's preset picker; null until <see cref="StartAsync"/> succeeded.</summary>
    public PresetPickerViewModel? PresetPicker { get; private set; }

    /// <summary>Opens the preset picker (set by the window; the palette's "What are you listening to?").</summary>
    public Func<Task>? OpenPresetPicker { get; set; }

    /// <summary>
    /// A user's pick of a preset (set by the window): the palette's "Preset: …" actions go the same way as the toolbar
    /// list, so its guards (no overlapping applies) and its resync apply to them too.
    /// </summary>
    public Func<PresetItem, Task>? ChoosePreset { get; set; }

    /// <summary>"What are you listening to?" (the palette, coaching): the picker, once the presets exist and the window has hooked it up.</summary>
    private Task OpenPresetPickerOrNotReady() =>
        PresetPicker is null || OpenPresetPicker is not { } open ? NotReady("preset picker") : open();

    /// <summary>The shipped presets' folder: <c>&lt;exe&gt;\presets</c>.</summary>
    public static string ShippedPresetsDir => Path.Combine(AppContext.BaseDirectory, "presets");

    /// <summary>The satellite catalog, the bundled orbit snapshot and the city list (Phase 4c).</summary>
    public static string ShippedSatellitesDir => Path.Combine(AppContext.BaseDirectory, "satellites");

    /// <summary>The Satellites section (Phase 4c).</summary>
    public SatellitesViewModel Satellites { get; }

    private MainSatelliteRadio? satelliteRadio;

    private SatelliteCatalog SatelliteCatalogData { get; }

    private HttpMessageHandler SatelliteHttp { get; }

    /// <summary>
    /// Under <c>--self-test</c>, every setting a control has sent a value for since startup, in order (at most
    /// <see cref="MaxSentRecorded"/>); empty otherwise. UI thread only.
    /// </summary>
    public IReadOnlyList<SettingId> SettingsSent => settingsSent;

    /// <summary>The renderer adapter from <c>--adapter</c>: <see cref="ZsrConst.AdapterWarp"/>, <see cref="ZsrConst.AdapterDefault"/> or an index.</summary>
    public int Adapter { get; }

    /// <summary>The waterfall renderer, set by <c>WaterfallView</c> once it exists (Task 13). Disposed by <see cref="ShutdownAsync"/>.</summary>
    public RendererHost? Renderer { get; set; }

    /// <summary>The startup task (<see cref="StartAsync"/>'s), which the waterfall view awaits before creating the renderer.</summary>
    public Task<StartupResult> Startup => startup.Task;

    /// <summary>Picks files and folders for the settings and the import: the window sets the system pickers (<see cref="FilePickerService"/>); until then every pick is cancelled.</summary>
    public IFilePicker? FilePicker
    {
        get => picker.Target;
        set => picker.Target = value;
    }

    /// <summary>Opens the SDR++ import dialog (set by the window).</summary>
    public Func<Task>? ShowImport { get; set; }

    /// <summary>Opens the About dialog (set by the window).</summary>
    public Func<Task>? ShowAbout { get; set; }

    /// <summary>
    /// Cancels the Find FM stations sweep in progress and waits until it has stopped the scan and put the radio and the
    /// scanner back (set by the window while a sweep runs; null otherwise). The window runs it before
    /// <see cref="ShutdownAsync"/>, while the engine can still take the restores.
    /// </summary>
    public Func<Task>? StopActiveSweep { get; set; }

    /// <summary>Reads the window's placement to save at shutdown (set by the window).</summary>
    public Func<WindowPlacementData>? CapturePlacement { get; set; }

    /// <summary>The main window.</summary>
    public Window Window => window;

    /// <summary>True once <see cref="ShutdownAsync"/> has been called.</summary>
    public bool IsShuttingDown => shutdownTask is not null;

    /// <summary>True once <see cref="StartAsync"/> succeeded, until shutdown begins.</summary>
    public bool IsReady => ready;

    /// <summary>The shipped band plans' folder: <c>&lt;exe&gt;\bandplans</c>.</summary>
    public static string ShippedBandPlansDir => Path.Combine(AppContext.BaseDirectory, "bandplans");

    /// <summary>The engine's modules folder: <c>&lt;exe&gt;\modules</c>.</summary>
    public static string ModulesDir => Path.Combine(AppContext.BaseDirectory, "modules");

    public static ShellComposition Create(CommandLine cl, Window window, DispatcherQueue dq)
    {
        ArgumentNullException.ThrowIfNull(cl);
        ArgumentNullException.ThrowIfNull(window);
        ArgumentNullException.ThrowIfNull(dq);
        return new ShellComposition(cl, window, dq);
    }

    /// <summary>Under <c>--self-test</c>, <paramref name="backend"/> with its sends recorded in <see cref="SettingsSent"/>.</summary>
    private ISettingBackend Observed(ISettingBackend backend) =>
        cl.SelfTestSeconds > 0
            ? new ObservedSettingBackend(backend, id =>
            {
                if (settingsSent.Count < MaxSentRecorded)
                {
                    settingsSent.Add(id);
                }
            })
            : backend;

    /// <summary>Maps <c>--adapter</c> to the renderer's adapter number.</summary>
    public static int AdapterIndex(string adapter) =>
        adapter switch
        {
            "warp" => ZsrConst.AdapterWarp,
            "default" => ZsrConst.AdapterDefault,
            _ => int.TryParse(adapter, NumberStyles.None, CultureInfo.InvariantCulture, out int i) ? i : ZsrConst.AdapterDefault,
        };

    /// <summary>
    /// Checks the command line and the ABI versions, reads the band plans and persisted palettes off the UI thread, then
    /// starts the engine (<see cref="MainViewModel.InitializeAsync"/>) and applies <c>--mute</c>. Never throws: a failure
    /// is a <see cref="StartupResult"/> for the startup error page. Later calls return the same task.
    /// </summary>
    public Task<StartupResult> StartAsync() => startTask ??= StartCoreAsync();

    /// <summary>
    /// Shuts down in order without blocking the UI thread: hides the window (the settings flush may take seconds on a
    /// stalled disk), stops the renderer and detaches the waterfall, saves and stops the engine (20 s), disposes the
    /// renderer only when the engine stopped cleanly, and logs "shutdown complete". If the engine did not stop in time
    /// the process is terminated (exit code 4, or 3 under <c>--self-test</c>). Later calls return the same task.
    /// </summary>
    public Task<EngineResult> ShutdownAsync() => shutdownTask ??= ShutdownCoreAsync();

    /// <summary>Call once the renderer is attached (Task 13): the display settings list its palettes, and it gets the display.</summary>
    public void OnRendererAttached()
    {
        if (ready)
        {
            Main.RefreshDisplayOwner();
            Main.ApplyDisplay();
        }
    }

    private async Task<StartupResult> StartCoreAsync()
    {
        StartupResult result;
        try
        {
            result = await StartStepsAsync().ConfigureAwait(true);
        }
#pragma warning disable CA1031 // Any startup failure is shown on the error page, never a crash.
        catch (Exception e)
#pragma warning restore CA1031
        {
            result = new StartupResult(false, "ZeeSDR couldn't start", e.Message);
        }

        if (result.Ok)
        {
            Log.Info("startup complete");
        }
        else
        {
            Log.Error($"startup failed: {result.Title}: {result.Message}");
        }

        startup.TrySetResult(result);
        return result;
    }

    private async Task<StartupResult> StartStepsAsync()
    {
        if (!argsOk)
        {
            var lines = new List<string>(cl.Errors);
            if (pathError is not null)
            {
                lines.Add(pathError);
            }

            return new StartupResult(false, "ZeeSDR didn't understand how it was started", string.Join(Environment.NewLine, lines));
        }

        if (cl.TestStartupDelayMs > 0)
        {
            await Task.Delay(cl.TestStartupDelayMs).ConfigureAwait(true); // test only: a hung startup
        }

        if (CheckAbi() is { } abiFailure)
        {
            return abiFailure;
        }

        // Disk work off the UI thread: the persisted palettes (the first 32 by name, up to 4 MiB each) and the band-plan
        // catalog (up to 32 MiB and 4096 file stats).
        string palettesDir = Paths.PalettesDir;
        Action<string> info = s => Log.Info(s);
        IReadOnlyList<string> palettes = await Task.Run(() => PersistedPalettes.Read(palettesDir, info)).ConfigureAwait(true);
        foreach (string json in palettes)
        {
            Waterfall.AddPersistedPalette(json);
        }

        await Bands.ReloadAsync().ConfigureAwait(true);

        if (cl.Mute)
        {
            // Before zse_init: the Audio sink never opens, not even before the shell could change it.
            Environment.SetEnvironmentVariable("ZEESDR_TEST_NO_AUDIO", "1"); // the engine's audio sink never opens a device
            string engineDir = Paths.EngineConfigDir;
            testMute = await Task.Run(() => TestAudioMute.Prepare(engineDir, s => Log.Warn(s))).ConfigureAwait(true);
            Engine.EventsReceived += KeepTestAudioMuted;
        }

        StartupResult r = await Main.InitializeAsync(new StartupOptions(Paths.EngineConfigDir, ModulesDir, cl.Source, cl.IqFile)).ConfigureAwait(true);
        if (!r.Ok)
        {
            return r;
        }

        await LoadPresetsAsync().ConfigureAwait(true);

        if (cl.Mute)
        {
            EngineResult mute = await Engine.SetValueAsync(MuteOwner, MuteKey, "\"None\"").ConfigureAwait(true);
            if (!mute.Ok)
            {
                Log.Warn($"--mute: {mute.Status} {mute.Message}");
            }
        }

        // A close during startup has begun shutting down: stay not-ready, so nothing reaches the disposed view-models.
        ready = shutdownTask is null;
        if (ready)
        {
            ReportUncleanExit();
            if (cl.TestCrash is { } crash)
            {
                TestCrash.Run(crash, Log);
            }
        }

        return r;
    }

    /// <summary>The id of the unclean-exit notification (5a P13).</summary>
    public const string UncleanExitId = "log-unclean-exit";

    /// <summary>
    /// The session before this one ended without a clean shutdown (its marker was left, ruling I7): a WARN line, and once a
    /// notice with "Open log folder". The marker is already this session's, so the notice never comes back by itself.
    /// </summary>
    private void ReportUncleanExit()
    {
        if (Marker is not { PreviousEndedUnexpectedly: true } m)
        {
            return;
        }

        Log.Warn(string.Create(CultureInfo.InvariantCulture, $"the previous session (started {m.PreviousStart:yyyy-MM-dd HH:mm:ss}) ended unexpectedly"));
        Main.Notifications.Show(new ShellNotification(UncleanExitId, NotificationSeverity.Warning, HelpPack.Text(HelpKeys.LogUncleanExitTitle),
            HelpPack.Text(HelpKeys.LogUncleanExit), [new NotificationAction(HelpPack.Text(HelpKeys.LogOpenFolder), () =>
            {
                OpenLogFolder();
                return Task.CompletedTask;
            })]));
    }

    /// <summary>Opens the log folder (Windows opens the folder itself: no command line is built from the path).</summary>
    public void OpenLogFolder()
    {
        try
        {
            string dir = Paths.LogsDir;
            if (Shell.Recording.LaunchRules.FolderProblem(dir, Directory.Exists, File.GetAttributes) is { } why)
            {
                Log.Warn($"not opening the log folder: {why}");
                return;
            }

            Process.Start(Shell.Recording.LaunchRules.FolderStartInfo(dir))?.Dispose();
        }
#pragma warning disable CA1031 // A failed launch is logged, never a crash.
        catch (Exception e)
#pragma warning restore CA1031
        {
            Log.Warn("opening the log folder failed: " + e.Message);
        }
    }

    /// <summary>
    /// <c>--mute</c> (tests only): a stream that becomes audible again (its sink set away from "None", or unmuted) is
    /// silenced at once. The config was muted before zse_init (<see cref="TestAudioMute.Prepare"/>).
    /// </summary>
    private void KeepTestAudioMuted(IReadOnlyList<EngineEvent> batch)
    {
        foreach (EngineEvent e in batch)
        {
            if (TestAudioMute.Correction(e) is not { } fix)
            {
                continue;
            }

            _ = Engine.SetValueAsync(MuteOwner, fix.Key, fix.Json).ContinueWith(
                t =>
                {
                    if (t.IsFaulted || !t.Result.Ok)
                    {
                        Log.Warn($"--mute: re-silencing {fix.Key} failed: {(t.IsFaulted ? t.Exception?.GetBaseException().Message : t.Result.Message)}");
                    }
                },
                CancellationToken.None, TaskContinuationOptions.ExecuteSynchronously, TaskScheduler.Default);
        }
    }

    /// <summary>
    /// Owner bug (0.2.0-beta.5): a scan started after a preset scanned an old range. A range the user never set by hand
    /// follows the preset in use (its range that holds the tuned frequency, else its first, in the user's region).
    /// </summary>
    private void WireScannerRange()
    {
        Shell.Scanning.ScannerStartGuard g = Panel.Scanner;
        g.CurrentBand = () =>
        {
            if (PresetPicker is not { Current: { IsCustom: false } item } || Presets.Get(item.Id) is not { } p || PresetApplier is not { } applier)
            {
                return null;
            }

            IReadOnlyList<HzRange> ranges = p.Ranges.For(applier.Region);
            if (ranges.Count == 0)
            {
                return null;
            }

            HzRange r = ranges.FirstOrDefault(x => x.Contains(Main.TunedHz), ranges[0]);
            return (r.Low, r.High, p.Label);
        };
        g.RangeSetByHand = () => Store.Current.ScannerRangeByHand;
        g.RangeChangedByHand = () =>
        {
            if (!Store.Current.ScannerRangeByHand)
            {
                Store.Update(a => a.ScannerRangeByHand = true);
            }
        };
        g.Said = s => Main.Status.PostMessage(s, StatusPriority.Info, TimeSpan.FromSeconds(8));
    }

    /// <summary>The engine and renderer DLLs must be present and of the ABI this app was built for.</summary>
    private StartupResult? CheckAbi()
    {
        uint zse;
        uint zsr;
        try
        {
            if (cl.SimulateEngineFailure)
            {
                throw new DllNotFoundException("Simulated: zeesdr_core.dll could not be loaded (--simulate-engine-failure)");
            }

            zse = NativeVersions.EngineAbi();
            zsr = NativeVersions.RendererAbi();
        }
        catch (DllNotFoundException e)
        {
            return new StartupResult(false, "ZeeSDR couldn't find its radio engine", e.Message.TrimEnd('.', ' ') + ". Reinstall ZeeSDR.");
        }
        catch (Exception e) when (e is EntryPointNotFoundException or BadImageFormatException)
        {
            return new StartupResult(false, "ZeeSDR's files don't match", e.Message.TrimEnd('.', ' ') + ". Reinstall ZeeSDR.");
        }

        Log.Info($"engine ABI {zse}, renderer ABI {zsr}");
        if (zse != EngineAbi || zsr != RendererAbi)
        {
            return new StartupResult(false, "ZeeSDR's files don't match",
                $"Engine ABI {zse} (expected {EngineAbi}) / renderer ABI {zsr} (expected {RendererAbi}). Reinstall ZeeSDR.");
        }

        return null;
    }

    private async Task<EngineResult> ShutdownCoreAsync()
    {
        Log.Info("shutting down");
        Program.MarkClosing(); // a relaunch from now on waits for this process to exit and starts on its own
        ready = false;
        Bands.Changed -= OnBandPlansChanged;

        // The placement is read while the window is still shown; the store saves it in the flush below.
        if (argsOk && CapturePlacement is { } capture)
        {
            try
            {
                WindowPlacementData where = capture();
                Store.Update(a => a.Window = where);
            }
#pragma warning disable CA1031 // Shutting down regardless.
            catch (Exception e)
#pragma warning restore CA1031
            {
                Log.Warn("shutdown: could not read the window placement: " + e.Message);
            }
        }

        // The settings flush below runs on this thread and may take up to 10 s on a stalled disk: hide the window
        // first, so it never looks hung.
        try
        {
            window.AppWindow.Hide();
        }
#pragma warning disable CA1031 // Shutting down regardless.
        catch (Exception e)
#pragma warning restore CA1031
        {
            Log.Warn("shutdown: could not hide the window: " + e.Message);
        }

        // A close while starting: let the startup finish first (bounded), so the engine's init and its shutdown, and the
        // view-models' loading and their disposal, never overlap.
        if (startTask is { IsCompleted: false } starting)
        {
            Task first = await Task.WhenAny(starting, Task.Delay(StartupWaitAtShutdown)).ConfigureAwait(true);
            if (first != starting)
            {
                Log.Warn($"shutdown: startup still running after {StartupWaitAtShutdown.TotalSeconds:0} s; shutting down anyway");
            }
        }

        // A close during an SDR++ import (the dialog can't be closed, but the window can): let the import finish first
        // (bounded), so what it changes reaches the settings and bookmark flushes below instead of a disposed store.
        if (Import.ApplyCommand.ExecutionTask is { IsCompleted: false } importing)
        {
            Task first = await Task.WhenAny(importing, Task.Delay(ImportWaitAtShutdown)).ConfigureAwait(true);
            if (first != importing)
            {
                Log.Warn($"shutdown: the import is still running after {ImportWaitAtShutdown.TotalSeconds:0} s; shutting down anyway");
            }
        }

        // 1. No more renderer requests or frames; the view-models stop forwarding to the renderer.
        try
        {
            Renderer?.StopRequests();
            Renderer?.SetVisible(false);
        }
#pragma warning disable CA1031 // Shutting down regardless.
        catch (Exception e)
#pragma warning restore CA1031
        {
            Log.Warn("shutdown: pausing the renderer failed: " + e.Message);
        }

        Waterfall.Detach();

        if (cl.TestShutdownDelayMs > 0)
        {
            await Task.Delay(cl.TestShutdownDelayMs).ConfigureAwait(true); // test only: a slow shutdown
        }

        // 2. Save, then stop the engine on its own threads.
        EngineResult r = await Main.ShutdownAsync(EngineStopTimeout).ConfigureAwait(true);
        if (testMute is { } mute && r.Ok)
        {
            Engine.EventsReceived -= KeepTestAudioMuted;
            await Task.Run(mute.Restore).ConfigureAwait(true); // the mute is never persisted
        }
        if (r.Status == EngineStatus.Timeout)
        {
            // A zse_* call is stuck and holds the engine's lock: freeing anything (the renderer, whose taps the
            // dispatcher thread may still call) or a normal exit could hang. Terminate (plan P5).
            Log.Error($"engine did not stop within {EngineStopTimeout.TotalSeconds:0} s");
            ProcessExit.Terminate(cl.SelfTestSeconds > 0 ? 3u : 4u);
        }

        // 3. The renderer goes only after the engine stopped cleanly (it removes its taps, then zsr_destroy).
        if (r.Ok)
        {
            try
            {
                Renderer?.Dispose();
                Renderer = null;
            }
#pragma warning disable CA1031 // Shutting down regardless.
            catch (Exception e)
#pragma warning restore CA1031
            {
                Log.Warn("shutdown: disposing the renderer failed: " + e.Message);
            }
        }
        else
        {
            Log.Warn($"engine shutdown: {r.Status} {r.Message}; the renderer is left in place");
        }

        Power.Dispose();
        Coach.Dispose();
        Tips.Dispose();
        DriverSetup.Dispose();
        Installer.Dispose();
        PresetPicker?.Dispose();
        Satellites.Dispose();
        satelliteRadio?.Detach();
        SatelliteHttp.Dispose();
        Main.Dispose();
        Panel.Dispose();
        Sync.Dispose();
        Store.Dispose();

        Marker?.EndCleanly(); // a clean end: the next start shows no unclean-exit notice

        // 4.
        Log.Info("shutdown complete");
        return r;
    }

    /// <summary>
    /// The renderer refused a palette it had not seen before (one imported or saved while the waterfall was detached):
    /// it has been dropped from the list; its file is renamed to <c>.bad</c>, off the UI thread, so it is not loaded again.
    /// </summary>
    private void OnPaletteRefused(string json)
    {
        string name = PaletteName(json);
        Log.Warn($"the display refused the saved colour scheme \"{name}\"; it is not listed");
        if (!paletteNoticeShown)
        {
            // Once per run: several refused palettes are one problem for the user.
            paletteNoticeShown = true;
            Main.Notifications.Show(new ShellNotification(PaletteSetAsideId, NotificationSeverity.Informational,
                "A saved colour scheme was set aside",
                $"ZeeSDR couldn't use the colour scheme \"{name}\", so it was set aside and isn't in the list. The other colour schemes are fine.",
                []));
        }

        string dir = Paths.PalettesDir;
        Action<string> warn = s => Log.Warn(s);
        _ = Task.Run(() =>
        {
            try
            {
                PersistedPalettes.MarkBad(dir, json, warn);
            }
#pragma warning disable CA1031 // Best effort: the palette is already dropped from the list.
            catch (Exception e)
#pragma warning restore CA1031
            {
                warn("palettes: marking a refused palette failed: " + e.Message);
            }
        });
    }

    /// <summary>A palette's <c>"name"</c> for messages ("unnamed" when it has none).</summary>
    private static string PaletteName(string json)
    {
        try
        {
            using var doc = System.Text.Json.JsonDocument.Parse(json, new System.Text.Json.JsonDocumentOptions { MaxDepth = 64 });
            return doc.RootElement.ValueKind == System.Text.Json.JsonValueKind.Object
                && doc.RootElement.TryGetProperty("name", out System.Text.Json.JsonElement n)
                && n.ValueKind == System.Text.Json.JsonValueKind.String && n.GetString() is { Length: > 0 } s
                ? s
                : "unnamed";
        }
        catch (System.Text.Json.JsonException)
        {
            return "unnamed";
        }
    }

    private void OnBandPlansChanged()
    {
        if (ready)
        {
            Main.RefreshDisplayOwner();
            Main.ApplyDisplay();
        }
    }

    /// <summary>
    /// Reads the presets off the UI thread and builds the applier and the picker. A preset is applied only by a user's
    /// pick (the picker, the palette) or the wizard's Finish: building them sends nothing.
    /// </summary>
    private async Task LoadPresetsAsync()
    {
        Action<string> info = s => Log.Info(s);
        Presets = await PresetCatalog.LoadAsync(ShippedPresetsDir, Paths.PresetsDir, info).ConfigureAwait(true);
        PresetApplier = new PresetApplier(Engine, Main, Catalog, DisplayBackend, Bands, RegionInfo.CurrentRegion.TwoLetterISORegionName, Time)
        {
            Log = info,
        };
        PresetPicker = new PresetPickerViewModel(Presets, PresetApplier, Main, Catalog, Store, HelpPack);
        WireScannerRange();
        Log.Info($"presets: {Presets.All.Count} loaded, region {PresetApplier.Region}");
        foreach (PresetItem item in PresetPicker.Items.Where(i => !i.IsCustom))
        {
            PresetItem chosen = item;
            actions.Add(new PaletteAction("Preset: " + item.Label, "preset listen listening station " + item.Label,
                () => PresetPicker is null || ChoosePreset is not { } pick ? NotReady("preset picker") : pick(chosen)));
        }
    }

    private List<PaletteAction> BuildActions() =>
    [
        new("Start / Stop", "start stop play run", () => Main.StartStopCommand.ExecuteAsync(null)),
        new("What are you listening to?", "preset listen listening station what kind", OpenPresetPickerOrNotReady),
        new("Show only the essential settings (Simple)", "simple basic tier view less", () => Main.SetTierAsync(Tier.Simple)),
        new("Show all settings (Advanced)", "advanced expert tier view more", () => Main.SetTierAsync(Tier.Advanced)),
        new("Import settings from SDR++…", "import sdr++ sdrpp migrate settings bookmarks", () => ShowImport is { } show ? show() : NotReady("import")),
        new("Save a snapshot of the waterfall", "snapshot screenshot picture png save", SnapshotAsync),
        new("Hide the spectrum", "spectrum hide waterfall only", () => SetSpectrumShown(false)),
        new("Show the spectrum", "spectrum show", () => SetSpectrumShown(true)),
        new("Zoom out to the whole band", "zoom out reset view whole band", () =>
        {
            Main.ZoomToBand();
            return Task.CompletedTask;
        }),
        new("Add a bookmark here", "bookmark add save frequency favourite favorite", () =>
        {
            Main.Bookmarks.AddCurrentCommand.Execute(null);
            return Task.CompletedTask;
        }),
        new("Open the settings folder", "settings folder files config explorer", () =>
        {
            OpenFolder(Paths.Root);
            return Task.CompletedTask;
        }),
        new("Run the setup again", "setup wizard first run welcome start again onboarding radio", () => ShowWizard is { } show ? show() : NotReady("setup")),
        new("Install the RTL-SDR driver", "driver winusb zadig rtl-sdr usb dongle install setup", () => ShowDriverSetup is { } show ? show() : NotReady("driver dialog")),
        new("Show the tips again", "tips help teaching hints coaching reset again onboarding",
            () => HelpBackend.InvokeAsync(new SettingId(AppHelpSchema.Owner, AppHelpSchema.ResetTipsKey))),
        new("About ZeeSDR", "about version credits licence license", () => ShowAbout is { } show ? show() : NotReady("about")),
    ];

    /// <summary>Writes the waterfall to <c>Pictures\ZeeSDR\ZeeSDR-YYYYMMDD-HHMMSS.png</c> (palette action and Ctrl+Shift+S).</summary>
    public async Task SnapshotAsync()
    {
        string dir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyPictures), "ZeeSDR");
        string file = Path.Combine(dir, "ZeeSDR-" + Time.GetLocalNow().ToString("yyyyMMdd-HHmmss", CultureInfo.InvariantCulture) + ".png");
        try
        {
            await Task.Run(() => Directory.CreateDirectory(dir)).ConfigureAwait(true);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            Main.Status.PostMessage("ZeeSDR couldn't save the snapshot: " + e.Message, StatusPriority.Warning, MessageTime);
            return;
        }

        EngineResult r = await Waterfall.SnapshotAsync(file).ConfigureAwait(true);
        Main.Status.PostMessage(r.Ok ? "Saved a snapshot to " + file : "ZeeSDR couldn't save the snapshot: " + r.Message,
            r.Ok ? StatusPriority.Info : StatusPriority.Warning, MessageTime);
    }

    /// <summary>Opens a folder in Explorer, creating it first.</summary>
    public void OpenFolder(string dir)
    {
        try
        {
            Directory.CreateDirectory(dir);
            using Process? p = Process.Start(new ProcessStartInfo("explorer.exe") { ArgumentList = { dir }, UseShellExecute = false });
        }
#pragma warning disable CA1031 // Opening a folder is a convenience: report and go on.
        catch (Exception e)
#pragma warning restore CA1031
        {
            Log.Warn($"could not open {dir}: {e.Message}");
            Main.Status.PostMessage("ZeeSDR couldn't open the folder: " + e.Message, StatusPriority.Warning, MessageTime);
        }
    }

    /// <summary>The window sets <see cref="ShowImport"/> and <see cref="ShowAbout"/> as it is built; this is only a guard.</summary>
    private Task NotReady(string what)
    {
        Log.Warn($"palette: the {what} window isn't hooked up");
        return Task.CompletedTask;
    }

    /// <summary>Hides the spectrum (height 0) or brings it back at its last height, through the display settings.</summary>
    private Task SetSpectrumShown(bool shown)
    {
        double now = Store.Current.Display.SpectrumHeight;
        if (!shown && now > 0)
        {
            lastSpectrumHeight = now;
        }

        double target = shown ? (now > 0 ? now : lastSpectrumHeight) : 0;
        var id = new SettingId(AppDisplaySchema.Owner, "spectrumHeight");
        DisplayBackend.Set(id, target.ToString("R", CultureInfo.InvariantCulture), r =>
        {
            if (!r.Ok)
            {
                Main.Status.PostMessage("ZeeSDR couldn't change the spectrum: " + r.Message, StatusPriority.Warning, MessageTime);
            }
        });
        return Task.CompletedTask;
    }

    /// <summary>Forwards to the real picker once the window has one (Task 14); until then every pick is cancelled.</summary>
    private sealed class DeferredFilePicker : IFilePicker
    {
        public IFilePicker? Target { get; set; }

        public Task<string?> PickFileAsync(IReadOnlyList<string> extensions) =>
            Target?.PickFileAsync(extensions) ?? Task.FromResult<string?>(null);

        public Task<string?> PickFolderAsync() => Target?.PickFolderAsync() ?? Task.FromResult<string?>(null);
    }
}

