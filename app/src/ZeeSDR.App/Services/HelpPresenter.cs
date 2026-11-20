// SPDX-License-Identifier: GPL-3.0-or-later
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using ZeeSDR.App.Controls;
using ZeeSDR.Shell.Help;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App.Services;

/// <summary>
/// Opens one help flyout at a time (plan P3): a <see cref="HelpCard"/> to the right of its anchor, or wherever it fits
/// when there is no room there. A second <see cref="Show"/> replaces the first. Help sends nothing to the engine or
/// <c>shell.json</c>: a "Related" link only reveals a row (or focuses the mode picker). UI thread only.
/// </summary>
public sealed class HelpPresenter : IHelpPresenter
{
    /// <summary>The setting the toolbar's mode picker stands for (it has no row and no toolbar help id, R20).</summary>
    public static readonly SettingId ModeId = new("Radio", "mode");

    private const double CardWidth = 360;
    private const double CardMargin = 24;

    private readonly HelpPack pack;
    private readonly SettingsPanelViewModel panel;
    private readonly SettingsCatalog catalog;
    private Flyout? open;

    public HelpPresenter(HelpPack pack, SettingsPanelViewModel panel, SettingsCatalog catalog)
    {
        this.pack = pack ?? throw new ArgumentNullException(nameof(pack));
        this.panel = panel ?? throw new ArgumentNullException(nameof(panel));
        this.catalog = catalog ?? throw new ArgumentNullException(nameof(catalog));
    }

    /// <summary>Moves focus to the toolbar's mode picker (the "Mode" link; set by the window).</summary>
    public Action? FocusModePicker { get; set; }

    /// <summary>Where problems go (a flyout that can't open).</summary>
    public Action<string>? Log { get; set; }

    public bool IsOpen { get; private set; }

    /// <summary>The open card, or null (the self-test reads its text).</summary>
    public HelpCard? Card { get; private set; }

    /// <summary>How many flyouts have opened (the self-test counts them).</summary>
    public int OpenedCount { get; private set; }

    /// <summary>The toolbar control a help id belongs to, as the card's title.</summary>
    public static string ToolbarTitle(string id) => id switch
    {
        ToolbarHelpIds.Start => "Start and Stop",
        ToolbarHelpIds.Source => "Source",
        ToolbarHelpIds.Frequency => "Frequency",
        ToolbarHelpIds.Preset => "What are you listening to?",
        ToolbarHelpIds.Tier => "Simple and Advanced",
        ToolbarHelpIds.Search => "Search",
        _ => id,
    };

    public void Show(SettingViewModel setting, FrameworkElement anchor)
    {
        ArgumentNullException.ThrowIfNull(setting);
        SettingDescriptor d = setting.Descriptor;
        Open(anchor, card => card.Fill(d.Label, HelpResolver.Resolve(d, pack), d.Type == SettingType.Enum ? d.Options : [], Links(d), HelpIllustrations.For(d.Id)));
    }

    public void ShowToolbar(string toolbarHelpId, FrameworkElement anchor)
    {
        ArgumentNullException.ThrowIfNull(toolbarHelpId);
        SettingHelp help;
        try
        {
            help = pack.Toolbar(toolbarHelpId);
        }
        catch (KeyNotFoundException)
        {
            Log?.Invoke($"help: no toolbar help for '{toolbarHelpId}'");
            return;
        }

        Open(anchor, card => card.Fill(ToolbarTitle(toolbarHelpId), help, [], [], null));
    }

    public void Close()
    {
        Flyout? f = open;
        if (f is not null && !UiLifetime.IsClosed)
        {
            f.Hide();
        }
    }

