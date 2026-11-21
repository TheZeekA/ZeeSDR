// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Xaml.Automation.Peers;
using ZeeSDR.App.Controls;
using ZeeSDR.Shell.Help;

namespace ZeeSDR.App.Accessibility;

/// <summary>
/// What a screen reader says for the waterfall (5a P8): a custom control called "waterfall" whose name carries the
/// frequencies on show (the band's middle and width), whose help text lists its keys, and whose item status says how many
/// signals the finder has found while it is on. The pixels are drawn by the renderer; this is all a screen reader gets.
/// </summary>
public sealed class WaterfallAutomationPeer : FrameworkElementAutomationPeer
{
    private readonly WaterfallView view;

    public WaterfallAutomationPeer(WaterfallView owner)
        : base(owner)
    {
        view = owner;
    }

    protected override string GetClassNameCore() => nameof(WaterfallView);

    protected override AutomationControlType GetAutomationControlTypeCore() => AutomationControlType.Custom;

    protected override string GetLocalizedControlTypeCore() => Localization.S.Text(HelpKeys.WaterfallA11yType);

    protected override string GetNameCore() => view.AccessibleName();

    protected override string GetHelpTextCore() => Localization.S.Text(HelpKeys.WaterfallA11yKeys);

    protected override string GetItemStatusCore() => view.AccessibleStatus();

    protected override bool IsKeyboardFocusableCore() => true;
}
