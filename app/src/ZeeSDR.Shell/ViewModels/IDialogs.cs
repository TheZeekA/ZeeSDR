// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.ViewModels;

/// <summary>The dialogs the shell's view-models ask the app to show (through its dialog gate). UI thread.</summary>
public interface IDialogs
{
    /// <summary>
    /// The notice before pager messages are first shown (P4): true when the user chose "I understand", false for Cancel
    /// (or the app closing), null when it couldn't show because another window is open.
    /// </summary>
    Task<bool?> ShowPagerNoticeAsync();

    /// <summary>
    /// The notice before APRS positions and messages are first shown (Phase 4b Q8); the answers are those of
    /// <see cref="ShowPagerNoticeAsync"/>. A dialog host that has no APRS notice refuses (false), so APRS stays off.
    /// </summary>
    Task<bool?> ShowAprsNoticeAsync() => Task.FromResult<bool?>(false);

    /// <summary>
    /// Asks before removing receiver <paramref name="name"/> while <paramref name="usedBy"/> ("the recording", "the scan")
    /// uses it (3c receivers). True removes it.
    /// </summary>
    Task<bool> ConfirmRemoveReceiverAsync(string name, string usedBy);
}
