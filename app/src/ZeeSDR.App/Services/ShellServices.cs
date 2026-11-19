// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Xaml;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Services;

/// <summary>Shows help next to an element: a setting's (the ⓘ button, F1 on a row) or a toolbar control's (F1 there).</summary>
public interface IHelpPresenter
{
    /// <summary>True while a help flyout is open.</summary>
    bool IsOpen { get; }

    /// <summary>Opens the help of <paramref name="setting"/> next to <paramref name="anchor"/>; a flyout already open is replaced.</summary>
    void Show(SettingViewModel setting, FrameworkElement anchor);

    /// <summary>Opens the toolbar help <paramref name="toolbarHelpId"/> (<see cref="ToolbarHelpIds"/>) next to <paramref name="anchor"/>.</summary>
    void ShowToolbar(string toolbarHelpId, FrameworkElement anchor);

    /// <summary>Closes the open flyout, if any.</summary>
    void Close();
}

/// <summary>Window-wide services that later phases plug in. UI thread only.</summary>
public static class ShellServices
{
    /// <summary>The help presenter, or null (set by the composition).</summary>
    public static IHelpPresenter? HelpPresenter { get; set; }

    /// <summary>The help pack the rows' tooltips and help buttons read (the embedded pack unless the composition sets another).</summary>
    public static HelpPack HelpPack { get; set; } = HelpPack.Embedded;
}
