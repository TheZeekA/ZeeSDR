// SPDX-License-Identifier: GPL-3.0-or-later
using System.Text.Json;
using Microsoft.Extensions.Time.Testing;
using ZeeSDR.Shell.Engine;
using ZeeSDR.Shell.Settings;
using ZeeSDR.Shell.Storage;
using ZeeSDR.Shell.Tests.Fakes;
using ZeeSDR.Shell.ViewModels;
using ZeeSDR.Tests.Shared;

namespace ZeeSDR.Shell.Tests;

[TestClass]
public class SettingsPanelViewModelTests
{
    private static readonly TimeSpan Wait = Bounded.Io;
    private static readonly string[] SourceGroups = ["", "Device", "Gain"]; // core iq.* first (group "Source", untitled in the Source section), then RTL-SDR's

    private static bool IsCoreIq(SettingId id) => id.Owner == "core" && id.Key.StartsWith("iq.", StringComparison.Ordinal);
    private static readonly string[] NrLevels = ["Off", "Light", "Medium", "Strong", "Custom"];
    private static readonly string[] NrOnlyLevel = ["noiseReduction"];
    private static readonly string[] NrDetail = ["noiseReduction", "hissReduction", "staticBlanker", "trebleCutEnabled", "hissCutDb", "clicksPerSec"];
    private static readonly string[] RadioGroups = ["", "Reduce hiss & static", "Squelch", "Audio", "Noise reduction", "Demodulator", "Signal"];

    public TestContext TestContext { get; set; } = null!;

    /// <summary>
    /// A panel over the fixture: catalog loaded, a store that is never loaded (so it never touches the disk), the real
    /// backends. <paramref name="store"/> is new unless one is passed in (a "restart" with the same store).
    /// </summary>
    internal static SettingsPanelViewModel NewPanel(FakeEngine engine, SettingsCatalog catalog, SettingsSync sync, QueueDispatcher ui,
        FakeTimeProvider time, out AppSettingsStore store, AppSettingsStore? existing = null, Action? applyToWaterfall = null)
    {
        store = existing ?? new AppSettingsStore(new AppPaths(TestPaths.NewTempDir("panel")), ui, time, _ => { });
        var app = new AppDisplayBackend(store, catalog, applyToWaterfall ?? (() => { }));
        return new SettingsPanelViewModel(catalog, sync, store, engine, new EngineSettingBackend(engine), app,
            new SettingViewModelTests.FakePicker(), ui, time);
    }

    private sealed class Rig : IDisposable
    {
        public Rig(TestContext tc, bool withDisplay = false)
        {
            Engine = new FakeEngine(Time);
            Sync = new SettingsSync(Engine, Catalog);
            Bounded.RunAsync(async () => { await Sync.LoadAllAsync().ConfigureAwait(false); return 0; }, Wait, "load", tc.CancellationToken)
                .GetAwaiter().GetResult();
            if (withDisplay)
            {
                LoadDisplay(DisplayPrefs.Default);
            }

            Engine.ClearCalls();
            Panel = NewPanel(Engine, Catalog, Sync, Ui, Time, out AppSettingsStore store, applyToWaterfall: () => Applied++);
            Store = store;
        }

        public FakeTimeProvider Time { get; } = new(new DateTimeOffset(2026, 11, 17, 8, 0, 0, TimeSpan.Zero));

        public QueueDispatcher Ui { get; } = new();

        public FakeEngine Engine { get; }

        public SettingsCatalog Catalog { get; } = new();

        public SettingsSync Sync { get; }

        public SettingsPanelViewModel Panel { get; private set; }

        public AppSettingsStore Store { get; }

        public int Applied { get; private set; }

        public void LoadDisplay(DisplayPrefs prefs)
        {
            (IReadOnlyList<SettingDescriptor> s, IReadOnlyDictionary<string, JsonElement> v) = AppDisplaySchema.Build(["Aurora", "Classic"], ["General"], prefs);
            Catalog.ReplaceOwner(AppDisplaySchema.Owner, s, v);
        }

        public SettingsPanelViewModel Restart()
        {
            Panel.Dispose();
            Panel = NewPanel(Engine, Catalog, Sync, Ui, Time, out _, Store);
            return Panel;
        }

        public void Dispose()
        {
            Panel.Dispose();
            Store.Dispose();
            Sync.Dispose();
        }
    }

    private static IEnumerable<SettingViewModel> Rows(SettingsPanelViewModel p) =>
        p.Sections.SelectMany(s => s.Groups).SelectMany(g => g.Settings);

    private static IEnumerable<SettingViewModel> ShownRows(SettingsPanelViewModel p) =>
        p.Sections.Where(s => s.IsShown).SelectMany(s => s.Groups).Where(g => g.IsShown).SelectMany(g => g.Settings).Where(r => r.IsShown);

