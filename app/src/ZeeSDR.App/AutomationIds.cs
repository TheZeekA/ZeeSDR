// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.App;

/// <summary>
/// Stable UI Automation ids: the UI tests find controls by them, and 1d's teaching tips will target them. Pure constants
/// (the test project compiles this file in).
/// </summary>
public static class AutomationIds
{
    public const string MainWindow = "ZeeSDR.Main";

    // Toolbar.
    public const string StartButton = "StartButton";
    public const string SourcePicker = "SourcePicker";
    public const string FrequencyBox = "FrequencyBox";

    /// <summary>The RDS station name beside the frequency box (shown in WFM with RDS on, when there is room).</summary>
    public const string StationName = "StationName";
    public const string ModePicker = "ModePicker";
    public const string PresetPicker = "PresetPicker";
    public const string TierToggle = "TierToggle";
    public const string PaletteButton = "PaletteButton";
    public const string SidePanelToggle = "SidePanelToggle";

    /// <summary>The "More" (⋯) button of a narrow window's toolbar, and its menu items (MainWindow.FitToolbar).</summary>
    public const string ToolbarOverflow = "ToolbarOverflow";
    public const string OverflowSimple = "OverflowSimple";
    public const string OverflowAdvanced = "OverflowAdvanced";
    public const string OverflowSearch = "OverflowSearch";

    /// <summary>The "More" menu's "What are you listening to?" submenu (the most compact toolbar), and one preset in it.</summary>
    public const string OverflowPresets = "OverflowPresets";

    public static string OverflowPreset(string id) => "OverflowPreset:" + id;

    /// <summary>The frequency box's live preview (<c>→ 7.074 GHz</c>) or its message (<c>Type a frequency like …</c>).</summary>
    public const string FrequencyHint = "FrequencyHint";

    // Body and status bar.
    public const string SidePanel = "SidePanel";
    public const string WaterfallView = "WaterfallView";

    // The five regions F6 cycles through, each a landmark (5a P8): the toolbar, the settings panel, the waterfall area, the decoder output pane and the status bar.
    public const string RegionToolbar = "RegionToolbar";
    public const string RegionSidePanel = SidePanel;
    public const string RegionWaterfall = "RegionWaterfall";
    public const string RegionOutputPane = "DecoderPane";
    public const string RegionStatusBar = "StatusBar";

    // Inside a setting row (each row is <see cref="Setting"/>): its control, its pin button and its error text.
    public const string SettingControl = "SettingControl";
    public const string SettingPin = "SettingPin";
    public const string SettingError = "SettingError";

    /// <summary>A setting row's ⓘ help button.</summary>
    public const string SettingHelp = "SettingHelp";

    /// <summary>The help card inside a help flyout (ⓘ, F1).</summary>
    public const string HelpFlyout = "HelpFlyout";

    /// <summary>A help card's "Related" link to the setting <paramref name="key"/> (same owner).</summary>
    public static string HelpLink(string key) => "HelpLink:" + key;

    /// <summary>A hidden 1×1 text in the waterfall whose name is <c>frames=&lt;n&gt; ingested=&lt;n&gt;</c> (renderer stats, refreshed every second; for the UI tests).</summary>
    public const string Stats = "ZeeSDR.Stats";
    public const string StatusBar = "StatusBar";
    public const string StatusSignal = "StatusSignal";
    public const string StatusMessage = "StatusMessage";

    // Overlays and pages.
    public const string NotificationArea = "NotificationArea";
    public const string StartupError = "StartupError";
    public const string PaletteBox = "PaletteBox";
    public const string PaletteResults = "PaletteResults";

    // SDR++ import dialog.
    public const string ImportDialog = "ImportDialog";
    public const string ImportFolderBox = "ImportFolderBox";
    public const string ImportPreviewButton = "ImportPreviewButton";
    public const string ImportApplyButton = "ImportApplyButton";
    public const string ImportCloseButton = "ImportCloseButton";
    public const string ImportLink = "ImportLink";

