// SPDX-License-Identifier: GPL-3.0-or-later
using ZeeSDR.Shell.Help;

namespace ZeeSDR.App.Views;

/// <summary>
/// The note shown before every "Update satellite data" (Phase 4c Task 6): the exact network sentence, then Update or Cancel
/// (Cancel is the default, for Enter and Escape, and sends nothing).
/// </summary>
public sealed class SatelliteUpdateNoteDialog(HelpPack help) : DecoderNoticeDialog(help,
    (HelpKeys.SatellitesUpdateDialogTitle, HelpKeys.SatellitesUpdateNote, HelpKeys.SatellitesUpdateConfirm, HelpKeys.SatellitesUpdateCancel),
    (AutomationIds.SatelliteUpdateDialog, AutomationIds.SatelliteUpdateNoteText, AutomationIds.SatelliteUpdateAccept, AutomationIds.SatelliteUpdateCancel));
