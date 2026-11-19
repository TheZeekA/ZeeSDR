// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Onboarding;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Services;

/// <summary>
/// Shows the <see cref="TipScheduler"/>'s TeachingTips in the window's one <c>TeachingTip</c> (plan P4). It resolves a
/// tip's target to an element: the waterfall, the mode picker, a settings row (only when it is shown, realised, laid out
/// and inside the open side panel) or the side-panel toggle. A target it can't resolve goes back to the scheduler
/// (<see cref="TipScheduler.TargetUnavailable"/>), which asks again at the side-panel toggle with the "In the settings
/// panel: " prefix. It tells the scheduler when a tip showed and closed, and what blocks tips
/// (<see cref="IsBlocked"/>). UI thread only; every callback returns at once once the window has closed.
/// </summary>
public sealed class OnboardingHost : IDisposable
{
    private const string RowPrefix = "row:";
    private const string GainModeKey = "gainMode";

    private readonly MainWindow w;
    private readonly TipScheduler tips;
    private readonly HelpPack help;
    private readonly TeachingTip tip;
    private TipRequest? current;
    private bool disposed;

    public OnboardingHost(MainWindow w, TipScheduler tips, HelpPack help)
    {
        this.w = w ?? throw new ArgumentNullException(nameof(w));
        this.tips = tips ?? throw new ArgumentNullException(nameof(tips));
        this.help = help ?? throw new ArgumentNullException(nameof(help));
        tip = w.TeachingTipControl;
        tip.Closed += OnTipClosed;
        tips.ShowRequested += OnShowRequested;
        tips.IsBlocked = IsBlocked;
    }

    /// <summary>True while the first-run wizard is open (set by the window, Task 16).</summary>
    public Func<bool> WizardOpen { get; set; } = () => false;

    /// <summary>The tip showing now, or null.</summary>
    public TipRequest? Current => current;

    /// <summary>The element the open tip points at, or null.</summary>
    public FrameworkElement? CurrentTarget => current is null ? null : tip.Target;

    /// <summary>True while a tip is showing.</summary>
    public bool IsOpen => current is not null && !UiLifetime.IsClosed && tip.IsOpen;

    /// <summary>The open tip's text (its subtitle), or null.</summary>
    public string? CurrentText => current is null ? null : tip.Subtitle;

    /// <summary>True while something else is in front: the palette, a dialog, the wizard or a help flyout. Tips wait then.</summary>
    public bool IsBlocked() =>
        disposed || UiLifetime.IsClosed || w.Composition.Palette.IsOpen || DialogGate.IsOpen || WizardOpen() || w.Composition.HelpPresenter.IsOpen;

    /// <summary>Closes the open tip (as "Got it" does).</summary>
    public void Close()
    {
        if (current is not { } r || disposed || UiLifetime.IsClosed)
        {
            return;
        }

        // The scheduler hears of it now: a tip that never got on screen raises no Closed when IsOpen goes false.
        current = null;
        tip.IsOpen = false;
        tips.Closed(r.Id);
    }

    /// <summary>
    /// For the self-test's <c>close-with-pending-tip</c>: leaves tip work due as the window closes. A queued request
    /// that opens the tip, and a 50 ms timer that touches it. Both must find the window closed and leave it alone.
    /// </summary>
    internal void QueueUiWorkForCloseTest(DispatcherQueue dq)
    {
        FrameworkElement target = w.WaterfallView;
        TipText text = help.Tip(TipIds.Tune);
        dq.TryEnqueue(DispatcherQueuePriority.Low, () =>
        {
            if (UiLifetime.IsClosed)
            {
                return;
            }

            tip.Target = target;
            tip.Title = text.Title;
            tip.Subtitle = text.Text;
            tip.IsOpen = true;
        });

        DispatcherQueueTimer timer = dq.CreateTimer();
        timer.Interval = TimeSpan.FromMilliseconds(50);
        timer.IsRepeating = false;
        timer.Tick += (t, _) =>
        {
            t.Stop();
            if (UiLifetime.IsClosed)
            {
                return;
            }

            tip.Subtitle = text.Text;
        };
        timer.Start();
    }