    private static SectionViewModel Section(SettingsPanelViewModel p, string id) => p.Sections.Single(s => s.Id == id);

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SimpleShowsOnlySimpleSections()
    {
        using var rig = new Rig(TestContext);
        SettingsPanelViewModel p = rig.Panel;
        p.SelectedSource = "File";
        Assert.AreEqual(Tier.Simple, p.Tier, "the tier follows core/ui.tier");

        // Bookmarks and the Recorder hold lists (the bookmarks, the recordings), so they show in Simple too.
        Assert.IsTrue(Section(p, SectionIds.Recorder).IsShown);
        Assert.IsFalse(Section(p, SectionIds.Recorder).Groups.Any(g => g.IsShown), "the recorder's settings are all advanced");
        string[] shownSections = p.Sections.Where(s => s.IsShown && !SectionIds.AlwaysShown(s.Id)).Select(s => s.Id).ToArray();
        CollectionAssert.AreEquivalent(new[] { SectionIds.Radio, SectionIds.Source, SectionIds.Audio }, shownSections);
        Assert.IsFalse(Section(p, SectionIds.General).IsShown, "General holds only advanced settings");
        Assert.IsFalse(Section(p, SectionIds.Display).IsShown, "nothing in Display until app.display is loaded");

        SettingViewModel[] shown = ShownRows(p).ToArray();
        Assert.IsNotEmpty(shown);
        foreach (SettingViewModel r in shown)
        {
            Assert.AreEqual(Tier.Simple, r.Descriptor.Tier, $"{r.Id} is advanced but shown in Simple");
            Assert.IsTrue(r.Descriptor.Visible, $"{r.Id} is engine-invisible but shown");
        }

        CollectionAssert.Contains(shown.Select(r => r.Id).ToArray(), new SettingId("source.File", "path"));
        Assert.IsNull(p.Find(new SettingId("Radio", "mode")), "the toolbar owns the mode");
        Assert.IsNull(p.Find(new SettingId("core", "ui.tier")));
        Assert.IsNull(p.Find(new SettingId("source.RTL-SDR", "gainMode")), "only the selected source");

        // Every shown section has a shown group with a shown row; a hidden one has none.
        foreach (SectionViewModel s in p.Sections.Where(s => !SectionIds.AlwaysShown(s.Id)))
        {
            Assert.AreEqual(s.Groups.Any(g => g.IsShown && g.Settings.Any(r => r.IsShown)), s.IsShown, s.Id);
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void AdvancedShowsMore()
    {
        using var rig = new Rig(TestContext, withDisplay: true);
        SettingsPanelViewModel p = rig.Panel;
        p.SelectedSource = "RTL-SDR";
        int simple = ShownRows(p).Count();
        SettingViewModel fft = p.Find(new SettingId("core", "fft.size"))!;
        Assert.IsNotNull(fft);
        Assert.IsFalse(fft.IsShown);

        p.Tier = Tier.Advanced;

        Assert.IsGreaterThan(simple, ShownRows(p).Count());
        Assert.IsTrue(fft.IsShown);
        Assert.IsTrue(Section(p, SectionIds.General).IsShown);
        Assert.IsTrue(ShownRows(p).Any(r => r.Id == fft.Id));

        p.Tier = Tier.Simple;
        Assert.AreEqual(simple, ShownRows(p).Count());
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void VisibilityFlipTogglesRowInPlace()
    {
        using var rig = new Rig(TestContext);
        SettingsPanelViewModel p = rig.Panel;
        p.SelectedSource = "RTL-SDR";
        SettingViewModel gain = p.Find(new SettingId("source.RTL-SDR", "gain"))!;
        Assert.IsNotNull(gain);
        Assert.IsFalse(gain.IsShown, "gain is engine-invisible while the gain mode is auto");
        SectionViewModel source = Section(p, SectionIds.Source);
        SettingGroupViewModel group = source.Groups.Single(g => g.Settings.Contains(gain));
        int collectionChanges = 0;
        group.Settings.CollectionChanged += (_, _) => collectionChanges++;
        source.Groups.CollectionChanged += (_, _) => collectionChanges++;
        p.Sections.CollectionChanged += (_, _) => collectionChanges++;

        rig.Engine.Emit(new EngineEvent(EngineEventType.VisibilityChanged, "source.RTL-SDR", "{\"visible\":{\"gain\":true}}"));

        Assert.AreSame(gain, p.Find(gain.Id));
        Assert.IsTrue(gain.IsShown);
        Assert.AreEqual(0, collectionChanges, "a visibility flip changes no collection");

        rig.Engine.Emit(new EngineEvent(EngineEventType.VisibilityChanged, "source.RTL-SDR", "{\"visible\":{\"gain\":false}}"));
        Assert.AreSame(gain, p.Find(gain.Id));
        Assert.IsFalse(gain.IsShown);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ValuesAndTelemetryUpdateInPlace()
    {
        using var rig = new Rig(TestContext);
        SettingsPanelViewModel p = rig.Panel;
        SettingViewModel volume = p.Find(new SettingId("Radio", "volume"))!;
        SettingViewModel squelchOpen = p.Find(new SettingId("Radio", "squelchOpen"))!;
        int changes = 0;
        foreach (SectionViewModel s in p.Sections)
        {
            s.Groups.CollectionChanged += (_, _) => changes++;
            foreach (SettingGroupViewModel g in s.Groups)
            {
                g.Settings.CollectionChanged += (_, _) => changes++;
            }
        }

        rig.Engine.Emit(new EngineEvent(EngineEventType.SettingChanged, "Radio", "{\"key\":\"volume\",\"value\":0.5}"));
        rig.Engine.Emit(new EngineEvent(EngineEventType.Telemetry, "Radio", "{\"key\":\"squelchOpen\",\"value\":true}"));

        Assert.AreEqual(50, volume.NumberValue);
        Assert.AreEqual("On", squelchOpen.ValueText);
        Assert.AreSame(volume, p.Find(volume.Id));
        Assert.AreEqual(0, changes);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void CatalogEchoNeverResends()
    {
        using var rig = new Rig(TestContext);
        SettingsPanelViewModel p = rig.Panel;
        SettingViewModel volume = p.Find(new SettingId("Radio", "volume"))!;

        volume.NumberValue = 40; // the fake echoes SETTING_CHANGED through sync → catalog → panel
        Assert.AreEqual(0.4, rig.Catalog.ValueOf(volume.Id).GetDouble());
        rig.Time.Advance(TimeSpan.FromMilliseconds(400));
        rig.Ui.RunAll();
        rig.Engine.Emit(new EngineEvent(EngineEventType.SettingChanged, "Radio", "{\"key\":\"volume\",\"value\":0.4}"));
        rig.Engine.Emit(new EngineEvent(EngineEventType.SettingChanged, "Radio", "{\"key\":\"volume\",\"value\":0.6}"));

        Assert.AreEqual(60, volume.NumberValue);
        Assert.AreEqual(1, rig.Engine.CountCalls("SetValueCoalesced"), "only the local edit sends");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void PinShowsAdvancedRowInSimple()
    {
        using var rig = new Rig(TestContext);
        SettingsPanelViewModel p = rig.Panel;
        p.Tier = Tier.Advanced;
        SettingViewModel stereo = p.Find(new SettingId("Radio", "stereo"))!;
        Assert.IsTrue(stereo.CanPin);
        Assert.IsFalse(stereo.IsPinned);

        stereo.TogglePinCommand.Execute(null);
        Assert.IsTrue(stereo.IsPinned);
        Assert.IsTrue(rig.Store.IsPinned(stereo.Id));

        p.Tier = Tier.Simple;
        Assert.IsTrue(stereo.IsShown, "a pinned advanced row shows in Simple");
        SettingViewModel rds = p.Find(new SettingId("Radio", "rds"))!;
        Assert.IsFalse(rds.IsShown, "an unpinned advanced row stays hidden");

        SettingsPanelViewModel again = rig.Restart();
        again.Tier = Tier.Simple;
        SettingViewModel stereo2 = again.Find(stereo.Id)!;
        Assert.IsTrue(stereo2.IsPinned);
        Assert.IsTrue(stereo2.IsShown, "the pin survives a restart with the same store");

        // A simple-tier setting can't be pinned, even if something asks the panel.
        SettingViewModel volume = again.Find(new SettingId("Radio", "volume"))!;
        volume.TogglePinCommand.Execute(null);
        Assert.IsFalse(rig.Store.IsPinned(volume.Id));

        // Unpinning hides it again.
        stereo2.TogglePinCommand.Execute(null);
        Assert.IsFalse(stereo2.IsPinned);
        Assert.IsFalse(stereo2.IsShown);
        Assert.IsFalse(rig.Store.IsPinned(stereo.Id));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SourceSwitchSwapsSourceRows()
    {
        using var rig = new Rig(TestContext);
        SettingsPanelViewModel p = rig.Panel;
        p.SelectedSource = "File";
        SectionViewModel source = Section(p, SectionIds.Source);
        Assert.IsNotNull(p.Find(new SettingId("source.File", "path")));
        Assert.IsNull(p.Find(new SettingId("source.RTL-SDR", "gainMode")));
        Assert.IsTrue(source.Groups.SelectMany(g => g.Settings).All(r => r.Id.Owner == "source.File" || IsCoreIq(r.Id)), "the File rows and the core IQ rows (1d)");

        p.SelectedSource = "RTL-SDR";

        Assert.IsNull(p.Find(new SettingId("source.File", "path")));
        SettingViewModel gainMode = p.Find(new SettingId("source.RTL-SDR", "gainMode"))!;
        Assert.IsNotNull(gainMode);
        Assert.IsTrue(gainMode.IsShown);
        Assert.IsTrue(source.Groups.SelectMany(g => g.Settings).All(r => r.Id.Owner == "source.RTL-SDR" || IsCoreIq(r.Id)), "the RTL-SDR rows and the core IQ rows (1d)");
        Assert.IsNull(p.Find(new SettingId("source.RTL-SDR", "overloadFraction")), "the status bar shows overload");
        CollectionAssert.AreEqual(SourceGroups, source.Groups.Select(g => g.Title).ToArray(), "groups in descriptor order: " + string.Join(", ", source.Groups.Select(g => g.Title)));
        Assert.IsTrue(source.IsShown);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void EmptySectionHidden()
    {
        using var rig = new Rig(TestContext, withDisplay: true);
        SettingsPanelViewModel p = rig.Panel;
        Assert.AreEqual(Tier.Simple, p.Tier);
        Assert.IsFalse(Section(p, SectionIds.General).IsShown);
        Assert.IsTrue(Section(p, SectionIds.Display).IsShown, "palette and automatic brightness are simple");

        p.Tier = Tier.Advanced;
        Assert.IsTrue(Section(p, SectionIds.General).IsShown);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void GroupNamedLikeSectionHasNoHeader()
    {
        using var rig = new Rig(TestContext);
        SettingsPanelViewModel p = rig.Panel;
        SectionViewModel radio = Section(p, SectionIds.Radio);
        Assert.AreEqual("", radio.Groups[0].Title, "the Radio group in Radio has no header");
        Assert.IsTrue(radio.Groups[0].Settings.Any(r => r.Id.Key == "bandwidth"));
        CollectionAssert.AreEqual(RadioGroups, radio.Groups.Select(g => g.Title).ToArray());
    }

    /// <summary>
    /// "Reduce hiss &amp; static": one plain choice in Simple, right under the radio's own settings; the detail controls and the
    /// "what it is doing" readouts appear only in Advanced and only once a level is picked (the engine's visibleWhen).
    /// </summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void ReduceHissAndStaticIsOneChoiceInSimpleAndDetailInAdvanced()
    {
        using var rig = new Rig(TestContext);
        SettingsPanelViewModel p = rig.Panel;
        SectionViewModel radio = Section(p, SectionIds.Radio);
        SettingGroupViewModel group = radio.Groups.Single(g => g.Title == "Reduce hiss & static");
        Assert.AreEqual(1, radio.Groups.ToList().FindIndex(g => g == group), "second, straight after the radio's own settings");
        Assert.AreEqual("", group.Header, "the choice is labelled like its group: no second heading");

        SettingViewModel level = group.Settings[0];
        Assert.AreEqual("noiseReduction", level.Id.Key);
        Assert.AreEqual("Reduce hiss & static", level.Label);
        Assert.AreEqual(ControlKind.Choice, level.Kind);
        CollectionAssert.AreEqual(NrLevels, level.Options.Select(o => o.Label).ToArray());
        Assert.IsTrue(level.IsShown, "shown in Simple");
        Assert.AreEqual("\"off\"", level.EngineValue.GetRawText(), "off by default");
        CollectionAssert.AreEquivalent(
            NrOnlyLevel,
            group.Settings.Where(r => r.IsShown).Select(r => r.Id.Key).ToArray(),
            "nothing else shows in Simple");

        p.Tier = Tier.Advanced;
        CollectionAssert.AreEquivalent(
            NrOnlyLevel,
            group.Settings.Where(r => r.IsShown).Select(r => r.Id.Key).ToArray(),
            "the detail waits until a level is chosen");

        rig.Engine.Emit(new EngineEvent(EngineEventType.VisibilityChanged, "Radio",
            "{\"visible\":{\"hissReduction\":true,\"staticBlanker\":true,\"trebleCutEnabled\":true,\"hissCutDb\":true,\"clicksPerSec\":true}}"));
        CollectionAssert.AreEquivalent(
            NrDetail,
            group.Settings.Where(r => r.IsShown).Select(r => r.Id.Key).ToArray());
        Assert.AreEqual(ControlKind.Slider, group.Settings.Single(r => r.Id.Key == "hissReduction").Kind);
        Assert.AreEqual(ControlKind.Readout, group.Settings.Single(r => r.Id.Key == "hissCutDb").Kind);
    }
    /// <summary>
    /// A group named like its first setting shows no header ("Squelch" above a toggle labelled "Squelch" said it twice).
    /// The group keeps its title (it still names the group); only the header goes, and it comes back when another
    /// setting leads the group.
    /// </summary>
    [TestMethod, Timeout(10000, CooperativeCancellation = true)]
    public void GroupNamedLikeItsFirstSettingHasNoHeader()
    {
        using var rig = new Rig(TestContext);
        SettingsPanelViewModel p = rig.Panel;
        SectionViewModel radio = Section(p, SectionIds.Radio);
        SettingGroupViewModel squelch = radio.Groups.Single(g => g.Title == "Squelch");
        Assert.AreEqual("Squelch", squelch.Settings[0].Label, "the fixture's first squelch setting is the toggle");

        Assert.AreEqual("", squelch.Header, "no second \"Squelch\" above the toggle");
        Assert.AreEqual("Audio", radio.Groups.Single(g => g.Title == "Audio").Header, "other groups keep their header");
        Assert.AreEqual("", radio.Groups[0].Header, "a group named like its section still has none");

        int changes = 0;
        squelch.PropertyChanged += (_, e) => changes += e.PropertyName == nameof(SettingGroupViewModel.Header) ? 1 : 0;
        SettingViewModel toggle = squelch.Settings[0];
        squelch.Settings.Remove(toggle);
        Assert.AreEqual("Squelch", squelch.Header, "led by another setting, the group needs its header");
        Assert.AreEqual(1, changes, "the header change is announced");
        squelch.Settings.Insert(0, toggle);
        Assert.AreEqual("", squelch.Header);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SectionOrderPersisted()
    {
        using var rig = new Rig(TestContext);
        SettingsPanelViewModel p = rig.Panel;
        // The fixed sections in their default order, then one per other engine owner (the ABI 3 dump has Recorder and Scanner).
        string[] owners = [SectionIds.OwnerPrefix + "Scanner"]; // the Recorder has its own fixed section (in DefaultOrder)
        CollectionAssert.AreEqual(SectionIds.DefaultOrder.Concat(owners).ToArray(), p.Sections.Select(s => s.Id).ToArray());
        Assert.AreEqual("\uE704", Section(p, SectionIds.Radio).Glyph);
        Assert.AreEqual("Radio", Section(p, SectionIds.Radio).Title);

        p.MoveSection(0, 2); // Radio after Audio

        string[] moved = [SectionIds.Source, SectionIds.Audio, SectionIds.Radio, SectionIds.Display, SectionIds.Bookmarks, SectionIds.Signals, SectionIds.Recorder, SectionIds.Decoders, SectionIds.Satellites, SectionIds.Connections, SectionIds.General, .. owners];
        CollectionAssert.AreEqual(moved, p.Sections.Select(s => s.Id).ToArray());
        CollectionAssert.AreEqual(moved, rig.Store.Current.SectionOrder.Take(moved.Length).ToArray());

        Section(p, SectionIds.Audio).IsExpanded = true; // opened by the user: not saved
        Assert.IsEmpty(rig.Store.Current.SectionExpanded);

        SettingsPanelViewModel again = rig.Restart();
        CollectionAssert.AreEqual(moved, again.Sections.Select(s => s.Id).ToArray());
        Assert.IsFalse(Section(again, SectionIds.Audio).IsExpanded, "always collapsed at start");
        Assert.IsFalse(Section(again, SectionIds.Radio).IsExpanded);

        // Reveal expands the section and asks the view to scroll.
        SettingViewModel? revealed = null;
        again.RevealRequested += r => revealed = r;
        var id = new SettingId("sink.Radio.Audio", "device");
        again.Reveal(id);
        Assert.AreSame(again.Find(id), revealed);
        Assert.IsTrue(Section(again, SectionIds.Audio).IsExpanded);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void EverySectionStartsCollapsed()
    {
        using var rig = new Rig(TestContext);
        Assert.IsNotEmpty(rig.Panel.Sections);
        foreach (SectionViewModel s in rig.Panel.Sections)
        {
            Assert.IsFalse(s.IsExpanded, s.Id + " starts collapsed");
        }

        // An old file that saved sections open is ignored: always collapsed at start.
        rig.Store.Update(a => a.SectionExpanded[SectionIds.Radio] = true);
        SettingsPanelViewModel again = rig.Restart();
        Assert.IsTrue(again.Sections.All(s => !s.IsExpanded));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void SectionsOpenOnlyOnADeliberateActionAndTheyAreIndependent()
    {
        using var rig = new Rig(TestContext);
        SettingsPanelViewModel p = rig.Panel;
        Assert.IsTrue(p.OpenSection(SectionIds.Bookmarks));
        Assert.IsTrue(Section(p, SectionIds.Bookmarks).IsExpanded);
        Assert.IsFalse(Section(p, SectionIds.Radio).IsExpanded, "opening one leaves the others alone");

        Assert.IsTrue(p.OpenSection(SectionIds.Radio));
        Assert.IsTrue(Section(p, SectionIds.Bookmarks).IsExpanded, "more than one can be open");
        Assert.IsFalse(p.OpenSection("no-such-section"));

        // A reorder, a tier change or a catalog refresh never opens (or closes) anything.
        p.MoveSection(0, 1);
        Assert.IsTrue(Section(p, SectionIds.Radio).IsExpanded);
        Assert.IsFalse(Section(p, SectionIds.Audio).IsExpanded);
        Assert.IsEmpty(rig.Store.Current.SectionExpanded, "the open state is not saved");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void UnknownOwnerSectionAppears()
    {
        using var rig = new Rig(TestContext);
        SettingsPanelViewModel p = rig.Panel;
        rig.Engine.SetSchema("Logbook",
            "{\"owner\":\"Logbook\",\"settings\":[{\"key\":\"folder\",\"type\":\"string\",\"label\":\"Folder\",\"group\":\"Logbook\"," +
            "\"tier\":\"simple\",\"value\":\"rec\",\"help\":{\"short\":\"Where recordings go.\"}}]}");

        rig.Engine.Emit(new EngineEvent(EngineEventType.ModulesChanged, "", "{}"));
        Bounded.Wait(() => p.Sections.Any(s => s.Title == "Logbook"), Wait, "Logbook section", TestContext.CancellationToken);

        SectionViewModel rec = p.Sections.Single(s => s.Title == "Logbook");
        Assert.AreEqual(SectionIds.OwnerPrefix + "Logbook", rec.Id);
        Assert.AreEqual("\uE74C", rec.Glyph);
        Assert.AreEqual(p.Sections.Count - 1, p.Sections.IndexOf(rec), "unknown ids are appended");
        Assert.IsTrue(rec.IsShown);
        Assert.AreEqual("", rec.Groups.Single().Title);
        Assert.AreEqual("rec", p.Find(new SettingId("Logbook", "folder"))!.TextValue);

        rig.Engine.Owners.Remove("Logbook");
        rig.Engine.Emit(new EngineEvent(EngineEventType.ModulesChanged, "", "{}"));
        Bounded.Wait(() => !p.Sections.Any(s => s.Title == "Logbook"), Wait, "Logbook section removed", TestContext.CancellationToken);
        Assert.IsNull(p.Find(new SettingId("Logbook", "folder")));
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void AutoLevelsFlipsMinMaxVisibility()
    {
        using var rig = new Rig(TestContext, withDisplay: true);
        SettingsPanelViewModel p = rig.Panel;
        p.Tier = Tier.Advanced;
        SettingViewModel auto = p.Find(new SettingId(AppDisplaySchema.Owner, "autoLevels"))!;
        SettingViewModel minDb = p.Find(new SettingId(AppDisplaySchema.Owner, "minDb"))!;
        SettingViewModel maxDb = p.Find(new SettingId(AppDisplaySchema.Owner, "maxDb"))!;
        Assert.IsFalse(minDb.IsShown);
        Assert.IsFalse(maxDb.IsShown);

        auto.BoolValue = false;

        Assert.IsFalse(rig.Store.Current.Display.AutoLevels, "written to DisplayPrefs");
        Assert.IsTrue(minDb.IsShown);
        Assert.IsTrue(maxDb.IsShown);
        Assert.AreSame(minDb, p.Find(minDb.Id), "flipped in place");
        Assert.AreEqual(1, rig.Applied, "the waterfall gets the new settings");
        Assert.IsFalse(rig.Catalog.ValueOf(auto.Id).GetBoolean());
        Assert.AreEqual(0, rig.Engine.CountCalls("SetValueCoalesced"), "app.display never goes to the engine");

        minDb.NumberValue = -90;
        Assert.AreEqual(-90, rig.Store.Current.Display.MinDb);
        Assert.AreEqual(2, rig.Applied);

        minDb.NumberValue = -20; // not below maxDb (−30): refused, nothing stored
        Assert.AreEqual(-90, rig.Store.Current.Display.MinDb);
        Assert.IsNotNull(minDb.Error);
        Assert.AreEqual(-90, minDb.NumberValue);

        auto.BoolValue = true;
        Assert.IsFalse(minDb.IsShown);
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public async Task RadioRowsMoveOnceModulesAreKnown()
    {
        // The panel exists before the first load: owners arrive before the module list says which are radios.
        var time = new FakeTimeProvider(new DateTimeOffset(2026, 11, 17, 8, 0, 0, TimeSpan.Zero));
        var ui = new QueueDispatcher();
        var engine = new FakeEngine(time);
        var catalog = new SettingsCatalog();
        using var sync = new SettingsSync(engine, catalog);
        using SettingsPanelViewModel p = NewPanel(engine, catalog, sync, ui, time, out AppSettingsStore store);
        using (store)
        {
            await Bounded.RunAsync(async () => { await sync.LoadAllAsync().ConfigureAwait(false); return 0; }, Wait, "load", TestContext.CancellationToken);

            SettingViewModel volume = p.Find(new SettingId("Radio", "volume"))!;
            Assert.IsNotNull(volume);
            Assert.IsTrue(Section(p, SectionIds.Radio).Groups.SelectMany(g => g.Settings).Contains(volume));
            Assert.IsFalse(p.Sections.Any(s => s.Id == SectionIds.OwnerPrefix + "Radio"), "no stray owner section for the radio");
            Assert.IsNull(p.Find(new SettingId("Radio", "mode")));
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void AdvancedRevealRaisesEvent()
    {
        using var rig = new Rig(TestContext);
        SettingsPanelViewModel p = rig.Panel;
        SettingViewModel? got = null;
        p.AdvancedRevealRequested += r => got = r;
        var id = new SettingId("Radio", "stereo");
        p.RevealAdvanced(id);
        Assert.AreSame(p.Find(id), got);
    }

    private static Dictionary<string, JsonElement> ValuesOf(SettingsCatalog c, string owner) =>
        c.SettingsOf(owner)
            .Select(d => (d.Id.Key, V: c.ValueOf(d.Id)))
            .Where(x => x.V.ValueKind is not (JsonValueKind.Null or JsonValueKind.Undefined))
            .ToDictionary(x => x.Key, x => x.V);

    /// <summary>Every section, group and row id, in display order.</summary>
    private static string[] Layout(SettingsPanelViewModel p) =>
        p.Sections.SelectMany(s => s.Groups.SelectMany(g => g.Settings.Select(r => $"{s.Id}|{g.Title}|{r.Id}"))).ToArray();

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void OwnerReplacedKeepsSurvivingRowsAndOtherOwners()
    {
        using var rig = new Rig(TestContext);
        SettingsPanelViewModel p = rig.Panel;
        p.SelectedSource = "RTL-SDR";
        SettingViewModel gainMode = p.Find(new SettingId("source.RTL-SDR", "gainMode"))!;
        SettingViewModel gain = p.Find(new SettingId("source.RTL-SDR", "gain"))!;
        SettingViewModel volume = p.Find(new SettingId("Radio", "volume"))!;
        SettingViewModel device = p.Find(new SettingId("sink.Radio.Audio", "device"))!;
        Assert.IsNotNull(p.Find(new SettingId("source.RTL-SDR", "biasT")));
        int otherChanges = 0;
        foreach (SectionViewModel s in p.Sections.Where(s => s.Id != SectionIds.Source))
        {
            s.Groups.CollectionChanged += (_, _) => otherChanges++;
            foreach (SettingGroupViewModel g in s.Groups)
            {
                g.Settings.CollectionChanged += (_, _) => otherChanges++;
            }
        }

        // SCHEMA_CHANGED: one key added mid-schema (after gainMode), one removed.
        List<SettingDescriptor> list = rig.Catalog.SettingsOf("source.RTL-SDR").Where(d => d.Id.Key != "biasT").ToList();
        SettingDescriptor boost = list.Single(d => d.Id.Key == "gainMode") with { Id = new SettingId("source.RTL-SDR", "gainBoost"), Label = "Boost" };
        list.Insert(list.FindIndex(d => d.Id.Key == "gainMode") + 1, boost);
        Dictionary<string, JsonElement> values = ValuesOf(rig.Catalog, "source.RTL-SDR");
        values.Remove("biasT");
        rig.Catalog.ReplaceOwner("source.RTL-SDR", list, values);

        Assert.AreSame(gainMode, p.Find(gainMode.Id), "a surviving row keeps its instance");
        Assert.AreSame(gain, p.Find(gain.Id));
        Assert.AreSame(volume, p.Find(volume.Id), "other owners' rows are untouched");
        Assert.AreSame(device, p.Find(device.Id));
        Assert.AreEqual(0, otherChanges, "no other section's collections change");
        Assert.IsNull(p.Find(new SettingId("source.RTL-SDR", "biasT")));
        SettingViewModel added = p.Find(boost.Id)!;
        Assert.IsNotNull(added);
        SettingGroupViewModel gainGroup = Section(p, SectionIds.Source).Groups.Single(g => g.Title == "Gain");
        Assert.AreEqual(gainGroup.Settings.IndexOf(gainMode) + 1, gainGroup.Settings.IndexOf(added), "inserted at its schema position");

        using SettingsPanelViewModel cold = NewPanel(rig.Engine, rig.Catalog, rig.Sync, rig.Ui, rig.Time, out AppSettingsStore coldStore);
        using (coldStore)
        {
            cold.SelectedSource = "RTL-SDR";
            CollectionAssert.AreEqual(Layout(cold), Layout(p), "the same layout as a cold start");
        }
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void RecreatedGroupsKeepColdStartOrder()
    {
        using var rig = new Rig(TestContext);
        SettingsPanelViewModel p = rig.Panel;
        p.SelectedSource = "File";
        string[] before = Layout(p);
        string[] audioGroups = Section(p, SectionIds.Audio).Groups.Select(g => g.Title).ToArray();
        Assert.HasCount(2, audioGroups);

        SettingDescriptor[] core = rig.Catalog.SettingsOf("core").ToArray();
        Dictionary<string, JsonElement> values = ValuesOf(rig.Catalog, "core");
        rig.Catalog.RemoveOwner("core");
        rig.Catalog.ReplaceOwner("core", core, values);

        CollectionAssert.AreEqual(audioGroups, Section(p, SectionIds.Audio).Groups.Select(g => g.Title).ToArray(), "core's group goes back before the sink's");
        CollectionAssert.AreEqual(before, Layout(p));
    }

    private sealed class FakeConfirm(bool answer) : Connections.IConfirmService
    {
        public List<(string Tool, int Port)> Asked { get; } = [];

        public Task<bool> ConfirmLanAsync(string toolTitle, int port)
        {
            Asked.Add((toolTitle, port));
            return Task.FromResult(answer);
        }
    }

    private static readonly SettingId AllowLan = new("Rigctl Server", "allowLan");

    private static string V(Rig rig, string owner, string key) => rig.Engine.GetValueJsonAsync(owner, key).GetAwaiter().GetResult().Value!;

    /// <summary>Ruling I2: a "no" to the LAN warning sends nothing and the row goes back to off.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void LanCancelSendsNothing()
    {
        using var rig = new Rig(TestContext);
        var confirm = new FakeConfirm(false);
        rig.Panel.Lan.Confirm = confirm;
        SettingViewModel row = rig.Panel.Find(AllowLan)!;
        row.BoolValue = true;
        rig.Ui.RunAll();
        CollectionAssert.AreEqual(new[] { ("Rigctl Server", 4532) }, confirm.Asked);
        Assert.AreEqual(0, rig.Engine.Calls.Count(c => c.Contains("allowLan", StringComparison.Ordinal)), string.Join(" | ", rig.Engine.Calls));
        Assert.IsFalse(row.BoolValue, "the toggle snaps back");
        Assert.IsNull(row.Error, "no error text for a choice");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void LanConfirmSendsTrue()
    {
        using var rig = new Rig(TestContext);
        rig.Panel.Lan.Confirm = new FakeConfirm(true);
        SettingViewModel row = rig.Panel.Find(AllowLan)!;
        row.BoolValue = true;
        rig.Ui.RunAll();
        CollectionAssert.Contains(rig.Engine.Calls.ToList(), "SetValueCoalesced(Rigctl Server, allowLan, true)");
        Assert.AreEqual("true", V(rig, "Rigctl Server", "allowLan"));

        // Turning it off never asks.
        var never = new FakeConfirm(false);
        rig.Panel.Lan.Confirm = never;
        row.BoolValue = false;
        rig.Ui.RunAll();
        Assert.IsEmpty(never.Asked);
        Assert.AreEqual("false", V(rig, "Rigctl Server", "allowLan"));
    }

    /// <summary>Security review M1: turning on a server whose "Allow other computers" an earlier session left on asks first, once.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void EnabledWithEarlierLanAsksOnce()
    {
        using var rig = new Rig(TestContext);
        Assert.IsTrue(rig.Engine.SetValueAsync("Rigctl Server", "allowLan", "true").GetAwaiter().GetResult().Ok);
        rig.Engine.Emit(new EngineEvent(EngineEventType.SettingChanged, "Rigctl Server", "{\"key\":\"allowLan\",\"value\":true}"));
        rig.Ui.RunAll();
        var no = new FakeConfirm(false);
        rig.Panel.Lan.Confirm = no;
        SettingViewModel enabled = rig.Panel.Find(new SettingId("Rigctl Server", "enabled"))!;
        enabled.BoolValue = true;
        rig.Ui.RunAll();
        Assert.HasCount(1, no.Asked);
        Assert.AreEqual("false", V(rig, "Rigctl Server", "enabled"), "no: it stays off");

        var yes = new FakeConfirm(true);
        rig.Panel.Lan.Confirm = yes;
        enabled.BoolValue = true;
        rig.Ui.RunAll();
        Assert.AreEqual("true", V(rig, "Rigctl Server", "enabled"));
        enabled.BoolValue = false;
        rig.Ui.RunAll();
        enabled.BoolValue = true;
        rig.Ui.RunAll();
        Assert.HasCount(1, yes.Asked, "confirmed once this session");
    }
    /// <summary>
    /// An owner that registers after load (a stream's output switched to the network audio sink, <c>sink.Radio.Network</c>) is
    /// guarded like the tools: its rows sit in Audio, its "Allow other computers" asks and is never pinned, and turning it on
    /// while an earlier session left that on asks first.
    /// </summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void DynamicNetworkSinkIsGuarded()
    {
        using var rig = new Rig(TestContext);
        const string Sink = "sink.Radio.Network";
        string[] keys = ["enabled", "allowLan", "host", "port"];
        SettingDescriptor[] d = [.. rig.Catalog.SettingsOf("Rigctl Server").Where(x => keys.Contains(x.Id.Key))
            .Select(x => x with { Id = new SettingId(Sink, x.Id.Key), Tier = Tier.Simple })];
        Assert.IsTrue(d.Any(x => x.Id.Key == "enabled") && d.Any(x => x.Id.Key == "allowLan") && d.Any(x => x.Id.Key == "port"), string.Join(", ", d.Select(x => x.Id.Key)));
        using var values = JsonDocument.Parse("""{"enabled": false, "allowLan": true, "host": "localhost", "port": 7355}""");
        rig.Catalog.ReplaceOwner(Sink, d, values.RootElement.EnumerateObject().ToDictionary(p => p.Name, p => p.Value.Clone()));
        rig.Ui.RunAll();

        SettingViewModel enabled = rig.Panel.Find(new SettingId(Sink, "enabled")) ?? throw new AssertFailedException("no row for the new owner");
        Assert.IsTrue(Section(rig.Panel, SectionIds.Audio).Groups.SelectMany(g => g.Settings).Contains(enabled), "next to the stream's output, in Audio");
        Assert.IsFalse(TierFilter.CanPin(rig.Panel.Find(new SettingId(Sink, "allowLan"))!.Descriptor with { Tier = Tier.Advanced }), "never pinned");

        var no = new FakeConfirm(false);
        rig.Panel.Lan.Confirm = no;
        rig.Engine.ClearCalls();
        enabled.BoolValue = true;
        rig.Ui.RunAll();
        CollectionAssert.AreEqual(new[] { (Sink, 7355) }, no.Asked, "an earlier session left it open to other computers");
        Assert.IsFalse(rig.Engine.Calls.Any(c => c.Contains(Sink, StringComparison.Ordinal)), string.Join(" | ", rig.Engine.Calls));

        Assert.IsTrue(Connections.LanGuard.NeedsConfirmation(new SettingId(Sink, "allowLan"), "true"), "turning its allowLan on asks");
        Assert.IsTrue(Connections.NetworkOwners.IsGuarded(new SettingId(Sink, "port")), "never set by a preset, an import or a remote");
    }

    /// <summary>With no confirmation service (tests, a remote), a turn-on is refused.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void LanWithoutConfirmRefused()
    {
        using var rig = new Rig(TestContext);
        rig.Panel.Find(AllowLan)!.BoolValue = true;
        rig.Ui.RunAll();
        Assert.AreEqual("false", V(rig, "Rigctl Server", "allowLan"));
    }

    /// <summary>Ruling I2: allowLan can't be pinned, and a pin stored by hand is ignored.</summary>
    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void PinnedAllowLanRefused()
    {
        using var rig = new Rig(TestContext);
        SettingViewModel row = rig.Panel.Find(AllowLan)!;
        Assert.IsFalse(row.CanPin);
        rig.Store.SetPinned(AllowLan, true); // as if written into shell.json
        SettingsPanelViewModel again = rig.Restart();
        SettingViewModel after = again.Find(AllowLan)!;
        Assert.IsFalse(after.IsPinned);
        Assert.IsTrue(again.Find(new SettingId("Rigctl Server", "port"))!.CanPin, "other Connections settings can be pinned");
    }

    [TestMethod, Timeout(45000, CooperativeCancellation = true)]
    public void NetworkOwnersInConnections()
    {
        using var rig = new Rig(TestContext);
        Assert.AreSame(Section(rig.Panel, SectionIds.Connections), rig.Panel.Sections.Single(s => s.Groups.Any(g => g.Settings.Any(r => r.Id == AllowLan))));
        Assert.AreEqual("Connections", Section(rig.Panel, SectionIds.Connections).Title);
        Assert.IsFalse(Section(rig.Panel, SectionIds.Connections).IsShown, "Advanced only: hidden in Simple");
    }
}