// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Signals;

namespace ZeeSDR.Shell.Help;

/// <summary>
/// The keys of the help pack's <c>text</c> and <c>lines</c> entries. Keys are stable ids, never English text (ruling D2).
/// A key whose constant name ends in <c>Steps</c> is a <c>lines</c> entry (read with <see cref="HelpPack.Lines"/>); every
/// other key is a <c>text</c> entry (read with <see cref="HelpPack.Text"/>).
/// </summary>
public static class HelpKeys
{
    // Coaching (plan P5).
    public const string CoachOverload = "coach.overload";
    public const string CoachOverloadAuto = "coach.overloadAuto";
    public const string CoachSquelch = "coach.squelch";
    public const string CoachNothingTitle = "coach.nothingTitle";
    public const string CoachChecklistSteps = "coach.checklistSteps";

    // Driver page (plan P8, R4, R21).
    public const string DriverExplain = "driver.explain";
    public const string DriverExplainNoDevice = "driver.explainNoDevice";
    public const string DriverZadigSteps = "driver.zadigSteps";
    public const string DriverProbeSlow = "driver.probeSlow";
    public const string DriverStartFailedNeedsDriver = "driver.startFailedNeedsDriver";
    public const string DriverInstalled = "driver.installed";
    public const string DriverRebootNeeded = "driver.rebootNeeded";

    // The only driver results that may say "Nothing changed" (R4).
    public const string DriverDeclined = "driver.declined";
    public const string DriverDeviceGone = "driver.deviceGone";
    public const string DriverHelperMissing = "driver.helperMissing";
    public const string DriverNotElevated = "driver.notElevated";
    public const string DriverRefused = "driver.refused";
    public const string DriverNotAnRtlSdr = "driver.notAnRtlSdr";

    // Driver results that must not say it.
    public const string DriverFailed = "driver.failed";
    public const string DriverNoInboxDriver = "driver.noInboxDriver";
    public const string DriverTimedOut = "driver.timedOut";
    public const string DriverAlreadyRunning = "driver.alreadyRunning";

    // Presets (plan P6).
    public const string PresetCustom = "preset.custom";
    public const string PresetJustExplore = "preset.justExplore";
    public const string PresetPlaceholder = "preset.placeholder";

    // Tips (plan P4).
    public const string TipFallbackPrefix = "tip.fallbackPrefix";
    public const string TipsReset = "tips.reset";

    // First-run wizard (plan P7).
    public const string WizardWelcomeTitle = "wizard.welcomeTitle";
    public const string WizardWelcomeText = "wizard.welcomeText";
    public const string WizardRadioReady = "wizard.radioReady";
    public const string WizardRadioNeedsDriver = "wizard.radioNeedsDriver";
    public const string WizardRadioNotFound = "wizard.radioNotFound";
    public const string WizardRadioNetwork = "wizard.radioNetwork";
    public const string WizardRadioTitle = "wizard.radioTitle";
    public const string WizardListenTitle = "wizard.listenTitle";
    public const string WizardReadyTitle = "wizard.readyTitle";
    public const string WizardSkipConfirm = "wizard.skipConfirm";

    // First-run wizard view-model (Task 12): finding texts, button labels and the Ready summary.
    public const string WizardRadioLooking = "wizard.radioLooking";
    public const string WizardRadioNetworkChosen = "wizard.radioNetworkChosen";
    public const string WizardNext = "wizard.next";
    public const string WizardContinueWithoutRadio = "wizard.continueWithoutRadio";
    public const string WizardSetUpLater = "wizard.setUpLater";
    public const string WizardStartListening = "wizard.startListening";
    public const string WizardFinish = "wizard.finish";
    public const string WizardSummaryReady = "wizard.summaryReady";
    public const string WizardSummaryNetwork = "wizard.summaryNetwork";
    public const string WizardSummaryNoRadio = "wizard.summaryNoRadio";
    public const string WizardSummaryPreset = "wizard.summaryPreset";
    public const string WizardSummaryExplore = "wizard.summaryExplore";