    // Side panel extras.
    public const string AdvancedRevealBar = "AdvancedRevealBar";
    public const string BookmarkList = "BookmarkList";
    public const string BookmarkAdd = "BookmarkAdd";

    // Bookmarks section v2 (Phase 3a Task 8).
    public const string BookmarkListPicker = "BookmarkListPicker";
    public const string BookmarkListShown = "BookmarkListShown";
    public const string BookmarkSearch = "BookmarkSearch";
    public const string BookmarkImport = "BookmarkImport";
    public const string BookmarkExport = "BookmarkExport";
    public const string BookmarkMore = "BookmarkMore";
    public const string BookmarkManageLists = "BookmarkManageLists";
    public const string BookmarkStarterOffer = "BookmarkStarterOffer";
    public const string BookmarkEditDialog = "BookmarkEditDialog";
    public const string BookmarkEditName = "BookmarkEditName";
    public const string BookmarkEditFrequency = "BookmarkEditFrequency";
    public const string BookmarkEditSave = "BookmarkEditSave";
    public const string BookmarkListsDialog = "BookmarkListsDialog";
    public const string StarterListsDialog = "StarterListsDialog";

    // Find FM stations (Phase 3a Task 14).
    public const string BookmarkFindStations = "BookmarkFindStations";
    public const string FindStationsDialog = "FindStationsDialog";
    public const string FindStationsStart = "FindStationsStart";
    public const string FindStationsStop = "FindStationsStop";
    public const string FindStationsProgress = "FindStationsProgress";
    public const string FindStationsResults = "FindStationsResults";
    public const string FindStationsSave = "FindStationsSave";
    public const string FindStationsReplace = "FindStationsReplace";

    // The recorder (Task 12).
    public const string RecordButton = "RecordButton";
    public const string OverflowRecord = "OverflowRecord";
    public const string StatusRecording = "StatusRecording";
    public const string RecordingsList = "RecordingsList";
    public const string RecordingsOpenFolder = "RecordingsOpenFolder";
    public const string RecordingPlay = "RecordingPlay";
    public const string RecordingPlayInZeeSdr = "RecordingPlayInZeeSdr";
    // Connections (Phase 3b Task 19).
    public const string ConnectionsSection = "ConnectionsSection";
    public const string LanWarningDialog = "LanWarningDialog";
    public const string LanWarningText = "LanWarningText";
    public const string LanWarningConfirm = "LanWarningConfirm";
    public const string LanWarningCancel = "LanWarningCancel";

    public static string ConnectionTool(string owner) => "ConnectionTool:" + owner;

    public static string ConnectionStatus(string owner) => "ConnectionStatus:" + owner;

    public static string ConnectionList(string owner) => "ConnectionList:" + owner;

    public static string ConnectionCopy(string owner) => "ConnectionCopy:" + owner;

    public static string ConnectionAddress(string owner) => "ConnectionAddress:" + owner;

    public static string ConnectionHowTo(string owner) => "ConnectionHowTo:" + owner;

    public static string ConnectionExplain(string owner) => "ConnectionExplain:" + owner;

    public static string ConnectionBandwidth(string owner) => "ConnectionBandwidth:" + owner;

    public static string ConnectionDataRate(string owner) => "ConnectionDataRate:" + owner;

    public static string ConnectionDropped(string owner) => "ConnectionDropped:" + owner;
    // Decoders (Phase 4a Task 9).
    public const string DecodersSection = "DecodersSection";
    public const string DecoderPane = "DecoderPane";
    public const string PagerNoticeDialog = "PagerNoticeDialog";
    public const string PagerNoticeText = "PagerNoticeText";
    public const string PagerNoticeAccept = "PagerNoticeAccept";
    public const string PagerNoticeCancel = "PagerNoticeCancel";
    public const string AprsNoticeDialog = "AprsNoticeDialog";
    public const string AprsNoticeText = "AprsNoticeText";
    public const string AprsNoticeAccept = "AprsNoticeAccept";
    public const string AprsNoticeCancel = "AprsNoticeCancel";