    public void Dispose()
    {
        if (disposed)
        {
            return;
        }

        disposed = true;
        tips.ShowRequested -= OnShowRequested;
        tips.IsBlocked = () => true;
        tip.Closed -= OnTipClosed;
        current = null;
        if (!UiLifetime.IsClosed)
        {
            tip.IsOpen = false;
        }
    }

    private void OnShowRequested(TipRequest r)
    {
        if (disposed || UiLifetime.IsClosed)
        {
            return;
        }

        if (Resolve(r.Target) is not { } target)
        {
            w.Composition.Log.Info($"tip {r.Id}: its target {r.Target} isn't shown{(r.Fallback ? "" : "; falling back")}");
            current = r; // the scheduler counts it open until it falls back or closes
            tips.TargetUnavailable(r.Id);
            if (ReferenceEquals(current, r))
            {
                current = null;
            }

            return;
        }

        current = r;

        // The waterfall fills most of the window: a tip beside it would sit over the side panel, so it points at its middle.
        tip.PreferredPlacement = ReferenceEquals(target, w.WaterfallView) ? TeachingTipPlacementMode.Center : TeachingTipPlacementMode.Auto;
        tip.Target = target;
        tip.Title = r.Text.Title;
        tip.Subtitle = r.Text.Text;
        tip.IsOpen = true;
        w.Composition.Log.Info($"tip {r.Id} shown at {r.Target}");
        tips.Shown(r.Id);
    }

    private void OnTipClosed(TeachingTip sender, TeachingTipClosedEventArgs args)
    {
        if (disposed || UiLifetime.IsClosed || current is not { } r)
        {
            return;
        }

        current = null;
        tips.Closed(r.Id);
    }

    /// <summary>The element a tip target names, or null when it isn't shown (a hidden or unrealised row, a closed panel).</summary>
    private FrameworkElement? Resolve(string target)
    {
        FrameworkElement? e = target switch
        {
            TipTargets.Waterfall => w.WaterfallView,
            TipTargets.ModePicker => w.ToolbarModePicker,
            TipTargets.SidePanelToggle => w.SidePanelToggleButton,
            _ when target.StartsWith(RowPrefix, StringComparison.Ordinal) => Row(target[RowPrefix.Length..]),
            _ => null,
        };
        return e is { Visibility: Visibility.Visible, ActualWidth: > 0, ActualHeight: > 0 } && e.IsLoaded ? e : null;
    }

    /// <summary>
    /// A settings row: <c>owner/key</c>, or <c>gainMode</c> for the selected source's gain mode. Only a row that is shown
    /// (tier, visibility, its section open) and realised inside the open side panel's visible area.
    /// </summary>
    private Controls.SettingRow? Row(string which)
    {
        SettingId id;
        if (which == GainModeKey)
        {
            if (w.Main.SelectedSource is not { } src)
            {
                return null;
            }

            id = new SettingId("source." + src, GainModeKey);
        }
        else
        {
            int slash = which.IndexOf('/', StringComparison.Ordinal);
            if (slash <= 0 || slash == which.Length - 1)
            {
                return null;
            }

            id = new SettingId(which[..slash], which[(slash + 1)..]);
        }

        if (!w.Composition.Store.Current.SidePanelOpen || w.Composition.Panel.Find(id) is not { IsShown: true } vm)
        {
            return null;
        }

        SectionViewModel? section = w.Composition.Panel.Sections.FirstOrDefault(s => s.Groups.Any(g => g.Settings.Contains(vm)));
        if (section is not { IsShown: true, IsExpanded: true })
        {
            return null;
        }

        Views.SidePanel panel = w.SidePanelView;
        if (panel.RowOf(vm) is not { } row || row.ActualHeight <= 0 || panel.ActualHeight <= 0)
        {
            return null;
        }

        // Inside the panel's visible area: a row scrolled out of view is no target.
        Windows.Foundation.Rect b = row.TransformToVisual(panel).TransformBounds(new Windows.Foundation.Rect(0, 0, row.ActualWidth, row.ActualHeight));
        return b.Bottom > 0 && b.Top < panel.ActualHeight ? row : null;
    }
}