    /// <summary>
    /// The related keys the user can reach (R23): a shown row is revealed; an advanced row hidden by Simple goes through
    /// the panel's "Pin to Simple / Show Advanced" offer; <c>Radio/mode</c> focuses the toolbar's mode picker. A key with
    /// no row, or a row its owner hides, is left out.
    /// </summary>
    private List<HelpLink> Links(SettingDescriptor d)
    {
        var links = new List<HelpLink>();
        foreach (string key in d.Related.Distinct(StringComparer.Ordinal))
        {
            var id = new SettingId(d.Id.Owner, key);
            if (id == d.Id)
            {
                continue;
            }

            if (id == ModeId)
            {
                if (FocusModePicker is { } focus)
                {
                    string label = catalog.TryGet(id, out SettingDescriptor mode) ? mode.Label : Localization.S.Text(HelpKeys.ToolbarMode);
                    links.Add(new HelpLink(key, label, focus));
                }

                continue;
            }

            if (panel.Find(id) is not { } row || !row.Descriptor.Visible)
            {
                continue;
            }

            links.Add(row.IsShown
                ? new HelpLink(key, row.Label, () => panel.Reveal(id))
                : new HelpLink(key, row.Label, () => panel.RevealAdvanced(id)));
        }

        return links;
    }

    private void Open(FrameworkElement anchor, Action<HelpCard> fill)
    {
        ArgumentNullException.ThrowIfNull(anchor);
        if (UiLifetime.IsClosed)
        {
            return;
        }

        if (anchor.XamlRoot is null || !anchor.IsLoaded)
        {
            Log?.Invoke("help: the flyout's anchor is not on screen");
            return;
        }

        Close(); // one flyout at a time: a second Show replaces the first
        IsOpen = false; // the replaced flyout's Closed comes later and no longer owns the state

        var card = new HelpCard();
        fill(card);
        var flyout = new Flyout
        {
            Content = card,
            Placement = FitsRight(anchor) ? FlyoutPlacementMode.RightEdgeAlignedTop : FlyoutPlacementMode.Auto,
            ShouldConstrainToRootBounds = true,
        };
        HelpLink? chosen = null;
        card.LinkChosen += link =>
        {
            if (UiLifetime.IsClosed)
            {
                return;
            }

            // The link runs once the flyout has closed and handed the focus back, so the focus the link moves (a
            // revealed row, the mode picker) isn't taken back by the closing flyout.
            chosen = link;
            flyout.Hide();
        };
        flyout.Opened += (_, _) =>
        {
            if (UiLifetime.IsClosed || !ReferenceEquals(open, flyout))
            {
                return;
            }

            IsOpen = true;
            OpenedCount++;
        };
        flyout.Closed += (_, _) =>
        {
            if (ReferenceEquals(open, flyout))
            {
                open = null;
                Card = null;
                IsOpen = false;
            }

            if (chosen is { } go)
            {
                chosen = null;
                RunAfterClose(anchor, go);
            }
        };

        open = flyout;
        Card = card;
        try
        {
            flyout.ShowAt(anchor);
        }
        catch (Exception e) when (e is ArgumentException or InvalidOperationException or System.Runtime.InteropServices.COMException)
        {
            open = null;
            Card = null;
            IsOpen = false;
            Log?.Invoke("help: the flyout couldn't open: " + e.Message);
        }
    }

    /// <summary>Runs a chosen link at low priority, after the closed flyout has given the focus back.</summary>
    private static void RunAfterClose(FrameworkElement anchor, HelpLink link)
    {
        void Go()
        {
            if (!UiLifetime.IsClosed)
            {
                link.Go();
            }
        }

        if (anchor.DispatcherQueue?.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low, Go) != true)
        {
            Go();
        }
    }

    /// <summary>True when the card fits right of <paramref name="anchor"/> inside the window.</summary>
    private static bool FitsRight(FrameworkElement anchor)
    {
        if (anchor.XamlRoot?.Content is not FrameworkElement root || root.ActualWidth <= 0)
        {
            return false;
        }

        double right = anchor.TransformToVisual(root).TransformPoint(new Windows.Foundation.Point(anchor.ActualWidth, 0)).X;
        return right + CardWidth + CardMargin <= root.ActualWidth;
    }
}