    public static string DecoderBadge(string instance) => "DecoderBadge:" + instance;

    public static string DecoderInfo(string instance) => "DecoderInfo:" + instance;

    public static string DecoderHelp(string instance) => "DecoderHelp:" + instance;

    public static string DecoderCard(string instance) => "DecoderCard:" + instance;

    public static string DecoderToggle(string instance) => "DecoderToggle:" + instance;

    public static string DecoderMove(string instance) => "DecoderMove:" + instance;

    public static string DecoderStatus(string instance) => "DecoderStatus:" + instance;

    public static string DecoderTab(string instance) => "DecoderTab:" + instance;

    public static string DecoderTable(string instance, string view) => "DecoderTable:" + instance + ":" + view;

    public static string DecoderLog(string instance, string view) => "DecoderLog:" + instance + ":" + view;

    public static string DecoderMeter(string instance, string view) => "DecoderMeter:" + instance + ":" + view;

    // Decoder pictures (Phase 4b Task 6).
    public static string DecoderImageTabs(string instance) => "DecoderImageTabs:" + instance;

    public static string DecoderImageTab(string instance, string view) => "DecoderImageTab:" + instance + ":" + view;

    public static string DecoderImage(string instance, string view) => "DecoderImage:" + instance + ":" + view;

    public static string DecoderImageFit(string instance, string view) => "DecoderImageFit:" + instance + ":" + view;

    public static string DecoderImageActual(string instance, string view) => "DecoderImageActual:" + instance + ":" + view;

    public static string DecoderImageRotate(string instance, string view) => "DecoderImageRotate:" + instance + ":" + view;

    public static string DecoderImageSave(string instance, string view) => "DecoderImageSave:" + instance + ":" + view;

    public static string DecoderImageMessage(string instance, string view) => "DecoderImageMessage:" + instance + ":" + view;
    // Receivers (3c).
    public const string ReceiversBar = "ReceiversBar";
    public const string ReceiverAdd = "ReceiverAdd";
    public const string ReceiverRemoveDialog = "ReceiverRemoveDialog";

    public static string Receiver(string name) => "Receiver:" + name;

    public static string ReceiverMute(string name) => "ReceiverMute:" + name;

    public static string ReceiverRemove(string name) => "ReceiverRemove:" + name;

    // Satellites (Phase 4c Tasks 6 to 8).
    public const string SatellitesSection = "SatellitesSection";
    public const string SatellitesLatitude = "SatellitesLatitude";
    public const string SatellitesLongitude = "SatellitesLongitude";
    public const string SatellitesSetLocation = "SatellitesSetLocation";
    public const string SatellitesClearLocation = "SatellitesClearLocation";
    public const string SatellitesCity = "SatellitesCity";
    public const string SatellitesLocationError = "SatellitesLocationError";
    public const string SatellitesBanner = "SatellitesBanner";
    public const string SatellitesNotice = "SatellitesNotice";
    public const string SatellitesUpdate = "SatellitesUpdate";
    public const string SatellitesUpdateStatus = "SatellitesUpdateStatus";
    public const string SatellitesEmpty = "SatellitesEmpty";
    public const string SatellitesRetiredNote = "SatellitesRetiredNote";
    public const string SatellitesList = "SatellitesList";
    public const string SatellitesPasses = "SatellitesPasses";
    public const string SatelliteUpdateDialog = "SatelliteUpdateDialog";
    public const string SatelliteUpdateNoteText = "SatelliteUpdateNoteText";
    public const string SatelliteUpdateAccept = "SatelliteUpdateAccept";
    public const string SatelliteUpdateCancel = "SatelliteUpdateCancel";
    public const string SkyTrack = "SkyTrack";
    public const string SkyTrackSummary = "SkyTrackSummary";
    public const string SkyTrackTable = "SkyTrackTable";
    public const string SatellitesTuneActions = "SatellitesTuneActions";
    public const string SatellitesDownlink = "SatellitesDownlink";
    public const string SatellitesTuneStart = "SatellitesTuneStart";
    public const string SatellitesTuneNow = "SatellitesTuneNow";
    public const string SatellitesTuneStatus = "SatellitesTuneStatus";
    public const string SatellitesDopplerSwitch = "SatellitesDopplerSwitch";
    public const string SatellitesDopplerStatus = "SatellitesDopplerStatus";
    public const string SatellitesDopplerStop = "SatellitesDopplerStop";
    public const string SatellitesDopplerResume = "SatellitesDopplerResume";

