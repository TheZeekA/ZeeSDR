// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Automation.Peers;
using Microsoft.UI.Xaml.Controls;

namespace ZeeSDR.App.Services;

/// <summary>
/// Tells a screen reader something the screen doesn't show (Phase 5a): the sentence is raised as a UI Automation
/// notification event (what Narrator reads) from a hidden text, and is also kept as that text's name, so a UI test can
/// read the last announcement even where it cannot listen for the event. UI thread only.
/// </summary>
public sealed class Announcer
{
    /// <summary>The kind of a notification's id, so a listener can tell these from others.</summary>
    public const string ActivityId = "zeesdr-announce";

    private readonly TextBlock host;

    public Announcer(TextBlock host)
    {
        this.host = host ?? throw new ArgumentNullException(nameof(host));
    }

    /// <summary>The last sentence announced (empty before the first).</summary>
    public string Last => host.Text;

    public void Announce(string text)
    {
        if (string.IsNullOrWhiteSpace(text) || UiLifetime.IsClosed)
        {
            return;
        }

        host.Text = text;
        AutomationProperties.SetName(host, text);
        FrameworkElementAutomationPeer.CreatePeerForElement(host)?.RaiseNotificationEvent(AutomationNotificationKind.ActionCompleted,
            AutomationNotificationProcessing.ImportantMostRecent, text, ActivityId);
    }
}
