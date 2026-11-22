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
    public const string ConnectionsIqTitle = "connections.iqTitle";
    public const string ConnectionsIqExplain = "connections.iqExplain";
    public const string ConnectionsIqHowToTitle = "connections.iqHowToTitle";
    public const string ConnectionsIqHowToSameComputer = "connections.iqHowToSameComputer";
    public const string ConnectionsIqHowToOtherComputer = "connections.iqHowToOtherComputer";
    public const string ConnectionsDataRate = "connections.dataRate";
    public const string ConnectionsDropped = "connections.dropped";
    public const string ConnectionsDroppedNone = "connections.droppedNone";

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
    public const string AboutProjectLink = "about.projectLink";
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
    public const string ConnectionsIqHowToSameComputerSteps = "connections.iqHowToSameComputerSteps";
    public const string ConnectionsIqHowToOtherComputerSteps = "connections.iqHowToOtherComputerSteps";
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

    // Task 6: the literals that were in XAML (grouped by area: toolbar, about, bookmarks, import, driver, statusBar, startupError, palette, settings, wizard, waterfall).
    public const string ToolbarNotifications = "toolbar.notifications";
    public const string ToolbarResizeTheSettingsPanel = "toolbar.resizeTheSettingsPanel";
    public const string ToolbarSettings = "toolbar.settings";
    public const string ToolbarRecord = "toolbar.record";
    public const string ToolbarSearch = "toolbar.search";
    public const string ToolbarAdvancedSettings = "toolbar.advancedSettings";
    public const string ToolbarSimpleSettings = "toolbar.simpleSettings";
    public const string ToolbarMore = "toolbar.more";
    public const string ToolbarSettingsShown = "toolbar.settingsShown";
    public const string ToolbarMode = "toolbar.mode";

    // Gain on the toolbar.
    public const string GainName = "gain.name";
    public const string GainAuto = "gain.auto";
    public const string GainAutoName = "gain.autoName";
    public const string GainSliderName = "gain.sliderName";
    public const string GainTip = "gain.tip";
    public const string GainAutoTip = "gain.autoTip";
    public const string GainValue = "gain.value";
    public const string GainUnavailable = "gain.unavailable";
    public const string GainLower = "gain.lower";
    public const string GainHigher = "gain.higher";
    public const string GainLabel = "gain.label";

    // Squelch on the toolbar.
    public const string SquelchName = "squelch.name";
    public const string SquelchLabel = "squelch.label";
    public const string SquelchSwitchName = "squelch.switchName";
    public const string SquelchSliderName = "squelch.sliderName";
    public const string SquelchOn = "squelch.on";
    public const string SquelchOff = "squelch.off";
    public const string SquelchTip = "squelch.tip";
    public const string SquelchValue = "squelch.value";
    public const string SquelchUnavailable = "squelch.unavailable";
    public const string SquelchOverflowOnOff = "squelch.overflowOnOff";
    public const string SquelchLower = "squelch.lower";
    public const string SquelchHigher = "squelch.higher";
    public const string ToolbarStationName = "toolbar.stationName";
    public const string ToolbarSource = "toolbar.source";
    public const string ToolbarStart = "toolbar.start";
    public const string ToolbarSettingsPanel = "toolbar.settingsPanel";
    public const string ToolbarShowOrHideTheSettings = "toolbar.showOrHideTheSettings";
    public const string SettingsBrowse = "settings.browse";
    public const string SettingsTheDefaultFolderOrType = "settings.theDefaultFolderOrType";
    public const string SettingsTypeAPathOrChoose = "settings.typeAPathOrChoose";
    public const string WaterfallWaterfall = "waterfall.waterfall";
    public const string AboutSEEEVERYSIGNAL = "about.sEEEVERYSIGNAL";
    public const string BookmarksManageLists = "bookmarks.manageLists";
    public const string BookmarksMoreBookmarkCommands = "bookmarks.moreBookmarkCommands";
    public const string BookmarksAsAZeeSDRList = "bookmarks.asAZeeSDRList";
    public const string BookmarksForSDR = "bookmarks.forSDR";
    public const string BookmarksAsACSVFileExcel = "bookmarks.asACSVFileExcel";
    public const string BookmarksExportBookmarks = "bookmarks.exportBookmarks";
    public const string BookmarksSaveThePickedListOr = "bookmarks.saveThePickedListOr";
    public const string BookmarksExport = "bookmarks.export";
    public const string BookmarksImportABookmarkList = "bookmarks.importABookmarkList";
    public const string BookmarksAddBookmarksFromAZeeSDR = "bookmarks.addBookmarksFromAZeeSDR";
    public const string BookmarksImport = "bookmarks.import";
    public const string BookmarksAddThisFrequency = "bookmarks.addThisFrequency";
    public const string BookmarksSaveTheFrequencyYouRe = "bookmarks.saveTheFrequencyYouRe";
    public const string BookmarksClickToTuneHereRight = "bookmarks.clickToTuneHereRight";
    public const string BookmarksBookmarks = "bookmarks.bookmarks";
    public const string BookmarksNoBookmarksMatch = "bookmarks.noBookmarksMatch";
    public const string BookmarksNoBookmarksYetAddOne = "bookmarks.noBookmarksYetAddOne";
    public const string BookmarksNotNow = "bookmarks.notNow";
    public const string BookmarksMore = "bookmarks.more";
    public const string BookmarksPublishedChannelPlansNamedFor = "bookmarks.publishedChannelPlansNamedFor";
    public const string BookmarksAddAReadyMadeChannel = "bookmarks.addAReadyMadeChannel";
    public const string BookmarksSearchBookmarks = "bookmarks.searchBookmarks";
    public const string BookmarksSearchByNameOrFrequency = "bookmarks.searchByNameOrFrequency";
    public const string BookmarksShowThisListOnThe = "bookmarks.showThisListOnThe";
    public const string BookmarksBookmarkList = "bookmarks.bookmarkList";
    public const string BookmarksShowTheBookmarksOfOne = "bookmarks.showTheBookmarksOfOne";
    public const string BookmarksShowOnlyThisList = "bookmarks.showOnlyThisList";
    public const string BookmarksEdit = "bookmarks.edit";
    public const string PaletteNothingMatchesTryAFrequency = "palette.nothingMatchesTryAFrequency";
    public const string PaletteResults = "palette.results";
    public const string PaletteSearchSettingsFrequenciesBands = "palette.searchSettingsFrequenciesBands";
    public const string PaletteSearchSettingsFrequenciesBands2 = "palette.searchSettingsFrequenciesBands2";
    public const string DriverSetUpYourRTLSDR = "driver.setUpYourRTLSDR";
    public const string DriverLookAgain = "driver.lookAgain";
    public const string DriverOpenTheZadigWebsite = "driver.openTheZadigWebsite";
    public const string DriverShowMeHowToDo = "driver.showMeHowToDo";
    public const string DriverInstallDriver = "driver.installDriver";
    public const string WizardBack = "wizard.back";
    public const string WizardSkipSetup = "wizard.skipSetup";
    public const string WizardSetUpZeeSDR = "wizard.setUpZeeSDR";
    public const string ImportChooseAnotherFolder = "import.chooseAnotherFolder";
    public const string ImportTheWaterfallIsnTShowing = "import.theWaterfallIsnTShowing";
    public const string ImportBandPlans = "import.bandPlans";
    public const string ImportDisplayAndColourSchemes = "import.displayAndColourSchemes";
    public const string ImportAudio = "import.audio";
    public const string ImportRadio = "import.radio";
    public const string ImportHereSWhatZeeSDRFound = "import.hereSWhatZeeSDRFound";
    public const string ImportLookAtWhatTheFolder = "import.lookAtWhatTheFolder";
    public const string ImportPreview = "import.preview";
    public const string ImportChooseTheSDRFolder = "import.chooseTheSDRFolder";
    public const string ImportSDRFolder = "import.sDRFolder";
    public const string ImportForExampleCUsersYou = "import.forExampleCUsersYou";
    public const string ImportZeeSDRCanCopyYourSettings = "import.zeeSDRCanCopyYourSettings";
    public const string ImportImport = "import.import";
    public const string ImportImportFromSDR = "import.importFromSDR";
    public const string SettingsImportFromSDR = "settings.importFromSDR";
    public const string SettingsCopyYourSettingsBookmarksColour = "settings.copyYourSettingsBookmarksColour";
    public const string SettingsMoveDown = "settings.moveDown";
    public const string SettingsMoveUp = "settings.moveUp";
    public const string SettingsSettingsSections = "settings.settingsSections";
    public const string SettingsShowAllSettings = "settings.showAllSettings";
    public const string SettingsShowAdvanced = "settings.showAdvanced";
    public const string SettingsKeepThisSettingInSimple = "settings.keepThisSettingInSimple";
    public const string SettingsPinToSimple = "settings.pinToSimple";
    public const string StartupErrorQuit = "startupError.quit";
    public const string StartupErrorZeeSDRCouldnTStart = "startupError.zeeSDRCouldnTStart";
    public const string StatusBarAboutZeeSDRVersionAuthorLicences = "statusBar.aboutZeeSDRVersionAuthorLicences";
    public const string StatusBarAbout = "statusBar.about";
    public const string StatusBarStopRecording = "statusBar.stopRecording";
    public const string StatusBarOverload = "statusBar.overload";
    public const string StatusBarStatusBar = "statusBar.statusBar";
    // Task 6 (code-built views and view-model sentences).
    public const string CommonYes = "common.yes";
    public const string CommonNo = "common.no";
    public const string CommonDone = "common.done";
    public const string CommonClose = "common.close";
    public const string CommonCancel = "common.cancel";
    public const string CommonSave = "common.save";
    public const string CommonDelete = "common.delete";
    public const string CommonAdd = "common.add";
    public const string CommonAdded = "common.added";
    public const string SettingsHelpFor = "settings.helpFor";
    public const string SettingsHelpForTip = "settings.helpForTip";
    public const string SettingsUnpinName = "settings.unpinName";
    public const string SettingsPinName = "settings.pinName";
    public const string SettingsUnpinTip = "settings.unpinTip";
    public const string SettingsPinTip = "settings.pinTip";
    public const string SettingsAdvancedIs = "settings.advancedIs";
    public const string SettingsPinOrShow = "settings.pinOrShow";
    public const string SettingsShowAllToSee = "settings.showAllToSee";
    public const string SettingsNotShownNow = "settings.notShownNow";
    public const string SettingsCouldNotShow = "settings.couldNotShow";
    public const string SettingsCouldNotShowIn = "settings.couldNotShowIn";
    public const string SidePanelBookmarksPlaceholder = "sidePanel.bookmarksPlaceholder";
    public const string BookmarkEditTitleAdd = "bookmarkEdit.titleAdd";
    public const string BookmarkEditTitleEdit = "bookmarkEdit.titleEdit";
    public const string BookmarkEditName = "bookmarkEdit.name";
    public const string BookmarkEditFrequency = "bookmarkEdit.frequency";
    public const string BookmarkEditFrequencyHint = "bookmarkEdit.frequencyHint";
    public const string BookmarkEditMode = "bookmarkEdit.mode";
    public const string BookmarkEditKeepMode = "bookmarkEdit.keepMode";
    public const string BookmarkEditBandwidth = "bookmarkEdit.bandwidth";
    public const string BookmarkEditBandwidthHint = "bookmarkEdit.bandwidthHint";
    public const string BookmarkEditList = "bookmarkEdit.list";
    public const string BookmarkEditListHint = "bookmarkEdit.listHint";
    public const string BookmarkEditNotes = "bookmarkEdit.notes";
    public const string BookmarksDetailMode = "bookmarks.detailMode";
    public const string BookmarksDetailList = "bookmarks.detailList";
    public const string ListsNone = "lists.none";
    public const string ListsTitle = "lists.title";
    public const string ListsColourTip = "lists.colourTip";
    public const string ListsNameOf = "lists.nameOf";
    public const string ListsColourOf = "lists.colourOf";
    public const string ListsShowOn = "lists.showOn";
    public const string ListsShownTip = "lists.shownTip";
    public const string ListsHiddenTip = "lists.hiddenTip";
    public const string ListsDeleteName = "lists.deleteName";
    public const string StarterListsTitle = "starterLists.title";
    public const string StarterListsIntro = "starterLists.intro";
    public const string StarterListsNone = "starterLists.none";
    public const string StarterListsAddName = "starterLists.addName";
    public const string StarterListsChannels = "starterLists.channels";
    public const string DecodersOutputName = "decoders.outputName";
    public const string DecodersResizeOutput = "decoders.resizeOutput";
    public const string DecodersSectionName = "decoders.sectionName";
    public const string DecodersNoneInstalled = "decoders.noneInstalled";
    public const string DecodersPictureSaved = "decoders.picture.saved";
    public const string DecodersPictureFailed = "decoders.picture.failed";
    public const string DecodersColourTitle = "decoders.colour.title";
    public const string DecodersImageFit = "decoders.image.fit";
    public const string DecodersImageActual = "decoders.image.actual";
    public const string DecodersImageRotate = "decoders.image.rotate";
    public const string DecodersImageSave = "decoders.image.save";
    public const string DecodersImageEmpty = "decoders.image.empty";
    public const string DecodersImageName = "decoders.image.name";
    public const string DecodersHelpHeader = "decoders.helpHeader";
    public const string MeteorExperimental = "meteor.experimental";
    public const string MeteorHelp = "meteor.help";
    public const string SstvTitle = "sstv.title";
    public const string SstvSummary = "sstv.summary";
    public const string SstvInfo = "sstv.info";
    public const string SstvHelp = "sstv.help";
    public const string AprsTitle = "aprs.title";
    public const string AprsSummary = "aprs.summary";
    public const string AprsHelp = "aprs.help";
    public const string AprsNoticeTitle = "aprs.notice.title";
    public const string AprsNoticeBody = "aprs.notice.body";
    public const string AprsNoticeAccept = "aprs.notice.accept";
    public const string AprsNoticeCancel = "aprs.notice.cancel";
    public const string ConnectionsProgramsOf = "connections.programsOf";
    public const string ConnectionsCopyAddressOf = "connections.copyAddressOf";
    public const string ConnectionsDisconnectAllOf = "connections.disconnectAllOf";
    public const string ConnectionsStep = "connections.step";
    public const string FinderTitle = "finder.title";
    public const string FinderStart = "finder.start";
    public const string FinderStopKeep = "finder.stopKeep";
    public const string FinderProgressName = "finder.progressName";
    public const string FinderResultsName = "finder.resultsName";
    public const string FinderSaveAs = "finder.saveAs";
    public const string FinderReplace = "finder.replace";
    public const string FinderReplaceTip = "finder.replaceTip";
    public const string FinderSearchAgain = "finder.searchAgain";
    public const string FinderKeepName = "finder.keepName";
    public const string FinderNameFor = "finder.nameFor";
    public const string FinderDetailRds = "finder.detailRds";
    public const string RecordingsDetail = "recordings.detail";
    public const string RecordingsPartsJoin = "recordings.partsJoin";
    public const string StartupErrorLogsIn = "startupError.logsIn";
    public const string HelpCardName = "helpCard.name";
    public const string ToolbarFrequencyTip = "toolbar.frequencyTip";
    public const string ToolbarSearchTip = "toolbar.searchTip";
    public const string ToolbarStartTip = "toolbar.startTip";
    public const string WaterfallSignalsTip = "waterfall.signalsTip";
    public const string WizardSkipTitle = "wizard.skipTitle";
    public const string ReceiversItemName = "receivers.itemName";
    public const string ReceiversItemNameSelected = "receivers.itemNameSelected";
    public const string ImportCountItemOne = "import.countItemOne";
    public const string ImportCountItemMany = "import.countItemMany";
    public const string ImportCountSettingOne = "import.countSettingOne";
    public const string ImportCountSettingMany = "import.countSettingMany";
    public const string ImportCountBookmarkOne = "import.countBookmarkOne";
    public const string ImportCountBookmarkMany = "import.countBookmarkMany";
    public const string ImportCountSchemeOne = "import.countSchemeOne";
    public const string ImportCountSchemeMany = "import.countSchemeMany";
    public const string ImportCountBandPlanOne = "import.countBandPlanOne";
    public const string ImportCountBandPlanMany = "import.countBandPlanMany";
    public const string ImportResultTitle = "import.resultTitle";
    public const string ImportExtraBandPlans = "import.extraBandPlans";
    public const string ImportExtraSchemes = "import.extraSchemes";
    public const string ImportExtraBoth = "import.extraBoth";
    public const string ImportDisplayExtra = "import.displayExtra";
    public const string ImportReportSkipped = "import.reportSkipped";
    public const string ImportReportDone = "import.reportDone";
    public const string ImportNotesOne = "import.notesOne";
    public const string ImportNotesMany = "import.notesMany";
    public const string ImportSkippedNotice = "import.skippedNotice";
    public const string ImportAllReady = "import.allReady";
    public const string ImportShowDetails = "import.showDetails";
    public const string SignalsShortcutOn = "signals.shortcutOn";
    public const string SignalsShortcutOff = "signals.shortcutOff";

    // The status bar's sentences.
    public const string StatusDefaultTip = "status.defaultTip";
    public const string StatusDefaultTipZoom = "status.defaultTipZoom";
    /// <summary>The zoom tip's body when the plain wheel zooms (the tip pack entry is the tune-mode wording).</summary>
    public const string TipZoomWheelZoom = "tips.zoomWheelZoom";
    public const string StatusSignalNone = "status.signalNone";
    public const string StatusSignal = "status.signal";
    public const string StatusSignalSnr = "status.signalSnr";
    public const string StatusCpuNone = "status.cpuNone";
    public const string StatusCpu = "status.cpu";
    public const string StatusSourceRate = "status.sourceRate";
    public const string StatusSourceRateStopped = "status.sourceRateStopped";
    public const string StatusSourceStopped = "status.sourceStopped";

    public const string BookmarksAllLists = "bookmarks.allLists";
    public const string SettingsBrowseFor = "settings.browseFor";
    public const string SettingsBrowseForFile = "settings.browseForFile";
    public const string DecodersToggleName = "decoders.toggleName";

    // The Start button's four states.
    public const string ToolbarStarting = "toolbar.starting";
    public const string ToolbarStop = "toolbar.stop";
    public const string ToolbarStopping = "toolbar.stopping";

    // The waterfall's screen-reader peer and the window's regions (5a P8).
    public const string ToolbarFrequency = "toolbar.frequency";
    public const string RegionsToolbar = "regions.toolbar";
    public const string RegionsWaterfall = "regions.waterfall";
    public const string RegionsStatus = "regions.status";
    public const string WaterfallA11yName = "waterfall.a11yName";
    public const string WaterfallA11yNameNoBand = "waterfall.a11yNameNoBand";
    public const string WaterfallA11yKeys = "waterfall.a11yKeys";
    public const string WaterfallA11yType = "waterfall.a11yType";
    public const string RegionsOutput = "regions.output";

    // Satellites (Phase 4c): the data banner and its notices.
    public const string SatellitesNoData = "satellites.noData";
    public const string SatellitesBanner = "satellites.banner";
    public const string SatellitesAgeToday = "satellites.age.today";
    public const string SatellitesAgeOne = "satellites.age.one";
    public const string SatellitesAgeMany = "satellites.age.many";
    public const string SatellitesStaleNotice = "satellites.stale.notice";
    public const string SatellitesStaleWarning = "satellites.stale.warning";
    public const string SatellitesClockWrong = "satellites.clockWrong";
    public const string SatellitesLocationNotNumber = "satellites.location.notNumber";
    public const string SatellitesLocationLatRange = "satellites.location.latRange";
    public const string SatellitesLocationLonRange = "satellites.location.lonRange";
    public const string SatellitesUpdateNote = "satellites.update.note";
    public const string SatellitesUpdateDone = "satellites.update.done";
    public const string SatellitesUpdateFresh = "satellites.update.fresh";
    public const string SatellitesUpdateTooSoon = "satellites.update.tooSoon";
    public const string SatellitesUpdateNoDate = "satellites.update.noDate";
    public const string SatellitesUpdateNoNetwork = "satellites.update.noNetwork";
    public const string SatellitesUpdateTimeout = "satellites.update.timeout";
    public const string SatellitesUpdateCertificate = "satellites.update.certificate";
    public const string SatellitesUpdateRefused = "satellites.update.refused";
    public const string SatellitesUpdateUnexpected = "satellites.update.unexpected";
    public const string SatellitesUpdateTooLarge = "satellites.update.tooLarge";
    public const string SatellitesUpdateNoUsable = "satellites.update.noUsable";
    public const string SatellitesUpdateSaveFailed = "satellites.update.saveFailed";

    /// <summary>
    /// Pack keys built at run time from a prefix and a code (never named by a constant), so the dead-key lint
    /// (<c>LocalisationLint.XamlKeysExist</c>) accepts them.
    /// </summary>
    public static readonly IReadOnlyList<string> DynamicPrefixes = ["accessKeys."]; // the Alt keys of the toolbar, named in MainWindow.xaml by their ids

    private static readonly Dictionary<string, string[]> TokenMap = new Dictionary<string, string[]>(StringComparer.Ordinal)
    {
        [DriverExplain] = ["device"],
        [SatellitesBanner] = ["date", "age"],
        [SatellitesAgeMany] = ["n"],
        [SatellitesUpdateDone] = ["n"],
        [SatellitesUpdateNoNetwork] = ["date"],
        [SatellitesUpdateTimeout] = ["date"],
        [SatellitesUpdateCertificate] = ["date"],
        [SatellitesUpdateRefused] = ["date"],
        [SatellitesUpdateUnexpected] = ["date"],
        [SatellitesUpdateTooLarge] = ["date"],
        [SatellitesUpdateNoUsable] = ["date"],
        [SatellitesUpdateSaveFailed] = ["date"],
        [RecordingsPlay] = ["name"],
        [RecordingsPlayInZeeSdr] = ["name"],
        [SettingsBrowseFor] = ["label"],
        [DecodersToggleName] = ["toggle", "title"],
        [StatusSignal] = ["level"],
        [StatusSignalSnr] = ["level", "snr"],
        [StatusCpu] = ["pct"],
        [StatusSourceRate] = ["source", "rate"],
        [StatusSourceRateStopped] = ["source", "rate"],
        [StatusSourceStopped] = ["source"],
        [WaterfallA11yName] = ["centre", "span"],
        [WaterfallA11yNameNoBand] = ["tuned"],
        [WizardSummaryPreset] = ["preset"],
        [StationListsChipHint] = ["list"],
        [StationLabelFromLists] = ["name"],
        [StationLabelFromStation] = ["name"],
        [StationLabelWithTip] = ["label", "tip"],
        [StationListsInYourList] = ["list", "name"],
        [StationListsDeleteConfirm] = ["bookmarks", "list"],
        [StationListsRenameTaken] = ["list"],
        [BookmarksCountMany] = ["n"],
        [BookmarksListsMany] = ["n"],
        [BookmarksImportAdded] = ["bookmarks", "lists"],
        [BookmarksImportSkippedMany] = ["n"],
        [BookmarksExportDone] = ["bookmarks", "file"],
        [BookmarksExportFailed] = ["file"],
        [BookmarksPaletteShowList] = ["list"],
        [BookmarksPaletteHideList] = ["list"],
        [FinderFallbackName] = ["freq"],
        [FinderFound] = ["n"],
        [GainValue] = ["db"],
        [SquelchValue] = ["db"],
        [FinderChecking] = ["freq"],
        [FinderSaved] = ["n"],
        [FinderSummary] = ["n", "named"],
        [RecorderStatus] = ["size", "time"],
        [RecorderEstimate] = ["size"],
        [RecordingsOpenFailed] = ["file"],
        [ConnectionsLanWarningTool] = ["port", "tool"],
        [ConnectionsCopied] = ["address"],
        [ConnectionsNetworkSink] = ["stream"],
        [ConnectionsConnectedFor] = ["peer", "time"],
        [ConnectionsBandwidth] = ["text"],
        [ConnectionsDataRate] = ["rate"],
        [ConnectionsDropped] = ["size"],
        [DecodersOffer] = ["title"],
        [DecodersOfferAsk] = ["title"],
        [DecodersPaletteOn] = ["title"],
        [DecodersPaletteOff] = ["title"],
        [VorRadial] = ["deg"],
        [VorQuality] = ["pct"],
        [ReceiversRemoveTitle] = ["name"],
        [ReceiversRemoveBody] = ["name", "what"],
        [ReceiversMute] = ["name"],
        [ReceiversUnmute] = ["name"],
        [ReceiversSelect] = ["name"],
        [DecodersOffForPreset] = ["title"],
        [DecodersPictureSaved] = ["file"],
        [DecodersPictureFailed] = ["folder"],
        [DecodersImageName] = ["title"],
        [AboutVersion] = ["commit", "version"],
        [AboutVersionDev] = ["version"],
        [AboutAbi] = ["engine", "renderer"],
        [ScannerPresetBand] = ["label", "range"],
        [RecordingsFolder] = ["folder"],
        [SignalsRow] = ["freq", "guess", "strength", "width"],
        [SignalsAnnounce] = ["freq", "guess", "strength", "width"],
        [SignalsAnnounceNamed] = ["freq", "guess", "name", "strength", "width"],
        [SignalsCount] = ["n"],
        [SignalsChipHint] = ["guess", "width"],
        [SignalsChipHintPlain] = ["width"],
        [SettingsHelpFor] = ["label"],
        [SettingsHelpForTip] = ["label"],
        [SettingsUnpinName] = ["label"],
        [SettingsPinName] = ["label"],
        [SettingsAdvancedIs] = ["label"],
        [SettingsNotShownNow] = ["label"],
        [SettingsCouldNotShow] = ["label"],
        [SettingsCouldNotShowIn] = ["label", "section"],
        [BookmarksDetailMode] = ["detail", "mode"],
        [BookmarksDetailList] = ["detail", "list"],
        [ListsNameOf] = ["n", "name"],
        [ListsColourOf] = ["name"],
        [ListsShowOn] = ["name"],
        [ListsDeleteName] = ["name"],
        [StarterListsAddName] = ["title"],
        [StarterListsChannels] = ["description", "n"],
        [ConnectionsProgramsOf] = ["title"],
        [ConnectionsCopyAddressOf] = ["title"],
        [ConnectionsDisconnectAllOf] = ["title"],
        [ConnectionsStep] = ["n", "step"],
        [FinderKeepName] = ["name"],
        [FinderNameFor] = ["freq"],
        [FinderDetailRds] = ["freq"],
        [RecordingsDetail] = ["kind", "parts"],
        [RecordingsPartsJoin] = ["a", "b"],
        [StartupErrorLogsIn] = ["dir", "reason"],
        [HelpCardName] = ["title"],
        [ToolbarFrequencyTip] = ["tip"],
        [ToolbarSearchTip] = ["tip"],
        [ToolbarStartTip] = ["tip"],
        [WaterfallSignalsTip] = ["tip"],
        [ReceiversItemName] = ["description", "name"],
        [ReceiversItemNameSelected] = ["description", "name", "selected"],
        [ImportCountItemOne] = ["n"],
        [ImportCountItemMany] = ["n"],
        [ImportCountSettingOne] = ["n"],
        [ImportCountSettingMany] = ["n"],
        [ImportCountBookmarkOne] = ["n"],
        [ImportCountBookmarkMany] = ["n"],
        [ImportCountSchemeOne] = ["n"],
        [ImportCountSchemeMany] = ["n"],
        [ImportCountBandPlanOne] = ["n"],
        [ImportCountBandPlanMany] = ["n"],
        [ImportResultTitle] = ["bookmarks", "extra", "settings"],
        [ImportExtraBandPlans] = ["bandPlans"],
        [ImportExtraSchemes] = ["schemes"],
        [ImportExtraBoth] = ["bandPlans", "schemes"],
        [ImportDisplayExtra] = ["schemes", "summary"],
        [ImportReportSkipped] = ["skipped"],
        [ImportNotesMany] = ["n"],
        [ImportSkippedNotice] = ["skipped"],
    };

    /// <summary>The <c>{tokens}</c> a text key's template uses (empty for plain text); callers and the pack must agree.</summary>
    public static IReadOnlySet<string> Tokens(string key) =>
        TokenMap.TryGetValue(key, out string[]? t) ? new HashSet<string>(t, StringComparer.Ordinal) : new HashSet<string>(StringComparer.Ordinal);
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