    // Station lists (Phase 3a P3): {list} and {name} are substituted.
    public const string StationListsChipHint = "stationLists.chipHint";
    public const string StationLabelFromLists = "stationLabel.fromLists";
    public const string StationLabelFromStation = "stationLabel.fromStation";
    public const string StationLabelWithTip = "stationLabel.withTip";
    public const string StationListsInYourList = "stationLists.inYourList";
    public const string StationListsDeleteConfirm = "stationLists.deleteConfirm";
    public const string StationListsRenameTaken = "stationLists.renameTaken";
    public const string StationListsRenameEmpty = "stationLists.renameEmpty";

    // Bookmarks (Phase 3a Task 7): {n}, {bookmarks}, {lists}, {file} and {list} are substituted.
    public const string BookmarksCountMany = "bookmarks.countMany";
    public const string BookmarksCountOne = "bookmarks.countOne";
    public const string BookmarksListsMany = "bookmarks.listsMany";
    public const string BookmarksListsOne = "bookmarks.listsOne";
    public const string BookmarksImportAdded = "bookmarks.importAdded";
    public const string BookmarksImportSkippedMany = "bookmarks.importSkippedMany";
    public const string BookmarksImportSkippedOne = "bookmarks.importSkippedOne";
    public const string BookmarksImportNothingNew = "bookmarks.importNothingNew";
    public const string BookmarksExportDone = "bookmarks.exportDone";
    public const string BookmarksExportFailed = "bookmarks.exportFailed";
    public const string BookmarksExportNothing = "bookmarks.exportNothing";
    public const string BookmarksEditNameEmpty = "bookmarks.editNameEmpty";
    public const string BookmarksEditBadFrequency = "bookmarks.editBadFrequency";
    public const string BookmarksEditBadBandwidth = "bookmarks.editBadBandwidth";
    public const string BookmarksEditDuplicate = "bookmarks.editDuplicate";
    public const string BookmarksPaletteImport = "bookmarks.paletteImport";
    public const string BookmarksPaletteExport = "bookmarks.paletteExport";
    public const string BookmarksPaletteStarter = "bookmarks.paletteStarter";
    public const string BookmarksPaletteShowList = "bookmarks.paletteShowList";
    public const string BookmarksPaletteHideList = "bookmarks.paletteHideList";
    public const string BookmarksPaletteFindStations = "bookmarks.paletteFindStations";

    // Find FM stations (Phase 3a P5): {freq} is the frequency in MHz.
    public const string FinderNotRunning = "finder.notRunning";
    public const string FinderCouldNotStart = "finder.couldNotStart";
    public const string FinderScanRunning = "finder.scanRunning";
    public const string FinderStopHint = "finder.stopHint";
    public const string FinderFallbackName = "finder.fallbackName";
    public const string FinderExplain = "finder.explain";
    public const string FinderFound = "finder.found";
    public const string FinderChecking = "finder.checking";
    public const string FinderNoneFound = "finder.noneFound";
    public const string FinderSaved = "finder.saved";
    public const string FinderSummary = "finder.summary";

    // Recorder and Recordings (Phase 3a P8, P9): {time}, {size}, {file} are substituted.
    public const string RecorderToggleStart = "recorder.toggleStart";
    public const string RecorderToggleStop = "recorder.toggleStop";
    public const string RecorderStoppedSource = "recorder.stoppedSource";
    public const string RecorderStatus = "recorder.status";
    public const string RecorderEstimate = "recorder.estimate";
    public const string RecorderStoppedTitle = "recorder.stoppedTitle";
    public const string RecordingsEmpty = "recordings.empty";
    public const string RecordingsOneDrive = "recordings.oneDrive";
    public const string RecordingsOneDriveTitle = "recordings.oneDriveTitle";
    public const string RecordingsOpenFailed = "recordings.openFailed";
    public const string RecordingsOpenFolder = "recordings.openFolder";
    // Connections (Phase 3b P13, ruling I2).
    public const string ConnectionsTitle = "connections.title";
    public const string ConnectionsIntro = "connections.intro";
    public const string ConnectionsLanWarningTitle = "connections.lanWarningTitle";
    public const string ConnectionsLanWarning = "connections.lanWarning";
    public const string ConnectionsLanWarningTool = "connections.lanWarningTool";
    public const string ConnectionsLanWarningConfirm = "connections.lanWarningConfirm";
    public const string ConnectionsLanWarningCancel = "connections.lanWarningCancel";
    public const string ConnectionsCopyAddress = "connections.copyAddress";
    public const string ConnectionsCopied = "connections.copied";
    public const string ConnectionsNoPrograms = "connections.noPrograms";
    public const string ConnectionsDisconnectAll = "connections.disconnectAll";
    public const string ConnectionsTurnedOnEarlier = "connections.turnedOnEarlier";
    public const string ConnectionsNetworkSink = "connections.networkSink";
    public const string ConnectionsConnectedFor = "connections.connectedFor";
    public const string ConnectionsRigctlHowToTitle = "connections.rigctlHowToTitle";
    public const string ConnectionsBandwidth = "connections.bandwidth";

