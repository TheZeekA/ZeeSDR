// SPDX-License-Identifier: GPL-3.0-or-later
using System.Collections.Specialized;
using System.ComponentModel;
using ZeeSDR.App.Services;
using ZeeSDR.App.Views;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.ViewModels;

namespace ZeeSDR.App;

/// <summary>
/// The Satellites section's window parts (Phase 4c Task 7): the section in the side panel, the network-note dialog before an
/// update, and the rule that nothing runs (no timer, no engine call) unless the section is open, the side panel is open and the
/// window is not closing.
/// </summary>
public sealed partial class MainWindow
{
    private SectionViewModel? satellitesSection;

    private void WireSatellites()
    {
        SatellitesViewModel s = Composition.Satellites;
        s.ConfirmUpdate = ConfirmSatelliteUpdateAsync;
        SidePanel.SatellitesContent = new SatellitesSection(s);
        Composition.Panel.Sections.CollectionChanged += OnSectionsChanged;
        HookSatellitesSection();
        UpdateSatellitesVisible();
    }

    private void OnSectionsChanged(object? sender, NotifyCollectionChangedEventArgs e)
    {
        if (!UiLifetime.IsClosed)
        {
            HookSatellitesSection();
            UpdateSatellitesVisible();
        }
    }

    private void HookSatellitesSection()
    {
        SectionViewModel? now = Composition.Panel.Sections.FirstOrDefault(x => x.Id == SectionIds.Satellites);
        if (ReferenceEquals(now, satellitesSection))
        {
            return;
        }

        if (satellitesSection is not null)
        {
            satellitesSection.PropertyChanged -= OnSatellitesSectionChanged;
        }

        satellitesSection = now;
        if (now is not null)
        {
            now.PropertyChanged += OnSatellitesSectionChanged;
        }
    }

    private void OnSatellitesSectionChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (!UiLifetime.IsClosed)
        {
            UpdateSatellitesVisible();
        }
    }

    /// <summary>Tells the Satellites view-model whether its section can be seen now (open section, open panel, window not closing).</summary>
    private void UpdateSatellitesVisible()
    {
        bool visible = !closing && !UiLifetime.IsClosed && satellitesSection is { IsExpanded: true, IsShown: true } && Composition.Store.Current.SidePanelOpen;
        Composition.Satellites.SetSectionVisible(visible);
    }

    private async Task<bool> ConfirmSatelliteUpdateAsync(string _)
    {
        // The dialog shows the help pack's exact network note (the same text the view-model passes in).
        var dialog = new SatelliteUpdateNoteDialog(Composition.HelpPack);
        return await ShowNoticeAsync(dialog).ConfigureAwait(true) == true;
    }
}
