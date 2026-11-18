// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Xaml;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Services;

/// <summary>Shows a setting's help next to an element (F1 on a setting row). Phase 1d provides it.</summary>
public interface IHelpPresenter
{
    void Show(SettingViewModel setting, FrameworkElement anchor);
}

/// <summary>Window-wide services that later phases plug in. UI thread only.</summary>
public static class ShellServices
{
    /// <summary>The help presenter, or null (Phase 1c has none; 1d sets it).</summary>
    public static IHelpPresenter? HelpPresenter { get; set; }
}