    // Decoder views (Phase 4a Task 7).
    public const string DecodersViewGap = "decoders.view.gap";
    public const string DecodersViewEmpty = "decoders.view.empty";

    // The Decoders section (Phase 4a Task 8). Each decoder's card also reads <helpPrefix>.title and <helpPrefix>.summary.
    public const string DecodersTitle = "decoders.title";
    public const string DecodersTurnOn = "decoders.turnOn";
    public const string DecodersTurnOff = "decoders.turnOff";
    public const string DecodersMove = "decoders.move";
    public const string DecodersOffer = "decoders.offer";
    public const string DecodersOfferAsk = "decoders.offerAsk";
    public const string DecodersOfferStopped = "decoders.offerStopped";
    public const string DecodersCouldNotTurnOn = "decoders.couldNotTurnOn";
    public const string DecodersOutsideBand = "decoders.outsideBand";
    public const string DecodersFollowStopped = "decoders.followStopped";
    public const string DecodersCouldNotTurnOff = "decoders.couldNotTurnOff";
    public const string DecodersDialogBusy = "decoders.dialogBusy";
    public const string DecodersPaletteOn = "decoders.paletteOn";
    public const string DecodersPaletteOff = "decoders.paletteOff";
    public const string PagerTitle = "pager.title";
    public const string PagerSummary = "pager.summary";
    public const string PagerNoticeTitle = "pager.notice.title";
    public const string PagerNoticeBody = "pager.notice.body";
    public const string PagerNoticeAccept = "pager.notice.accept";
    public const string PagerNoticeCancel = "pager.notice.cancel";
    public const string MeteorTitle = "meteor.title";
    public const string MeteorSummary = "meteor.summary";
    public const string VorTitle = "vor.title";
    public const string VorSummary = "vor.summary";
    public const string VorRadial = "vor.radial";
    public const string VorQuality = "vor.quality";
    public const string VorNoBearing = "vor.noBearing";

    // Receivers (3c).
    public const string ReceiversTitle = "receivers.title";
    public const string ReceiversAdd = "receivers.add";
    public const string ReceiversAtMost = "receivers.atMost";
    public const string ReceiversCouldNotAdd = "receivers.couldNotAdd";
    public const string ReceiversLastOne = "receivers.lastOne";
    public const string ReceiversUsedByRecorder = "receivers.usedByRecorder";
    public const string ReceiversUsedByScanner = "receivers.usedByScanner";
    public const string ReceiversAnd = "receivers.and";
    public const string ReceiversRemoveTitle = "receivers.removeTitle";
    public const string ReceiversRemoveBody = "receivers.removeBody";
    public const string ReceiversRemove = "receivers.remove";
    public const string ReceiversKeep = "receivers.keep";
    public const string ReceiversMute = "receivers.mute";
    public const string ReceiversUnmute = "receivers.unmute";
    public const string ReceiversSelect = "receivers.select";
    public const string ReceiversAddLabel = "receivers.addLabel";
    public const string ReceiversSelected = "receivers.selected";
    public const string ScannerCouldNotStart = "scanner.couldNotStart";
    public const string ScannerDecoderReceiver = "scanner.decoderReceiver";
    public const string DecodersOffForScan = "decoders.offForScan";
    public const string DecodersOffForPreset = "decoders.offForPreset";