    public static string SatelliteRow(int norad) => "SatelliteRow:" + norad.ToString(System.Globalization.CultureInfo.InvariantCulture);

    public static string SatellitePass(int norad, DateTime aosUtc) =>
        "SatellitePass:" + norad.ToString(System.Globalization.CultureInfo.InvariantCulture) + ":" + aosUtc.ToString("yyyyMMddHHmmss", System.Globalization.CultureInfo.InvariantCulture);

    // Signals (Phase 5a Task 11).
    public const string SignalsToggle = "SignalsToggle";
    public const string SignalsSection = "SignalsSection";
    public const string SignalsList = "SignalsList";
    public const string SignalsNext = "SignalsNext";
    public const string SignalsPrevious = "SignalsPrevious";
    public const string SignalsCount = "SignalsCount";
    public const string SignalsSectionToggle = "SignalsSectionToggle";

    /// <summary>The hidden text that carries what a screen reader is told after Tune, Next or Previous (raw view).</summary>
    public const string Announcer = "ZeeSDR.Announcer";

    public static string SignalTune(uint id) => "SignalTune:" + id.ToString(System.Globalization.CultureInfo.InvariantCulture);

    public static string SignalBookmark(uint id) => "SignalBookmark:" + id.ToString(System.Globalization.CultureInfo.InvariantCulture);

    // About.
    public const string AboutDialog = "AboutDialog";
    public const string AboutButton = "AboutButton";
    public const string AboutAuthor = "AboutAuthor";
    public const string AboutEmail = "AboutEmail";
    public const string AboutProjectLink = "AboutProjectLink";
    public const string AboutCredit = "AboutCredit";
    public const string AboutCreditLink = "AboutCreditLink";
    public const string AboutVersion = "AboutVersion";
    public const string AboutLicences = "AboutLicences";
    public const string AboutSource = "AboutSource";
    public const string AboutLogFolder = "AboutLogFolder";
    public const string AboutCopyDetails = "AboutCopyDetails";

    /// <summary>The window's one first-use TeachingTip (plan P4).</summary>
    public const string TeachingTip = "TeachingTip";

    // The first-run wizard (plan P7).
    public const string WizardOverlay = "WizardOverlay";
    public const string WizardNext = "WizardNext";
    public const string WizardBack = "WizardBack";
    public const string WizardSkip = "WizardSkip";
    public const string WizardFinish = "WizardFinish";
    public const string WizardChoices = "WizardChoices";
    public const string WizardFinding = "WizardFinding";
    public const string WizardNetwork = "WizardNetwork";

    // The driver page and dialog (plan P8).
    public const string DriverDialog = "DriverDialog";
    public const string DriverExplanation = "DriverExplanation";
    public const string DriverInstallButton = "DriverInstallButton";
    public const string DriverGuidanceButton = "DriverGuidanceButton";
    public const string DriverGuidance = "DriverGuidance";
    public const string DriverResult = "DriverResult";

    /// <summary>A setting row: <c>"Setting:" + owner + "/" + key</c>.</summary>
    public static string Setting(string owner, string key) => "Setting:" + owner + "/" + key;
}
