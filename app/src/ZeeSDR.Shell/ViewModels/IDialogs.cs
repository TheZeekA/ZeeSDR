// SPDX-License-Identifier: GPL-3.0-or-later
namespace ZeeSDR.Shell.ViewModels;

/// <summary>The dialogs the shell's view-models ask the app to show (through its dialog gate). UI thread.</summary>
public interface IDialogs
{
    /// <summary>
    /// The notice before pager messages are first shown (P4): true when the user chose "I understand"; false for
    /// Cancel, or when the dialog couldn't show (the app closing, another dialog open).
    /// </summary>
    Task<bool> ShowPagerNoticeAsync();
}