    // About box v2 and the unclean-exit notice (5a P13, P14).
    public const string AboutTitle = "about.title";
    public const string AboutClose = "about.close";
    public const string AboutVersion = "about.version";
    public const string AboutVersionDev = "about.versionDev";
    public const string AboutLicenceTitle = "about.licenceTitle";
    public const string AboutLicenceBody = "about.licenceBody";
    public const string AboutLicenceLink = "about.licenceLink";
    public const string AboutCreditTitle = "about.creditTitle";
    public const string AboutCreditBody = "about.creditBody";
    public const string AboutCreditLink = "about.creditLink";
    public const string AboutAuthor = "about.author";
    public const string AboutLicences = "about.licences";
    public const string AboutLicencesMissing = "about.licencesMissing";
    public const string AboutSource = "about.source";
    public const string AboutSourceMissing = "about.sourceMissing";
    public const string AboutLogFolder = "about.logFolder";
    public const string AboutCopyDetails = "about.copyDetails";
    public const string AboutCopied = "about.copied";
    public const string AboutAbi = "about.abi";
    public const string LogUncleanExitTitle = "log.uncleanExitTitle";
    public const string LogUncleanExit = "log.uncleanExit";
    public const string LogOpenFolder = "log.openFolder";
    public const string ScannerPresetBand = "scanner.presetBand";
    public const string ConnectionsRigctlHowToWsjtxSteps = "connections.rigctlHowToWsjtxSteps";
    public const string ConnectionsRigctlHowToGpredictSteps = "connections.rigctlHowToGpredictSteps";
    public const string ConnectionsRigctlHowToFldigiSteps = "connections.rigctlHowToFldigiSteps";
    public const string RecordingsTitle = "recordings.title";
    public const string RecordingsFolder = "recordings.folder";
    public const string RecordingsPlay = "recordings.play";
    public const string RecordingsPlayInZeeSdr = "recordings.playInZeeSdr";
    public const string RecordingsKindAudio = "recordings.kindAudio";
    public const string RecordingsKindBaseband = "recordings.kindBaseband";

    // Signals (Phase 5a Task 10, P16): {freq}, {strength}, {width}, {guess}, {name} and {n} are substituted.
    public const string SignalsTitle = "signals.title";
    public const string SignalsSectionHelp = "signals.sectionHelp";
    public const string SignalsTurnOn = "signals.turnOn";
    public const string SignalsTurnOff = "signals.turnOff";
    public const string SignalsTune = "signals.tune";
    public const string SignalsBookmark = "signals.bookmark";
    public const string SignalsRow = "signals.row";
    public const string SignalsAnnounce = "signals.announce";
    public const string SignalsAnnounceNamed = "signals.announceNamed";
    public const string SignalsCount = "signals.count";
    public const string SignalsCountOne = "signals.countOne";
    public const string SignalsNoneAbove = "signals.noneAbove";
    public const string SignalsNoneBelow = "signals.noneBelow";
    public const string SignalsStrengthWeak = "signals.strength.weak";
    public const string SignalsStrengthMedium = "signals.strength.medium";
    public const string SignalsStrengthStrong = "signals.strength.strong";
    public const string SignalsGuessWfm = ModeGuess.Wfm;
    public const string SignalsGuessAirband = ModeGuess.Airband;
    public const string SignalsGuessNfm = ModeGuess.Nfm;
    public const string SignalsGuessSsb = ModeGuess.Ssb;
    public const string SignalsGuessCarrier = ModeGuess.Carrier;
    public const string SignalsGuessData = ModeGuess.Data;
    public const string SignalsChipHint = "signals.chipHint";
    public const string SignalsChipHintPlain = "signals.chipHintPlain";
    public const string SignalsOffExplain = "signals.offExplain";
    public const string SignalsEmptyExplain = "signals.emptyExplain";
    public const string SignalsCouldNotTurnOn = "signals.couldNotTurnOn";
    public const string SignalsCouldNotTune = "signals.couldNotTune";
    public const string SignalsPaletteOn = "signals.paletteOn";
    public const string SignalsPaletteOff = "signals.paletteOff";
    public const string SignalsPaletteNext = "signals.paletteNext";
    public const string SignalsPalettePrevious = "signals.palettePrevious";
}

/// <summary>
/// The toolbar controls that have help in the pack's <c>toolbar</c> map. There is no mode id: the mode picker uses the
/// <c>Radio/mode</c> descriptor, because setting help comes from descriptors (P2, R20).
/// </summary>
public static class ToolbarHelpIds
{
    public const string Start = "start", Source = "source", Frequency = "frequency", Preset = "preset", Tier = "tier", Search = "search",
        Station = "station";
}
